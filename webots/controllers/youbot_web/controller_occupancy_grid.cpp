#include "controller_occupancy_grid.h"

#include "controller_app_config.h"
#include "controller_lidar_math.h"
#include "controller_math.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {
constexpr double kFootprintCircleLocalX[3] = {-0.14, 0.0, 0.14};
constexpr double kFootprintCircleRadiusM = 0.20;

int clamp_int(int value, int min_value, int max_value) {
  if (value < min_value) return min_value;
  if (value > max_value) return max_value;
  return value;
}

void mark_touched(ControllerOccupancyGrid *grid, int gx, int gy) {
  if (!grid->has_touched_bounds) {
    grid->has_touched_bounds = 1;
    grid->touched_min_x = grid->touched_max_x = gx;
    grid->touched_min_y = grid->touched_max_y = gy;
    return;
  }
  if (gx < grid->touched_min_x) grid->touched_min_x = gx;
  if (gx > grid->touched_max_x) grid->touched_max_x = gx;
  if (gy < grid->touched_min_y) grid->touched_min_y = gy;
  if (gy > grid->touched_max_y) grid->touched_max_y = gy;
}

void mark_edt_dirty(ControllerOccupancyGrid *grid, int gx, int gy) {
  if (!grid->edt_dirty) {
    grid->edt_dirty = 1;
    grid->dirty_min_x = grid->dirty_max_x = gx;
    grid->dirty_min_y = grid->dirty_max_y = gy;
    return;
  }
  if (gx < grid->dirty_min_x) grid->dirty_min_x = gx;
  if (gx > grid->dirty_max_x) grid->dirty_max_x = gx;
  if (gy < grid->dirty_min_y) grid->dirty_min_y = gy;
  if (gy > grid->dirty_max_y) grid->dirty_max_y = gy;
}

void apply_cell_delta(
    ControllerOccupancyGrid *grid,
    int gx,
    int gy,
    double delta,
    uint8_t add_src_mask,
    uint8_t clear_src_mask,
    double now_time,
    int is_camera_occ) {
  if (gx < 0 || gx >= grid->width || gy < 0 || gy >= grid->height) return;
  const int idx = gy * grid->width + gx;
  const uint8_t prev_state = grid->state[idx];

  const double next_log_odds = clamp_value(
      (double)grid->log_odds[idx] + delta,
      grid->config.l_min,
      grid->config.l_max);
  grid->log_odds[idx] = (float)next_log_odds;

  uint8_t next_state = OCC_CELL_UNKNOWN;
  if (next_log_odds >= grid->config.l_occ_threshold) {
    next_state = OCC_CELL_OCCUPIED;
  } else if (next_log_odds <= grid->config.l_free_threshold) {
    next_state = OCC_CELL_FREE;
  }
  grid->state[idx] = next_state;

  uint8_t flags = grid->source_flags[idx];
  flags = (uint8_t)((flags & (uint8_t)(~clear_src_mask)) | add_src_mask);
  if (next_state != OCC_CELL_OCCUPIED) {
    flags &= (uint8_t)(~OCC_SRC_LIDAR_OCC);
  }
  if (next_state == OCC_CELL_FREE || next_log_odds <= 0.0) {
    flags &= (uint8_t)(~OCC_SRC_CAMERA_OCC);
  }
  if (next_state == OCC_CELL_OCCUPIED) {
    flags &= (uint8_t)(~OCC_SRC_CAMERA_FREE);
  }
  grid->source_flags[idx] = flags;

  if (is_camera_occ) {
    grid->last_camera_occ_time[idx] = (float)now_time;
  }

  mark_touched(grid, gx, gy);
  if ((prev_state == OCC_CELL_OCCUPIED) != (next_state == OCC_CELL_OCCUPIED)) {
    mark_edt_dirty(grid, gx, gy);
    grid->revision += 1;
  } else if (prev_state != next_state) {
    grid->revision += 1;
  }
}

void raycast_free_cells(
    ControllerOccupancyGrid *grid,
    int x0,
    int y0,
    int x1,
    int y1,
    double free_delta,
    uint8_t add_src_mask,
    int include_endpoint,
    int respect_camera_protection,
    double now_time) {
  int cx = x0;
  int cy = y0;
  const int dx = std::abs(x1 - x0);
  const int dy = std::abs(y1 - y0);
  const int sx = x0 < x1 ? 1 : -1;
  const int sy = y0 < y1 ? 1 : -1;
  int err = dx - dy;

  const int max_steps = dx + dy + 2;
  for (int step = 0; step < max_steps; ++step) {
    const int at_end = (cx == x1 && cy == y1);
    if (at_end && !include_endpoint) break;

    if (cx >= 0 && cx < grid->width && cy >= 0 && cy < grid->height) {
      const int idx = cy * grid->width + cx;
      double effective_delta = free_delta;
      if (respect_camera_protection &&
          (grid->source_flags[idx] & OCC_SRC_CAMERA_OCC) != 0 &&
          grid->config.camera_protection_seconds > 0.0 &&
          (now_time - (double)grid->last_camera_occ_time[idx]) <=
              grid->config.camera_protection_seconds) {
        effective_delta *= 0.10;
      }
      apply_cell_delta(
          grid,
          cx,
          cy,
          -effective_delta,
          add_src_mask,
          OCC_SRC_NONE,
          now_time,
          0);
    }

    if (at_end) break;
    const int e2 = 2 * err;
    if (e2 > -dy) {
      err -= dy;
      cx += sx;
    }
    if (e2 < dx) {
      err += dx;
      cy += sy;
    }
  }
}

int confidence_from_log_odds(const ControllerOccupancyGrid *grid, double log_odds) {
  const double span = std::max(grid->config.l_max - grid->config.l_occ_threshold, 1e-6);
  const double norm = clamp_value((log_odds - grid->config.l_occ_threshold) / span, 0.0, 1.0);
  return clamp_int((int)llround(1.0 + norm * 254.0), 1, 255);
}

int free_confidence_from_log_odds(const ControllerOccupancyGrid *grid, double log_odds) {
  const double span = std::max(grid->config.l_free_threshold - grid->config.l_min, 1e-6);
  const double norm = clamp_value((grid->config.l_free_threshold - log_odds) / span, 0.0, 1.0);
  return clamp_int((int)llround(1.0 + norm * 254.0), 1, 255);
}

struct BucketHashTable {
  static constexpr int kCapacity = 16384;
  uint32_t keys[kCapacity];
  int16_t slot_plus_one[kCapacity];

  void reset(void) {
    std::memset(slot_plus_one, 0, sizeof(slot_plus_one));
  }

  void insert(
      MapCell *cells,
      int *count,
      int capacity,
      double cell_size,
      double x,
      double y,
      int confidence) {
    if (!cells || !count || capacity <= 0 || cell_size <= 0.0) return;
    const int ix = (int)llround(x / cell_size);
    const int iy = (int)llround(y / cell_size);
    const uint32_t key =
        ((uint32_t)(ix + 32768) << 16) | ((uint32_t)(iy + 32768) & 0xFFFFu);
    uint32_t h = (key * 2654435761u) & (uint32_t)(kCapacity - 1);

    for (int probe = 0; probe < kCapacity; ++probe) {
      const int entry = slot_plus_one[h];
      if (entry == 0) {
        if (*count >= capacity) return;
        const int idx = *count;
        cells[idx] = MapCell{(double)ix * cell_size, (double)iy * cell_size, confidence};
        *count += 1;
        keys[h] = key;
        slot_plus_one[h] = (int16_t)(idx + 1);
        return;
      }
      if (keys[h] == key) {
        const int idx = entry - 1;
        if (confidence > cells[idx].confidence) {
          cells[idx].confidence = confidence;
        }
        return;
      }
      h = (h + 1u) & (uint32_t)(kCapacity - 1);
    }
  }
};
}  // namespace

ControllerOccupancyGridConfig controller_occupancy_grid_default_config(void) {
  return ControllerOccupancyGridConfig{
      SURVEY_X_MIN,
      SURVEY_X_MAX,
      SURVEY_Y_MIN,
      SURVEY_Y_MAX,
      MAP_CELL_SIZE,
      -3.0,
      3.5,
      0.50,
      -0.35,
      0.65,
      0.35,
      0.30,
      0.20,
      0.45,
      2.50,
  };
}

int controller_occupancy_grid_init(
    ControllerOccupancyGrid *grid,
    const ControllerOccupancyGridConfig *config) {
  if (!grid) return 0;
  std::memset(grid, 0, sizeof(*grid));
  grid->config = config ? *config : controller_occupancy_grid_default_config();
  if (grid->config.cell_size <= 1e-6 ||
      grid->config.max_x <= grid->config.min_x ||
      grid->config.max_y <= grid->config.min_y) {
    return 0;
  }

  const int gx_min = (int)floor(grid->config.min_x / grid->config.cell_size);
  const int gx_max = (int)ceil(grid->config.max_x / grid->config.cell_size);
  const int gy_min = (int)floor(grid->config.min_y / grid->config.cell_size);
  const int gy_max = (int)ceil(grid->config.max_y / grid->config.cell_size);
  grid->origin_x = (double)gx_min * grid->config.cell_size;
  grid->origin_y = (double)gy_min * grid->config.cell_size;
  grid->width = gx_max - gx_min + 1;
  grid->height = gy_max - gy_min + 1;
  grid->cell_count = grid->width * grid->height;
  if (grid->width <= 0 || grid->height <= 0 || grid->cell_count <= 0) {
    controller_occupancy_grid_free(grid);
    return 0;
  }

  const size_t n = (size_t)grid->cell_count;
  grid->log_odds = (float *)std::calloc(n, sizeof(float));
  grid->state = (uint8_t *)std::calloc(n, sizeof(uint8_t));
  grid->source_flags = (uint8_t *)std::calloc(n, sizeof(uint8_t));
  grid->distance_m = (float *)std::malloc(n * sizeof(float));
  grid->last_camera_occ_time = (float *)std::calloc(n, sizeof(float));
  grid->edt_col_dist_sq = (int *)std::calloc(n, sizeof(int));
  grid->edt_parabola_v = (int *)std::calloc((size_t)grid->width, sizeof(int));
  grid->edt_parabola_z = (double *)std::calloc((size_t)(grid->width + 1), sizeof(double));

  if (!grid->log_odds || !grid->state || !grid->source_flags || !grid->distance_m ||
      !grid->last_camera_occ_time || !grid->edt_col_dist_sq ||
      !grid->edt_parabola_v || !grid->edt_parabola_z) {
    controller_occupancy_grid_free(grid);
    return 0;
  }

  controller_occupancy_grid_clear(grid);
  return 1;
}

void controller_occupancy_grid_free(ControllerOccupancyGrid *grid) {
  if (!grid) return;
  std::free(grid->log_odds);
  std::free(grid->state);
  std::free(grid->source_flags);
  std::free(grid->distance_m);
  std::free(grid->last_camera_occ_time);
  std::free(grid->edt_col_dist_sq);
  std::free(grid->edt_parabola_v);
  std::free(grid->edt_parabola_z);
  std::memset(grid, 0, sizeof(*grid));
}

void controller_occupancy_grid_clear(ControllerOccupancyGrid *grid) {
  if (!controller_occupancy_grid_is_ready(grid)) return;
  const size_t n = (size_t)grid->cell_count;
  std::memset(grid->log_odds, 0, n * sizeof(float));
  std::memset(grid->state, 0, n * sizeof(uint8_t));
  std::memset(grid->source_flags, 0, n * sizeof(uint8_t));
  std::memset(grid->last_camera_occ_time, 0, n * sizeof(float));
  const float max_dist = (float)grid->config.edt_max_distance_m;
  for (int i = 0; i < grid->cell_count; ++i) {
    grid->distance_m[i] = max_dist;
  }
  grid->edt_dirty = 0;
  grid->has_touched_bounds = 0;
  grid->revision += 1;
}

int controller_occupancy_grid_is_ready(const ControllerOccupancyGrid *grid) {
  return grid && grid->width > 0 && grid->height > 0 && grid->cell_count > 0 &&
         grid->log_odds && grid->state && grid->source_flags && grid->distance_m &&
         grid->last_camera_occ_time && grid->edt_col_dist_sq &&
         grid->edt_parabola_v && grid->edt_parabola_z;
}

int controller_occupancy_grid_world_to_cell(
    const ControllerOccupancyGrid *grid,
    double world_x,
    double world_y,
    int *out_gx,
    int *out_gy) {
  if (!controller_occupancy_grid_is_ready(grid) || !out_gx || !out_gy ||
      !controller_math_is_finite(world_x) || !controller_math_is_finite(world_y)) {
    return 0;
  }
  const int gx = (int)llround((world_x - grid->origin_x) / grid->config.cell_size);
  const int gy = (int)llround((world_y - grid->origin_y) / grid->config.cell_size);
  *out_gx = gx;
  *out_gy = gy;
  return gx >= 0 && gx < grid->width && gy >= 0 && gy < grid->height;
}

void controller_occupancy_grid_cell_to_world(
    const ControllerOccupancyGrid *grid,
    int gx,
    int gy,
    double *out_x,
    double *out_y) {
  if (!grid || !out_x || !out_y) return;
  *out_x = grid->origin_x + (double)gx * grid->config.cell_size;
  *out_y = grid->origin_y + (double)gy * grid->config.cell_size;
}

void controller_occupancy_grid_observe_lidar_ray(
    ControllerOccupancyGrid *grid,
    double origin_x,
    double origin_y,
    double end_x,
    double end_y,
    int is_hit,
    double now_time) {
  if (!controller_occupancy_grid_is_ready(grid) ||
      !controller_math_is_finite(origin_x) || !controller_math_is_finite(origin_y) ||
      !controller_math_is_finite(end_x) || !controller_math_is_finite(end_y)) {
    return;
  }
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  controller_occupancy_grid_world_to_cell(grid, origin_x, origin_y, &x0, &y0);
  const int end_in_bounds =
      controller_occupancy_grid_world_to_cell(grid, end_x, end_y, &x1, &y1);

  raycast_free_cells(
      grid,
      x0,
      y0,
      x1,
      y1,
      grid->config.l_lidar_free,
      OCC_SRC_NONE,
      !is_hit,
      1,
      now_time);

  if (is_hit && end_in_bounds) {
    apply_cell_delta(
        grid,
        x1,
        y1,
        grid->config.l_lidar_occ,
        OCC_SRC_LIDAR_OCC,
        OCC_SRC_CAMERA_FREE,
        now_time,
        0);
  }
}

void controller_occupancy_grid_observe_lidar_scan(
    ControllerOccupancyGrid *grid,
    const float *ranges,
    int resolution,
    double fov,
    double min_range,
    double max_range,
    double range_jump_tolerance,
    double sensor_local_x,
    double sensor_local_y,
    double robot_x,
    double robot_y,
    double heading,
    double now_time) {
  if (!controller_occupancy_grid_is_ready(grid) || !ranges || resolution <= 1 ||
      fov <= 1e-9 || max_range <= min_range) {
    return;
  }

  const double sensor_origin_x =
      robot_x + cos(heading) * sensor_local_x - sin(heading) * sensor_local_y;
  const double sensor_origin_y =
      robot_y + sin(heading) * sensor_local_x + cos(heading) * sensor_local_y;

  for (int i = 0; i < resolution; ++i) {
    const double alpha = (double)i / (double)(resolution - 1);
    const double beam_angle = -0.5 * fov + alpha * fov;
    const double world_angle = heading - beam_angle;
    const double raw_range = (double)ranges[i];

    if (!controller_math_is_finite(raw_range) || raw_range >= max_range - 0.02) {
      const double end_x = sensor_origin_x + cos(world_angle) * max_range;
      const double end_y = sensor_origin_y + sin(world_angle) * max_range;
      controller_occupancy_grid_observe_lidar_ray(
          grid, sensor_origin_x, sensor_origin_y, end_x, end_y, 0, now_time);
      continue;
    }

    if (raw_range < min_range) continue;

    const int consistent = controller_lidar_hit_is_consistent(
        ranges, resolution, i, raw_range, max_range, 1, min_range, range_jump_tolerance);
    if (!consistent) continue;

    const double hit_x = sensor_origin_x + cos(world_angle) * raw_range;
    const double hit_y = sensor_origin_y + sin(world_angle) * raw_range;
    controller_occupancy_grid_observe_lidar_ray(
        grid, sensor_origin_x, sensor_origin_y, hit_x, hit_y, 1, now_time);
  }
}

void controller_occupancy_grid_observe_camera_obstacle(
    ControllerOccupancyGrid *grid,
    double world_x,
    double world_y,
    double now_time) {
  if (!controller_occupancy_grid_is_ready(grid)) return;
  int gx = 0, gy = 0;
  if (!controller_occupancy_grid_world_to_cell(grid, world_x, world_y, &gx, &gy)) return;
  apply_cell_delta(
      grid,
      gx,
      gy,
      grid->config.l_camera_occ,
      OCC_SRC_CAMERA_OCC,
      OCC_SRC_CAMERA_FREE,
      now_time,
      1);
}

void controller_occupancy_grid_observe_camera_free_ray(
    ControllerOccupancyGrid *grid,
    double origin_x,
    double origin_y,
    double end_x,
    double end_y,
    double now_time) {
  if (!controller_occupancy_grid_is_ready(grid) ||
      !controller_math_is_finite(origin_x) || !controller_math_is_finite(origin_y) ||
      !controller_math_is_finite(end_x) || !controller_math_is_finite(end_y)) {
    return;
  }
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  controller_occupancy_grid_world_to_cell(grid, origin_x, origin_y, &x0, &y0);
  controller_occupancy_grid_world_to_cell(grid, end_x, end_y, &x1, &y1);
  raycast_free_cells(
      grid,
      x0,
      y0,
      x1,
      y1,
      grid->config.l_camera_free,
      OCC_SRC_CAMERA_FREE,
      1,
      0,
      now_time);
}

void controller_occupancy_grid_forget_rectangle(
    ControllerOccupancyGrid *grid,
    double center_x,
    double center_y,
    double size_x,
    double size_y,
    double margin) {
  if (!controller_occupancy_grid_is_ready(grid)) return;
  const double half_x = 0.5 * fabs(size_x) + margin;
  const double half_y = 0.5 * fabs(size_y) + margin;
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  controller_occupancy_grid_world_to_cell(
      grid, center_x - half_x, center_y - half_y, &x0, &y0);
  controller_occupancy_grid_world_to_cell(
      grid, center_x + half_x, center_y + half_y, &x1, &y1);

  x0 = clamp_int(x0, 0, grid->width - 1);
  x1 = clamp_int(x1, 0, grid->width - 1);
  y0 = clamp_int(y0, 0, grid->height - 1);
  y1 = clamp_int(y1, 0, grid->height - 1);

  for (int gy = y0; gy <= y1; ++gy) {
    for (int gx = x0; gx <= x1; ++gx) {
      const int idx = gy * grid->width + gx;
      const uint8_t prev = grid->state[idx];
      grid->log_odds[idx] = 0.0f;
      grid->state[idx] = OCC_CELL_UNKNOWN;
      grid->source_flags[idx] = OCC_SRC_NONE;
      grid->last_camera_occ_time[idx] = 0.0f;
      if (prev == OCC_CELL_OCCUPIED) {
        mark_edt_dirty(grid, gx, gy);
        grid->revision += 1;
      }
    }
  }
}

void controller_occupancy_grid_update_edt(ControllerOccupancyGrid *grid) {
  if (!controller_occupancy_grid_is_ready(grid) || !grid->edt_dirty) return;

  const double cell_size = grid->config.cell_size;
  const double max_dist = grid->config.edt_max_distance_m;
  const int radius_cells = (int)ceil(max_dist / cell_size) + 1;
  const int inf_d = radius_cells + 2;
  const int inf_d2 = inf_d * inf_d;

  const int out_x0 = clamp_int(grid->dirty_min_x - radius_cells, 0, grid->width - 1);
  const int out_x1 = clamp_int(grid->dirty_max_x + radius_cells, 0, grid->width - 1);
  const int out_y0 = clamp_int(grid->dirty_min_y - radius_cells, 0, grid->height - 1);
  const int out_y1 = clamp_int(grid->dirty_max_y + radius_cells, 0, grid->height - 1);

  const int in_x0 = clamp_int(out_x0 - radius_cells, 0, grid->width - 1);
  const int in_x1 = clamp_int(out_x1 + radius_cells, 0, grid->width - 1);
  const int in_y0 = clamp_int(out_y0 - radius_cells, 0, grid->height - 1);
  const int in_y1 = clamp_int(out_y1 + radius_cells, 0, grid->height - 1);

  const int w = grid->width;
  for (int x = in_x0; x <= in_x1; ++x) {
    int dist = inf_d;
    for (int y = in_y0; y <= in_y1; ++y) {
      const int idx = y * w + x;
      if (grid->state[idx] == OCC_CELL_OCCUPIED) {
        dist = 0;
      } else if (dist < inf_d) {
        dist += 1;
      }
      grid->edt_col_dist_sq[idx] = dist < inf_d ? dist * dist : inf_d2;
    }
    dist = inf_d;
    for (int y = in_y1; y >= in_y0; --y) {
      const int idx = y * w + x;
      if (grid->state[idx] == OCC_CELL_OCCUPIED) {
        dist = 0;
      } else if (dist < inf_d) {
        dist += 1;
      }
      const int d2 = dist < inf_d ? dist * dist : inf_d2;
      if (d2 < grid->edt_col_dist_sq[idx]) {
        grid->edt_col_dist_sq[idx] = d2;
      }
    }
  }

  int *v = grid->edt_parabola_v;
  double *z = grid->edt_parabola_z;

  for (int y = out_y0; y <= out_y1; ++y) {
    const int row_offset = y * w;
    int k = 0;
    v[0] = in_x0;
    z[0] = -1e18;
    z[1] = 1e18;

    for (int q = in_x0 + 1; q <= in_x1; ++q) {
      const double fq = (double)grid->edt_col_dist_sq[row_offset + q];
      double s =
          ((fq + (double)q * (double)q) -
           ((double)grid->edt_col_dist_sq[row_offset + v[k]] +
            (double)v[k] * (double)v[k])) /
          (2.0 * (double)(q - v[k]));
      while (s <= z[k] && k > 0) {
        --k;
        const int vk = v[k];
        const double fvk = (double)grid->edt_col_dist_sq[row_offset + vk];
        s = ((fq + (double)q * (double)q) - (fvk + (double)vk * (double)vk)) /
            (2.0 * (double)(q - vk));
      }
      ++k;
      v[k] = q;
      z[k] = s;
      z[k + 1] = 1e18;
    }

    int k2 = 0;
    for (int q = in_x0; q <= out_x1; ++q) {
      while (z[k2 + 1] < (double)q) ++k2;
      if (q >= out_x0) {
        const double dx = (double)(q - v[k2]);
        const double d2 = dx * dx + (double)grid->edt_col_dist_sq[row_offset + v[k2]];
        const double dist_m = sqrt(d2) * cell_size;
        grid->distance_m[row_offset + q] =
            (float)(dist_m < max_dist ? dist_m : max_dist);
      }
    }
  }

  grid->edt_dirty = 0;
}

ControllerOccupancyCellState controller_occupancy_grid_cell_state(
    const ControllerOccupancyGrid *grid,
    double world_x,
    double world_y) {
  int gx = 0, gy = 0;
  if (!controller_occupancy_grid_world_to_cell(grid, world_x, world_y, &gx, &gy)) {
    return OCC_CELL_UNKNOWN;
  }
  return (ControllerOccupancyCellState)grid->state[gy * grid->width + gx];
}

double controller_occupancy_grid_distance_at(
    const ControllerOccupancyGrid *grid,
    double world_x,
    double world_y) {
  if (!controller_occupancy_grid_is_ready(grid)) return 0.0;
  if (grid->edt_dirty) {
    controller_occupancy_grid_update_edt(const_cast<ControllerOccupancyGrid *>(grid));
  }
  int gx = 0, gy = 0;
  if (!controller_occupancy_grid_world_to_cell(grid, world_x, world_y, &gx, &gy)) {
    return 0.0;
  }
  return (double)grid->distance_m[gy * grid->width + gx];
}

double controller_occupancy_grid_pose_clearance(
    const ControllerOccupancyGrid *grid,
    double x,
    double z,
    double heading,
    double safety_margin) {
  if (!controller_occupancy_grid_is_ready(grid) ||
      !controller_math_is_finite(x) || !controller_math_is_finite(z) ||
      !controller_math_is_finite(heading)) {
    return -1.0;
  }
  if (grid->edt_dirty) {
    controller_occupancy_grid_update_edt(const_cast<ControllerOccupancyGrid *>(grid));
  }

  const double cos_h = cos(heading);
  const double sin_h = sin(heading);
  const double required_radius = kFootprintCircleRadiusM + std::max(0.0, safety_margin);
  double min_clearance = grid->config.edt_max_distance_m;

  for (int i = 0; i < 3; ++i) {
    const double cx = x + cos_h * kFootprintCircleLocalX[i];
    const double cz = z + sin_h * kFootprintCircleLocalX[i];
    const double d = controller_occupancy_grid_distance_at(grid, cx, cz);
    const double clearance = d - required_radius;
    if (clearance < min_clearance) {
      min_clearance = clearance;
    }
  }
  return min_clearance;
}

int controller_occupancy_grid_pose_collides(
    const ControllerOccupancyGrid *grid,
    double x,
    double z,
    double heading,
    double safety_margin) {
  return controller_occupancy_grid_pose_clearance(grid, x, z, heading, safety_margin) <= 0.0;
}

void controller_occupancy_grid_export_layers(
    const ControllerOccupancyGrid *grid,
    MapCell *persistent_map,
    int *persistent_count,
    int persistent_capacity,
    MapCell *camera_map,
    int *camera_count,
    int camera_capacity,
    MapCell *camera_free_map,
    int *camera_free_count,
    int camera_free_capacity,
    double camera_cell_size) {
  if (persistent_count) *persistent_count = 0;
  if (camera_count) *camera_count = 0;
  if (camera_free_count) *camera_free_count = 0;
  if (!controller_occupancy_grid_is_ready(grid) || !grid->has_touched_bounds) return;

  const int x0 = clamp_int(grid->touched_min_x, 0, grid->width - 1);
  const int x1 = clamp_int(grid->touched_max_x, 0, grid->width - 1);
  const int y0 = clamp_int(grid->touched_min_y, 0, grid->height - 1);
  const int y1 = clamp_int(grid->touched_max_y, 0, grid->height - 1);
  const double cam_step = camera_cell_size > 0.0 ? camera_cell_size : grid->config.cell_size;

  BucketHashTable *cam_occ_table = nullptr;
  BucketHashTable *cam_free_table = nullptr;
  if (camera_map && camera_count) {
    cam_occ_table = (BucketHashTable *)std::malloc(sizeof(BucketHashTable));
    if (cam_occ_table) cam_occ_table->reset();
  }
  if (camera_free_map && camera_free_count) {
    cam_free_table = (BucketHashTable *)std::malloc(sizeof(BucketHashTable));
    if (cam_free_table) cam_free_table->reset();
  }

  for (int gy = y0; gy <= y1; ++gy) {
    for (int gx = x0; gx <= x1; ++gx) {
      const int idx = gy * grid->width + gx;
      const uint8_t cell_state = grid->state[idx];
      if (cell_state == OCC_CELL_UNKNOWN) continue;

      double wx = 0.0, wy = 0.0;
      controller_occupancy_grid_cell_to_world(grid, gx, gy, &wx, &wy);
      const double lo = (double)grid->log_odds[idx];
      const uint8_t flags = grid->source_flags[idx];

      if (cell_state == OCC_CELL_OCCUPIED) {
        const int conf = confidence_from_log_odds(grid, lo);
        if (persistent_map && persistent_count && *persistent_count < persistent_capacity) {
          persistent_map[*persistent_count] = MapCell{wx, wy, conf};
          *persistent_count += 1;
        }
        if ((flags & OCC_SRC_CAMERA_OCC) != 0 && cam_occ_table) {
          cam_occ_table->insert(
              camera_map, camera_count, camera_capacity, cam_step, wx, wy, conf);
        }
      } else if (cell_state == OCC_CELL_FREE &&
                 (flags & OCC_SRC_CAMERA_FREE) != 0 &&
                 cam_free_table) {
        const int fconf = free_confidence_from_log_odds(grid, lo);
        cam_free_table->insert(
            camera_free_map,
            camera_free_count,
            camera_free_capacity,
            cam_step,
            wx,
            wy,
            fconf);
      }
    }
  }

  std::free(cam_occ_table);
  std::free(cam_free_table);
}
