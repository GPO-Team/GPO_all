#include "controller_webots_camera_perception.h"

#include "controller_app_config.h"
#include "controller_math.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
constexpr int kMaxGridW = 320;
constexpr int kMaxGridH = 180;
constexpr int kMaxGridCells = kMaxGridW * kMaxGridH;
constexpr int kMaxPaletteSamples = 160;
constexpr double kClusterGapLimitM = 0.16;

unsigned char s_cell_fg[kMaxGridCells];
unsigned char s_cell_visited[kMaxGridCells];
int s_bfs_queue[kMaxGridCells];

ControllerWebotsCameraPerception s_latest_perception = {};
int s_has_latest_perception = 0;
ControllerWebotsTrackedTarget s_tracked_targets[MAX_CAMERA_TRACKED_TARGETS] = {};

int s_has_active_target = 0;
double s_active_target_x = 0.0;
double s_active_target_z = 0.0;

double s_arm_joints[5] = {0.0, 0.0, 0.0, 0.0, 0.0};
int s_has_arm_joints = 0;

struct PaletteSample {
  double rn;
  double gn;
  double bn;
  double luma;
};

struct RawFragment {
  int min_x;
  int max_x;
  int min_y;
  int max_y;
  int pixel_count;
  double sum_x;
  double sum_rn;
  double sum_gn;
  double sum_bn;
  double sum_sat;
  double sum_luma;
  double sum_luma_sq;
  int grounded;
  int bottom_clipped;
  double floor_range_m;
  double theta_min;
  double theta_max;
  double phi_min;
  double phi_max;
};

struct UnionFind {
  std::vector<int> parent;
  explicit UnionFind(int n) : parent(n) {
    for (int i = 0; i < n; ++i) parent[i] = i;
  }
  int find(int x) {
    while (parent[x] != x) {
      parent[x] = parent[parent[x]];
      x = parent[x];
    }
    return x;
  }
  int unite(int a, int b) {
    const int ra = find(a);
    const int rb = find(b);
    if (ra == rb) return 0;
    parent[rb] = ra;
    return 1;
  }
};

struct ProjectedLidarBeam {
  double angle;
  double range;
};

int is_manipulator_self_mask(int x, int y, int width, int height) {
  if (y >= height - 4) return 1;
  const double arm_yaw = s_has_arm_joints ? s_arm_joints[0] : 0.0;
  const double arm_reach = s_has_arm_joints
                               ? (fabs(s_arm_joints[1]) + fabs(s_arm_joints[2]))
                               : 0.6;
  const double right_start_ratio =
      clamp_value(0.92 - arm_reach * 0.03 + arm_yaw * 0.04, 0.82, 0.95);
  const double top_start_ratio = clamp_value(0.62 - arm_reach * 0.06, 0.42, 0.72);
  if (x >= (int)(width * right_start_ratio) && y >= (int)(height * top_start_ratio)) {
    return 1;
  }
  return 0;
}

int build_dominant_palette(
    const PaletteSample *raw,
    int raw_count,
    double chrom_tol,
    int max_clusters,
    PaletteSample *out_samples,
    int max_out) {
  if (!raw || raw_count <= 0 || !out_samples || max_out <= 0) return 0;

  unsigned char assigned[kMaxPaletteSamples] = {};
  const int safe_raw = std::min(raw_count, kMaxPaletteSamples);
  int out_count = 0;

  for (int cluster = 0; cluster < max_clusters && out_count < max_out; ++cluster) {
    int best_anchor = -1;
    int best_support = 0;
    for (int i = 0; i < safe_raw; ++i) {
      if (assigned[i]) continue;
      int support = 0;
      for (int j = 0; j < safe_raw; ++j) {
        if (assigned[j]) continue;
        const double cd =
            fabs(raw[i].rn - raw[j].rn) +
            fabs(raw[i].gn - raw[j].gn) +
            fabs(raw[i].bn - raw[j].bn);
        if (cd < chrom_tol && fabs(raw[i].luma - raw[j].luma) < 35.0) ++support;
      }
      if (support > best_support) {
        best_support = support;
        best_anchor = i;
      }
    }

    if (best_anchor < 0 || best_support < 3) break;

    const PaletteSample &anchor = raw[best_anchor];
    for (int i = 0; i < safe_raw && out_count < max_out; ++i) {
      if (assigned[i]) continue;
      const double cd =
          fabs(raw[i].rn - anchor.rn) +
          fabs(raw[i].gn - anchor.gn) +
          fabs(raw[i].bn - anchor.bn);
      if (cd < chrom_tol * 1.25 && fabs(raw[i].luma - anchor.luma) < 40.0) {
        assigned[i] = 1;
        out_samples[out_count++] = raw[i];
      }
    }
  }
  return out_count;
}

int matches_palette(
    unsigned char r,
    unsigned char g,
    unsigned char b,
    double luma,
    const PaletteSample *samples,
    int sample_count,
    double chrom_tol,
    double luma_tol) {
  if (!samples || sample_count < 3) return 0;
  const double sum = (double)r + (double)g + (double)b;
  if (sum <= 15.0) return 0;
  const double rn = (double)r / sum;
  const double gn = (double)g / sum;
  const double bn = (double)b / sum;

  int hits = 0;
  for (int i = 0; i < sample_count; ++i) {
    const double cd =
        fabs(rn - samples[i].rn) +
        fabs(gn - samples[i].gn) +
        fabs(bn - samples[i].bn);
    if (cd < chrom_tol && fabs(luma - samples[i].luma) < luma_tol) {
      if (++hits >= 2) return 1;
    }
  }
  return 0;
}

void ensure_camera_projection(
    ControllerWebotsCameraProjection *cam,
    int width,
    int height,
    double effective_fov) {
  if (!cam) return;
  const double safe_fov =
      clamp_value(effective_fov > 1e-6 ? effective_fov : CAMERA_DEFAULT_FOV_RAD, 0.45, 2.40);
  cam->width = width;
  cam->height = height;
  if (!controller_math_is_finite(cam->focal_px) || cam->focal_px <= 1e-6) {
    cam->focal_px = (0.5 * (double)width) / tan(0.5 * safe_fov);
  }

  double ori_norm_sq = 0.0;
  for (int i = 0; i < 9; ++i) {
    if (!controller_math_is_finite(cam->orientation[i])) {
      ori_norm_sq = 0.0;
      break;
    }
    ori_norm_sq += cam->orientation[i] * cam->orientation[i];
  }
  if (ori_norm_sq < 0.5) {
    cam->orientation[0] = 1.0; cam->orientation[1] = 0.0; cam->orientation[2] = 0.0;
    cam->orientation[3] = 0.0; cam->orientation[4] = 1.0; cam->orientation[5] = 0.0;
    cam->orientation[6] = 0.0; cam->orientation[7] = 0.0; cam->orientation[8] = 1.0;
  }

  double pos_finite =
      controller_math_is_finite(cam->position[0]) &&
      controller_math_is_finite(cam->position[1]) &&
      controller_math_is_finite(cam->position[2]);
  if (!pos_finite || cam->position[2] <= 0.05) {
    cam->position[0] = CAMERA_LOCAL_X;
    cam->position[1] = CAMERA_LOCAL_Y;
    cam->position[2] = CAMERA_HEIGHT_ABOVE_FLOOR_M;
  }
}

int compute_horizon_row(const ControllerWebotsCameraProjection *cam) {
  if (!cam || cam->height <= 0) return 90;
  const double cy = 0.5 * (double)cam->height;
  const double r6 = cam->orientation[6];
  const double r8 = cam->orientation[8];
  if (fabs(r8) > 1e-3 && cam->focal_px > 1e-6) {
    const double v_h = cy + cam->focal_px * (r6 / r8);
    if (controller_math_is_finite(v_h)) {
      return (int)clamp_value(round(v_h), 2.0, (double)(cam->height - 6));
    }
  }
  return cam->height / 2;
}

int ipm_project_pixel_to_floor(
    const ControllerWebotsCameraProjection *cam,
    double u,
    double v,
    double *out_ground_range) {
  if (!cam || cam->width <= 0 || cam->height <= 0 || cam->focal_px <= 1e-6) return 0;
  const double cx = 0.5 * (double)cam->width;
  const double cy = 0.5 * (double)cam->height;
  const double f = cam->focal_px;

  // Webots camera axes: +X forward, +Y left, +Z up.
  const double vx = 1.0;
  const double vy = (cx - u) / f;
  const double vz = (cy - v) / f;

  const double *R = cam->orientation;
  const double dx = R[0] * vx + R[1] * vy + R[2] * vz;
  const double dy = R[3] * vx + R[4] * vy + R[5] * vz;
  const double dz = R[6] * vx + R[7] * vy + R[8] * vz;

  if (!controller_math_is_finite(dz) || dz >= -1e-3 || cam->position[2] <= 0.02) {
    return 0;
  }

  const double t = -cam->position[2] / dz;
  if (!controller_math_is_finite(t) || t <= 0.0) return 0;
  const double ground_dist = hypot(t * dx, t * dy);
  if (out_ground_range) {
    *out_ground_range = clamp_value(ground_dist, 0.14, 6.0);
  }
  return 1;
}

double estimate_ipm_visual_range(
    const ControllerWebotsCameraProjection *cam,
    int min_x,
    int max_x,
    int min_y,
    int max_y,
    int *out_grounded,
    int *out_bottom_clipped) {
  const int horizon_y = compute_horizon_row(cam);
  const int clipped = (max_y >= cam->height - 5) ? 1 : 0;
  const double mid_u = 0.5 * (double)(min_x + max_x);

  if (out_bottom_clipped) *out_bottom_clipped = clipped;

  double range_m = 0.0;
  if (!clipped && max_y > horizon_y + 2 &&
      ipm_project_pixel_to_floor(cam, mid_u, (double)max_y, &range_m)) {
    if (out_grounded) *out_grounded = 1;
    return range_m;
  }

  if (clipped) {
    double bottom_edge_range = 1.05;
    if (!ipm_project_pixel_to_floor(cam, mid_u, (double)(cam->height - 1), &bottom_edge_range)) {
      bottom_edge_range = 1.05;
    }
    const double horiz_fill =
        clamp_value((double)(max_x - min_x + 1) / fmax((double)cam->width, 1.0), 0.05, 0.95);
    const double vert_fill =
        clamp_value((double)(max_y - min_y + 1) / fmax((double)cam->height, 1.0), 0.05, 0.95);
    const double fill = fmax(horiz_fill, vert_fill);
    if (out_grounded) *out_grounded = 1;
    return clamp_value(bottom_edge_range * (1.0 - 0.55 * fill), 0.18, bottom_edge_range);
  }

  if (out_grounded) *out_grounded = 0;
  if (ipm_project_pixel_to_floor(cam, mid_u, (double)std::max(max_y, horizon_y + 4), &range_m)) {
    return range_m;
  }
  return CAMERA_RANGE_FALLBACK_M;
}

void assign_geometric_classification(ControllerWebotsDetectedObject *obj, int horizon_y) {
  if (!obj) return;
  const double phys_w = obj->features[8];
  const double phys_h = obj->features[9];
  const int crosses_horizon = (obj->min_y <= horizon_y - 3);
  const int low_profile =
      obj->lidar_confirmed ? 0
                           : ((obj->low_profile_confirmed ||
                               (!crosses_horizon && !obj->bottom_clipped && phys_h < 0.34 &&
                                phys_w < 0.90))
                                  ? 1
                                  : 0);
  obj->low_profile_confirmed = low_profile;
  obj->type = low_profile ? CAMERA_OBJECT_TARGET_BLUE : CAMERA_OBJECT_OBSTACLE;
  std::snprintf(
      obj->label,
      sizeof(obj->label),
      "%s",
      low_profile ? "compact_obstacle" : "obstacle");
  const double support_conf = clamp_value((double)obj->pixel_count / 140.0, 0.0, 1.0);
  const double base_conf = 0.68 + 0.22 * support_conf + (obj->features[11] > 0.5 ? 0.04 : 0.0);
  obj->confidence = clamp_value(
      obj->lidar_confirmed ? fmax(base_conf, 0.90) : base_conf,
      0.65,
      0.99);
  obj->score = obj->confidence;
}

void update_tracked_target_memory(
    const ControllerWebotsDetectedObject *obj, double now_time) {
  if (!obj || obj->occluded_by_lidar) return;
  if (!obj->low_profile_confirmed && obj->features[9] >= 0.34) return;

  int best_idx = -1;
  double best_dist = 0.40;
  for (int i = 0; i < MAX_CAMERA_TRACKED_TARGETS; ++i) {
    if (!s_tracked_targets[i].active) continue;
    const double d = hypot(
        s_tracked_targets[i].world_x - obj->world_x,
        s_tracked_targets[i].world_z - obj->world_z);
    if (d < best_dist) {
      best_dist = d;
      best_idx = i;
    }
  }

  if (best_idx < 0) {
    int oldest_idx = 0;
    double oldest_time = 1e18;
    for (int i = 0; i < MAX_CAMERA_TRACKED_TARGETS; ++i) {
      if (!s_tracked_targets[i].active) {
        best_idx = i;
        break;
      }
      if (s_tracked_targets[i].last_seen_time < oldest_time) {
        oldest_time = s_tracked_targets[i].last_seen_time;
        oldest_idx = i;
      }
    }
    if (best_idx < 0) best_idx = oldest_idx;

    std::memset(&s_tracked_targets[best_idx], 0, sizeof(ControllerWebotsTrackedTarget));
    s_tracked_targets[best_idx].active = 1;
    s_tracked_targets[best_idx].type = obj->type;
    std::snprintf(
        s_tracked_targets[best_idx].label,
        sizeof(s_tracked_targets[best_idx].label),
        "%s",
        obj->label);
    s_tracked_targets[best_idx].world_x = obj->world_x;
    s_tracked_targets[best_idx].world_z = obj->world_z;
    s_tracked_targets[best_idx].confidence = obj->confidence;
    s_tracked_targets[best_idx].seen_count = 1;
    s_tracked_targets[best_idx].lidar_confirmed = obj->lidar_confirmed;
    s_tracked_targets[best_idx].low_profile_confirmed = obj->low_profile_confirmed;
    s_tracked_targets[best_idx].last_seen_time = now_time;
    return;
  }

  ControllerWebotsTrackedTarget *slot = &s_tracked_targets[best_idx];
  const double alpha = obj->lidar_confirmed ? 0.35 : 0.22;
  slot->world_x = (1.0 - alpha) * slot->world_x + alpha * obj->world_x;
  slot->world_z = (1.0 - alpha) * slot->world_z + alpha * obj->world_z;
  slot->seen_count += 1;
  slot->lidar_confirmed = slot->lidar_confirmed || obj->lidar_confirmed;
  slot->low_profile_confirmed = slot->low_profile_confirmed || obj->low_profile_confirmed;
  slot->confidence = clamp_value(std::max(slot->confidence, obj->confidence) + 0.02, 0.0, 0.99);
  slot->last_seen_time = now_time;
}

void project_lidar_to_camera(
    const float *ranges,
    int resolution,
    double fov,
    double min_trace_range,
    double max_trace_range,
    double sensor_local_x,
    double sensor_local_y,
    double cam_local_x,
    double cam_local_y,
    std::vector<ProjectedLidarBeam> *out_beams) {
  out_beams->clear();
  if (!ranges || resolution <= 1 || fov <= 1e-6) return;

  out_beams->reserve((size_t)resolution);

  for (int i = 0; i < resolution; ++i) {
    const double r = (double)ranges[i];
    if (!controller_math_is_finite(r) || r < min_trace_range || r >= max_trace_range - 0.02) {
      continue;
    }
    const double alpha = (double)i / (double)(resolution - 1);
    const double beam_angle = -0.5 * fov + alpha * fov;

    const double px = sensor_local_x + r * cos(-beam_angle);
    const double py = sensor_local_y + r * sin(-beam_angle);
    const double dx = px - cam_local_x;
    const double dy = py - cam_local_y;
    const double cam_range = hypot(dx, dy);
    if (cam_range < min_trace_range || cam_range >= max_trace_range - 0.02) continue;

    out_beams->push_back(ProjectedLidarBeam{atan2(-dy, dx), cam_range});
  }
}

int query_projected_lidar_sector(
    const std::vector<ProjectedLidarBeam> &beams,
    double center_angle,
    double half_window,
    double max_trace_range,
    double *out_min_range,
    double *out_median_range) {
  if (beams.empty()) return 0;

  std::vector<double> hits;
  hits.reserve(64);
  double min_hit = max_trace_range;

  for (const ProjectedLidarBeam &beam : beams) {
    if (fabs(wrap_angle(beam.angle - center_angle)) > half_window) continue;
    if (beam.range < min_hit) min_hit = beam.range;
    hits.push_back(beam.range);
  }

  if (hits.empty()) return 0;
  std::sort(hits.begin(), hits.end());
  if (out_min_range) *out_min_range = min_hit;
  if (out_median_range) *out_median_range = hits[hits.size() / 2];
  return (int)hits.size();
}
}  // namespace

void controller_webots_camera_set_active_target(
    int active, double target_world_x, double target_world_z) {
  s_has_active_target = active ? 1 : 0;
  s_active_target_x = target_world_x;
  s_active_target_z = target_world_z;
}

void controller_webots_camera_set_manipulator_joints(const double joints[5]) {
  if (!joints) return;
  for (int i = 0; i < 5; ++i) s_arm_joints[i] = joints[i];
  s_has_arm_joints = 1;
}

int controller_webots_camera_perception_confirm_range(
    ControllerWebotsCameraPerception *perception, double measured_range) {
  if (!perception || !perception->visible) return 0;
  if (!controller_math_is_finite(measured_range) || measured_range <= 0.05) {
    return perception->fallback_range_m > 0.05 ? 1 : 0;
  }

  if (perception->fallback_range_m > 0.05) {
    if (fabs(perception->fallback_range_m - measured_range) <= 0.45) {
      perception->fallback_range_m = measured_range;
      perception->confidence_boost += 2;
    }
  } else {
    perception->fallback_range_m = measured_range;
    perception->confidence_boost += 1;
  }
  return 1;
}

int controller_webots_camera_perception_analyze(
    const unsigned char *image,
    int width,
    int height,
    double effective_fov,
    double min_obstacle_score,
    ControllerWebotsCameraPerception *perception) {
  (void)min_obstacle_score;
  if (!image || !perception || width <= 4 || height <= 4) return -1;

  const ControllerWebotsCameraProjection caller_camera = perception->camera;
  memset(perception, 0, sizeof(*perception));
  perception->camera = caller_camera;
  ensure_camera_projection(&perception->camera, width, height, effective_fov);

  const int horizon_y = compute_horizon_row(&perception->camera);
  const double cx = 0.5 * (double)width;
  const double cy = 0.5 * (double)height;
  const double focal_px = perception->camera.focal_px;

  PaletteSample raw_floor[kMaxPaletteSamples];
  int raw_floor_count = 0;
  const int floor_rows[3] = {
      height - 5,
      height - 9,
      height - 14
  };
  for (int r_idx = 0; r_idx < 3; ++r_idx) {
    const int sy = floor_rows[r_idx];
    if (sy <= horizon_y || sy >= height) continue;
    for (int sx = 4; sx < width - 4; sx += 8) {
      if (is_manipulator_self_mask(sx, sy, width, height)) continue;
      const int idx = (sy * width + sx) * 4;
      const double b = image[idx + 0];
      const double g = image[idx + 1];
      const double r = image[idx + 2];
      const double sum = r + g + b;
      const double luma = 0.299 * r + 0.587 * g + 0.114 * b;
      const double max_c = std::max({r, g, b});
      const double min_c = std::min({r, g, b});
      if (luma > 210.0 && (max_c - min_c) < 25.0) continue;
      if (sum > 15.0 && raw_floor_count < kMaxPaletteSamples) {
        raw_floor[raw_floor_count++] = PaletteSample{r / sum, g / sum, b / sum, luma};
      }
    }
  }
  PaletteSample floor_samples[kMaxPaletteSamples];
  const int floor_sample_count = build_dominant_palette(
      raw_floor, raw_floor_count, 0.085, 3, floor_samples, kMaxPaletteSamples);

  PaletteSample raw_sky[kMaxPaletteSamples];
  int raw_sky_count = 0;
  const int sky_rows[3] = {2, 6, 10};
  for (int r_idx = 0; r_idx < 3; ++r_idx) {
    const int sy = sky_rows[r_idx];
    if (sy <= 0 || sy >= horizon_y) continue;
    for (int sx = 4; sx < width - 4; sx += 8) {
      const int idx = (sy * width + sx) * 4;
      const double b = image[idx + 0];
      const double g = image[idx + 1];
      const double r = image[idx + 2];
      const double sum = r + g + b;
      const double luma = 0.299 * r + 0.587 * g + 0.114 * b;
      if (sum > 15.0 && raw_sky_count < kMaxPaletteSamples) {
        raw_sky[raw_sky_count++] = PaletteSample{r / sum, g / sum, b / sum, luma};
      }
    }
  }
  PaletteSample sky_samples[kMaxPaletteSamples];
  const int sky_sample_count = build_dominant_palette(
      raw_sky, raw_sky_count, 0.085, 2, sky_samples, kMaxPaletteSamples);

  const int stride = 2;
  const int y_start = std::max(2, (int)(height * 0.12));
  const int y_end = std::min(height - 4, (int)(height * 0.96));
  const int x_start = 2;
  const int x_end = width - 2;

  const int gw = std::min(kMaxGridW, (x_end - x_start + stride - 1) / stride);
  const int gh = std::min(kMaxGridH, (y_end - y_start + stride - 1) / stride);
  if (gw <= 2 || gh <= 2) return 0;

  const int grid_count = gw * gh;
  memset(s_cell_fg, 0, (size_t)grid_count);
  memset(s_cell_visited, 0, (size_t)grid_count);

  for (int gy = 0; gy < gh; ++gy) {
    const int y = y_start + gy * stride;
    for (int gx = 0; gx < gw; ++gx) {
      const int x = x_start + gx * stride;
      if (is_manipulator_self_mask(x, y, width, height)) continue;

      const int idx = (y * width + x) * 4;
      const unsigned char b = image[idx + 0];
      const unsigned char g = image[idx + 1];
      const unsigned char r = image[idx + 2];
      const double luma = 0.299 * r + 0.587 * g + 0.114 * b;

      if (y >= horizon_y) {
        if (!matches_palette(r, g, b, luma, floor_samples, floor_sample_count, 0.095, 45.0)) {
          s_cell_fg[gy * gw + gx] = 1;
        }
      } else {
        if (!matches_palette(r, g, b, luma, sky_samples, sky_sample_count, 0.095, 40.0)) {
          s_cell_fg[gy * gw + gx] = 1;
        }
      }
    }
  }

  std::vector<RawFragment> fragments;
  const int dx8[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
  const int dy8[8] = {-1, -1, -1, 0, 0, 1, 1, 1};

  for (int gy = 0; gy < gh; ++gy) {
    for (int gx = 0; gx < gw; ++gx) {
      const int start_idx = gy * gw + gx;
      if (!s_cell_fg[start_idx] || s_cell_visited[start_idx]) continue;

      int q_head = 0;
      int q_tail = 0;
      s_bfs_queue[q_tail++] = start_idx;
      s_cell_visited[start_idx] = 1;

      int cell_count = 0;
      double sum_x = 0.0;
      double sum_rn = 0.0, sum_gn = 0.0, sum_bn = 0.0;
      double sum_sat = 0.0, sum_luma = 0.0, sum_luma_sq = 0.0;
      int min_px = width, max_px = 0, min_py = height, max_py = 0;

      while (q_head < q_tail) {
        const int cur = s_bfs_queue[q_head++];
        const int cy_cell = cur / gw;
        const int cx_cell = cur % gw;
        const int px = x_start + cx_cell * stride;
        const int py = y_start + cy_cell * stride;

        const int pidx = (py * width + px) * 4;
        const double pb = image[pidx + 0];
        const double pg = image[pidx + 1];
        const double pr = image[pidx + 2];
        const double psum = std::max(pr + pg + pb, 1.0);
        const double pmax = std::max({pr, pg, pb});
        const double pmin = std::min({pr, pg, pb});
        const double pluma = (0.299 * pr + 0.587 * pg + 0.114 * pb) / 255.0;

        cell_count += 1;
        sum_x += (double)px;
        sum_rn += pr / psum;
        sum_gn += pg / psum;
        sum_bn += pb / psum;
        sum_sat += (pmax > 1.0 ? (pmax - pmin) / pmax : 0.0);
        sum_luma += pluma;
        sum_luma_sq += pluma * pluma;

        if (px < min_px) min_px = px;
        if (px > max_px) max_px = px;
        if (py < min_py) min_py = py;
        if (py > max_py) max_py = py;

        for (int dir = 0; dir < 8; ++dir) {
          const int nx = cx_cell + dx8[dir];
          const int ny = cy_cell + dy8[dir];
          if (nx < 0 || nx >= gw || ny < 0 || ny >= gh) continue;
          const int n_idx = ny * gw + nx;
          if (!s_cell_visited[n_idx] && s_cell_fg[n_idx]) {
            s_cell_visited[n_idx] = 1;
            s_bfs_queue[q_tail++] = n_idx;
          }
        }
      }

      if (cell_count < 6 || max_py < (int)(height * 0.15)) continue;

      RawFragment frag = {};
      frag.min_x = min_px;
      frag.max_x = max_px;
      frag.min_y = min_py;
      frag.max_y = max_py;
      frag.pixel_count = cell_count;
      frag.sum_x = sum_x;
      frag.sum_rn = sum_rn;
      frag.sum_gn = sum_gn;
      frag.sum_bn = sum_bn;
      frag.sum_sat = sum_sat;
      frag.sum_luma = sum_luma;
      frag.sum_luma_sq = sum_luma_sq;
      frag.floor_range_m = estimate_ipm_visual_range(
          &perception->camera,
          min_px,
          max_px,
          min_py,
          max_py,
          &frag.grounded,
          &frag.bottom_clipped);
      frag.theta_min = atan2((double)min_px - cx, focal_px);
      frag.theta_max = atan2((double)max_px - cx, focal_px);
      frag.phi_min = atan2((double)min_py - cy, focal_px);
      frag.phi_max = atan2((double)max_py - cy, focal_px);
      fragments.push_back(frag);
    }
  }

  const int n_frags = (int)fragments.size();
  if (n_frags > 0) {
    UnionFind uf(n_frags);

    auto angular_gap = [](double a0, double a1, double b0, double b1) {
      return std::max(0.0, std::max(a0, b0) - std::min(a1, b1));
    };

    // Single-linkage spatial graph over all raw fragments (in 2D polar/angular coordinates):
    // - Two floor-grounded fragments merge if horizontal + radial floor gap < 0.16 m.
    // - Elevated shelves / upper panels / nested crossbars merge into taller neighbors
    //   and bridge across them when 2D metric surface gap < 0.16 m.
    for (int i = 0; i < n_frags; ++i) {
      for (int j = i + 1; j < n_frags; ++j) {
        const RawFragment &a = fragments[i];
        const RawFragment &b = fragments[j];

        const double d_theta = angular_gap(a.theta_min, a.theta_max, b.theta_min, b.theta_max);
        const double d_phi = angular_gap(a.phi_min, a.phi_max, b.phi_min, b.phi_max);

        const int a_contains_b_shelf =
            a.grounded && a.min_y <= b.min_y + 8 && b.max_y < a.max_y - 8 &&
            a.min_y <= horizon_y + 2;
        const int b_contains_a_shelf =
            b.grounded && b.min_y <= a.min_y + 8 && a.max_y < b.max_y - 8 &&
            b.min_y <= horizon_y + 2;

        if (!a.grounded || !b.grounded) {
          const double r_ref =
              a.grounded ? a.floor_range_m : (b.grounded ? b.floor_range_m : 2.0);
          if (hypot(d_theta * r_ref, d_phi * r_ref) < kClusterGapLimitM) {
            uf.unite(i, j);
          }
        } else if (a_contains_b_shelf || b_contains_a_shelf) {
          const double r_frame = a_contains_b_shelf ? a.floor_range_m : b.floor_range_m;
          if (hypot(d_theta * r_frame, d_phi * r_frame) < kClusterGapLimitM) {
            uf.unite(i, j);
          }
        } else {
          const double r_ref = fmin(a.floor_range_m, b.floor_range_m);
          const double horiz_gap = d_theta * r_ref;
          const double vert_gap = d_phi * r_ref;
          const double rad_gap =
              (a.bottom_clipped && b.bottom_clipped)
                  ? 0.0
                  : fabs(a.floor_range_m - b.floor_range_m);
          if (hypot(horiz_gap, rad_gap) < kClusterGapLimitM && vert_gap < 0.22) {
            uf.unite(i, j);
          }
        }
      }
    }

    struct MergedCluster {
      int active;
      int min_x;
      int max_x;
      int min_y;
      int max_y;
      int pixel_count;
      double sum_x;
      double sum_rn;
      double sum_gn;
      double sum_bn;
      double sum_sat;
      double sum_luma;
      double sum_luma_sq;
    };
    std::vector<MergedCluster> merged((size_t)n_frags);
    for (int i = 0; i < n_frags; ++i) merged[i] = MergedCluster{};

    for (int i = 0; i < n_frags; ++i) {
      const int r = uf.find(i);
      const RawFragment &f = fragments[i];
      MergedCluster &m = merged[r];
      if (!m.active) {
        m.active = 1;
        m.min_x = f.min_x;
        m.max_x = f.max_x;
        m.min_y = f.min_y;
        m.max_y = f.max_y;
      } else {
        m.min_x = std::min(m.min_x, f.min_x);
        m.max_x = std::max(m.max_x, f.max_x);
        m.min_y = std::min(m.min_y, f.min_y);
        m.max_y = std::max(m.max_y, f.max_y);
      }
      m.pixel_count += f.pixel_count;
      m.sum_x += f.sum_x;
      m.sum_rn += f.sum_rn;
      m.sum_gn += f.sum_gn;
      m.sum_bn += f.sum_bn;
      m.sum_sat += f.sum_sat;
      m.sum_luma += f.sum_luma;
      m.sum_luma_sq += f.sum_luma_sq;
    }

    std::vector<ControllerWebotsDetectedObject> candidates;
    for (const MergedCluster &m : merged) {
      if (!m.active || m.pixel_count < 14) continue;
      const int bbox_w = std::max(1, m.max_x - m.min_x + 1);
      const int bbox_h = std::max(1, m.max_y - m.min_y + 1);
      if (m.max_y < horizon_y + 2 || bbox_h < 6) continue;

      int grounded = 0;
      int bottom_clipped = 0;
      const double visual_range = estimate_ipm_visual_range(
          &perception->camera,
          m.min_x,
          m.max_x,
          m.min_y,
          m.max_y,
          &grounded,
          &bottom_clipped);
      if (!grounded) continue;

      const double theta_min = atan2((double)m.min_x - cx, focal_px);
      const double theta_max = atan2((double)m.max_x - cx, focal_px);
      const double mid_x = 0.5 * (double)(m.min_x + m.max_x);
      const double center_offset = clamp_value((mid_x - cx) / fmax(cx, 1.0), -1.0, 1.0);
      const double angle = 0.5 * (theta_min + theta_max);
      const double half_angle = 0.5 * (theta_max - theta_min);
      const double aspect = (double)bbox_w / (double)bbox_h;

      const double mean_luma = m.sum_luma / (double)m.pixel_count;
      const double luma_var =
          std::max(0.0, (m.sum_luma_sq / (double)m.pixel_count) - mean_luma * mean_luma);
      const double phys_w = clamp_value(((double)bbox_w * visual_range) / focal_px, 0.02, 6.0);
      const double phys_h = clamp_value(((double)bbox_h * visual_range) / focal_px, 0.02, 6.0);

      ControllerWebotsDetectedObject det = {};
      det.min_x = m.min_x;
      det.max_x = m.max_x;
      det.min_y = m.min_y;
      det.max_y = m.max_y;
      det.pixel_count = m.pixel_count;
      det.center_offset = center_offset;
      det.angle = angle;
      det.half_angle_width = half_angle;
      det.visual_range_m = visual_range;
      det.range_m = visual_range;
      det.bottom_clipped = bottom_clipped;

      det.features[0] = m.sum_rn / (double)m.pixel_count;
      det.features[1] = m.sum_gn / (double)m.pixel_count;
      det.features[2] = m.sum_bn / (double)m.pixel_count;
      det.features[3] = m.sum_sat / (double)m.pixel_count;
      det.features[4] = mean_luma;
      det.features[5] = clamp_value(std::sqrt(luma_var) * 3.0, 0.0, 1.0);
      det.features[6] = clamp_value(aspect, 0.0, 3.0) / 3.0;
      det.features[7] = clamp_value((double)(horizon_y - m.min_y) / (double)bbox_h, 0.0, 1.0);
      det.features[8] = phys_w;
      det.features[9] = phys_h;
      det.features[10] = (m.min_y <= horizon_y - 3) ? 1.0 : 0.0;
      det.features[11] = (m.max_y >= horizon_y + 6) ? 1.0 : 0.0;

      assign_geometric_classification(&det, horizon_y);
      candidates.push_back(det);
    }

    std::sort(
        candidates.begin(),
        candidates.end(),
        [](const ControllerWebotsDetectedObject &a, const ControllerWebotsDetectedObject &b) {
          const double score_a =
              (double)a.pixel_count / 300.0 - 0.30 * a.range_m - 0.10 * fabs(a.angle);
          const double score_b =
              (double)b.pixel_count / 300.0 - 0.30 * b.range_m - 0.10 * fabs(b.angle);
          return score_a > score_b;
        });

    const int copy_count = std::min((int)candidates.size(), MAX_CAMERA_DETECTED_OBJECTS);
    for (int i = 0; i < copy_count; ++i) {
      perception->objects[perception->object_count++] = candidates[(size_t)i];
    }
  }

  int best_cam_idx = -1;
  double best_cam_rank = -1e9;
  for (int i = 0; i < perception->object_count; ++i) {
    const ControllerWebotsDetectedObject &obj = perception->objects[i];
    const double edge_angle = fmax(0.0, fabs(obj.angle) - obj.half_angle_width);
    if (edge_angle > 0.55) continue;
    const double rank =
        obj.confidence +
        fmin((double)obj.pixel_count / 300.0, 0.35) -
        0.25 * edge_angle -
        0.15 * obj.range_m;
    if (rank > best_cam_rank) {
      best_cam_rank = rank;
      best_cam_idx = i;
    }
  }
  if (best_cam_idx >= 0) {
    const ControllerWebotsDetectedObject &p = perception->objects[best_cam_idx];
    perception->visible = 1;
    perception->detection_count = p.pixel_count;
    perception->score = p.confidence;
    perception->center_offset = p.center_offset;
    perception->angle = p.angle;
    perception->fallback_range_m = p.range_m;
    std::snprintf(perception->obstacle_label, sizeof(perception->obstacle_label), "%s", p.label);
    perception->confidence_boost = 2 + (int)clamp_value(round(p.confidence * 4.0), 1.0, 4.0);
  }

  s_latest_perception = *perception;
  s_has_latest_perception = 1;
  return 0;
}

int controller_webots_camera_perception_fuse_lidar(
    ControllerWebotsCameraPerception *perception,
    const float *lidar_ranges,
    int lidar_resolution,
    double lidar_fov,
    double range_search_window,
    double min_trace_range,
    double max_trace_range,
    double sensor_local_x,
    double sensor_local_y,
    double robot_x,
    double robot_z,
    double robot_heading,
    double now_time) {
  if (!perception) return 0;

  const double sensor_origin_x =
      robot_x + cos(robot_heading) * sensor_local_x - sin(robot_heading) * sensor_local_y;
  const double sensor_origin_z =
      robot_z + sin(robot_heading) * sensor_local_x + cos(robot_heading) * sensor_local_y;
  const int lidar_ready =
      lidar_ranges && lidar_resolution > 1 && lidar_fov > 1e-6;
  const int cam_w = perception->camera.width > 0 ? perception->camera.width : CAMERA_FRAME_WIDTH;
  const int cam_h = perception->camera.height > 0 ? perception->camera.height : CAMERA_FRAME_HEIGHT;
  const int cam_pose_provided =
      controller_math_is_finite(perception->camera.position[2]) &&
      perception->camera.position[2] > 0.05;
  double cam_local_x = sensor_local_x;
  double cam_local_y = sensor_local_y;
  if (cam_pose_provided) {
    const double rel_x = perception->camera.position[0] - robot_x;
    const double rel_y = perception->camera.position[1] - robot_z;
    const double c = cos(robot_heading);
    const double s = sin(robot_heading);
    const double local_dx = c * rel_x + s * rel_y;
    const double local_dy = -s * rel_x + c * rel_y;
    if (hypot(local_dx, local_dy) <= 0.80) {
      cam_local_x = local_dx;
      cam_local_y = local_dy;
    } else {
      cam_local_x = CAMERA_LOCAL_X;
      cam_local_y = CAMERA_LOCAL_Y;
    }
  }

  ensure_camera_projection(&perception->camera, cam_w, cam_h, CAMERA_DEFAULT_FOV_RAD);
  const double focal_px = perception->camera.focal_px;
  const int horizon_y = compute_horizon_row(&perception->camera);

  std::vector<ProjectedLidarBeam> projected_beams;
  if (lidar_ready) {
    project_lidar_to_camera(
        lidar_ranges,
        lidar_resolution,
        lidar_fov,
        min_trace_range,
        max_trace_range,
        sensor_local_x,
        sensor_local_y,
        cam_local_x,
        cam_local_y,
        &projected_beams);
  }

  perception->observed_at = now_time;
  perception->lidar_available = lidar_ready ? 1 : 0;

  int any_confirmed = 0;
  int has_occluding_lidar = 0;
  double occluding_lidar_range = max_trace_range;
  double occluding_lidar_angle = 0.0;
  double occluding_lidar_offset = 0.0;
  int occluding_pixel_support = 0;

  for (int i = 0; i < perception->object_count; ++i) {
    ControllerWebotsDetectedObject *obj = &perception->objects[i];
    const int is_tall_object = (obj->min_y <= horizon_y - 3);
    const int bottom_clipped = obj->bottom_clipped || (obj->max_y >= cam_h - 5);
    const double sector_pad = fmax(0.04, fmin(range_search_window * 0.25, 0.08));
    const double half_window = obj->half_angle_width + sector_pad;
    const int lidar_covers =
        lidar_ready && fabs(obj->angle) <= (0.5 * lidar_fov + half_window);

    double lidar_min_r = max_trace_range;
    double lidar_med_r = max_trace_range;
    const int hit_count =
        lidar_covers
            ? query_projected_lidar_sector(
                  projected_beams,
                  obj->angle,
                  half_window,
                  max_trace_range,
                  &lidar_min_r,
                  &lidar_med_r)
            : 0;

    obj->occluded_by_lidar = 0;

    if (hit_count >= 2) {
      obj->lidar_range_m = lidar_med_r;
      const double occlusion_margin = fmax(0.45, 0.20 * obj->visual_range_m);

      if (!bottom_clipped && obj->visual_range_m > 0.20 &&
          (lidar_med_r + occlusion_margin < obj->visual_range_m)) {
        // Closer obstacle in LiDAR beams is occluding this further visual object.
        obj->occluded_by_lidar = 1;
        obj->lidar_confirmed = 0;
        obj->low_profile_confirmed = 0;
        obj->range_m = obj->visual_range_m;
        any_confirmed = 1;
        if (!has_occluding_lidar || lidar_med_r < occluding_lidar_range) {
          has_occluding_lidar = 1;
          occluding_lidar_range = lidar_med_r;
          occluding_lidar_angle = obj->angle;
          occluding_lidar_offset = obj->center_offset;
          occluding_pixel_support = obj->pixel_count;
        }
      } else if (is_tall_object || bottom_clipped ||
                 fabs(lidar_med_r - obj->visual_range_m) <= 0.65) {
        obj->lidar_confirmed = 1;
        obj->low_profile_confirmed = 0;
        obj->range_m = lidar_min_r <= lidar_med_r ? lidar_min_r : lidar_med_r;
        obj->features[10] = 1.0;
        any_confirmed = 1;
      } else {
        obj->lidar_confirmed = 0;
        obj->low_profile_confirmed = 1;
        obj->range_m = obj->visual_range_m;
        obj->features[10] = 0.0;
      }
    } else if (lidar_covers) {
      obj->lidar_confirmed = 0;
      obj->low_profile_confirmed = is_tall_object ? 0 : 1;
      obj->lidar_range_m = max_trace_range;
      obj->range_m = obj->visual_range_m;
      obj->features[10] = is_tall_object ? 1.0 : 0.0;
    }

    const double bbox_w = (double)std::max(1, obj->max_x - obj->min_x + 1);
    const double bbox_h = (double)std::max(1, obj->max_y - obj->min_y + 1);
    obj->features[8] = clamp_value((bbox_w * obj->range_m) / focal_px, 0.02, 6.0);
    obj->features[9] = clamp_value((bbox_h * obj->range_m) / focal_px, 0.02, 6.0);

    const double world_angle = robot_heading - obj->angle;
    obj->world_x = sensor_origin_x + cos(world_angle) * obj->range_m;
    obj->world_z = sensor_origin_z + sin(world_angle) * obj->range_m;

    assign_geometric_classification(obj, horizon_y);

    const int is_compact = (obj->low_profile_confirmed || obj->features[9] < 0.34) ? 1 : 0;
    if (is_compact && !obj->occluded_by_lidar && s_has_active_target &&
        hypot(obj->world_x - s_active_target_x, obj->world_z - s_active_target_z) <= 0.45) {
      obj->is_pickup_target = 1;
    } else {
      obj->is_pickup_target = 0;
    }

    if (is_compact && !obj->occluded_by_lidar) {
      update_tracked_target_memory(obj, now_time);
    }
  }

  int count = perception->object_count;
  for (int i = 0; i < count; ++i) {
    for (int j = i + 1; j < count; ) {
      ControllerWebotsDetectedObject &a = perception->objects[i];
      ControllerWebotsDetectedObject &b = perception->objects[j];
      if (a.occluded_by_lidar != b.occluded_by_lidar) {
        ++j;
        continue;
      }
      const double world_dist = hypot(a.world_x - b.world_x, a.world_z - b.world_z);
      const double angle_overlap =
          fabs(a.angle - b.angle) <= (a.half_angle_width + b.half_angle_width + 0.05);
      if (world_dist <= 0.28 && angle_overlap) {
        const double theta_min =
            std::min(a.angle - a.half_angle_width, b.angle - b.half_angle_width);
        const double theta_max =
            std::max(a.angle + a.half_angle_width, b.angle + b.half_angle_width);
        if (b.pixel_count > a.pixel_count) {
          a = b;
        }
        a.angle = 0.5 * (theta_min + theta_max);
        a.half_angle_width = 0.5 * (theta_max - theta_min);
        for (int m = j; m + 1 < count; ++m) {
          perception->objects[m] = perception->objects[m + 1];
        }
        --count;
      } else {
        ++j;
      }
    }
  }
  perception->object_count = count;

  int best_target_idx = -1;
  double best_target_rank = -1.0;
  for (int i = 0; i < perception->object_count; ++i) {
    const ControllerWebotsDetectedObject &obj = perception->objects[i];
    if (!obj.is_pickup_target || obj.occluded_by_lidar) continue;
    const double rank =
        obj.confidence + (obj.lidar_confirmed ? 0.15 : 0.0) -
        0.15 * fabs(obj.center_offset) - 0.10 * obj.range_m;
    if (rank > best_target_rank) {
      best_target_rank = rank;
      best_target_idx = i;
    }
  }

  if (best_target_idx >= 0) {
    const ControllerWebotsDetectedObject &t = perception->objects[best_target_idx];
    perception->target_visible = 1;
    perception->target_type = t.type;
    std::snprintf(perception->target_label, sizeof(perception->target_label), "%s", t.label);
    perception->target_score = t.score;
    perception->target_center_offset = t.center_offset;
    perception->target_angle = t.angle;
    perception->target_half_angle = t.half_angle_width;
    perception->target_range_m = t.range_m;
    perception->target_lidar_range_m = t.lidar_range_m;
    perception->target_lidar_confirmed = t.lidar_confirmed;
    perception->target_low_profile = t.low_profile_confirmed;
    perception->target_world_x = t.world_x;
    perception->target_world_z = t.world_z;
    perception->target_confidence = t.confidence;
  } else {
    perception->target_visible = 0;
  }

  int best_obstacle_idx = -1;
  double best_obstacle_range = 1e9;
  for (int i = 0; i < perception->object_count; ++i) {
    const ControllerWebotsDetectedObject &obj = perception->objects[i];
    if (obj.is_pickup_target || obj.occluded_by_lidar) continue;

    const double inner_angle = fmax(0.0, fabs(obj.angle) - obj.half_angle_width);
    const double inner_lateral_m = sin(inner_angle) * obj.range_m;
    if (obj.range_m > 1.85 || inner_angle > 0.45 || inner_lateral_m > 0.45) continue;

    if (obj.range_m < best_obstacle_range) {
      best_obstacle_range = obj.range_m;
      best_obstacle_idx = i;
    }
  }

  if (has_occluding_lidar &&
      (best_obstacle_idx < 0 || occluding_lidar_range < best_obstacle_range)) {
    perception->visible = 1;
    perception->detection_count = occluding_pixel_support;
    perception->score = 0.90;
    perception->center_offset = occluding_lidar_offset;
    perception->angle = occluding_lidar_angle;
    perception->fallback_range_m = occluding_lidar_range;
    perception->obstacle_lidar_confirmed = 1;
    std::snprintf(perception->obstacle_label, sizeof(perception->obstacle_label), "%s", "obstacle");
    perception->confidence_boost = 5;
  } else if (best_obstacle_idx >= 0) {
    const ControllerWebotsDetectedObject &p = perception->objects[best_obstacle_idx];
    perception->visible = 1;
    perception->detection_count = p.pixel_count;
    perception->score = p.confidence;
    perception->center_offset = p.center_offset;
    perception->angle = p.angle;
    perception->fallback_range_m = p.range_m;
    perception->obstacle_lidar_confirmed = p.lidar_confirmed;
    std::snprintf(perception->obstacle_label, sizeof(perception->obstacle_label), "%s", p.label);
    perception->confidence_boost =
        2 + (int)clamp_value(round(p.confidence * 4.0), 1.0, 4.0) + (p.lidar_confirmed ? 2 : 0);
  } else if (perception->object_count > 0) {
    int fallback_idx = -1;
    for (int i = 0; i < perception->object_count; ++i) {
      const ControllerWebotsDetectedObject &obj = perception->objects[i];
      if (obj.occluded_by_lidar) continue;
      if (!obj.lidar_confirmed && obj.range_m > 2.20) continue;
      if (fallback_idx < 0 ||
          obj.pixel_count > perception->objects[fallback_idx].pixel_count) {
        fallback_idx = i;
      }
    }
    if (fallback_idx >= 0) {
      const ControllerWebotsDetectedObject &p = perception->objects[fallback_idx];
      perception->visible = 1;
      perception->detection_count = p.pixel_count;
      perception->score = p.confidence;
      perception->center_offset = p.center_offset;
      perception->angle = p.angle;
      perception->fallback_range_m = p.range_m;
      perception->obstacle_lidar_confirmed = p.lidar_confirmed;
      std::snprintf(perception->obstacle_label, sizeof(perception->obstacle_label), "%s", p.label);
      perception->confidence_boost = p.lidar_confirmed ? 4 : 2;
    } else {
      perception->visible = 0;
      perception->detection_count = 0;
      perception->score = 0.0;
      perception->center_offset = 0.0;
      perception->angle = 0.0;
      perception->fallback_range_m = 0.0;
      perception->confidence_boost = 0;
      perception->obstacle_lidar_confirmed = 0;
      perception->obstacle_label[0] = '\0';
    }
  } else {
    perception->visible = 0;
    perception->detection_count = 0;
    perception->score = 0.0;
    perception->center_offset = 0.0;
    perception->angle = 0.0;
    perception->fallback_range_m = 0.0;
    perception->confidence_boost = 0;
    perception->obstacle_lidar_confirmed = 0;
    perception->obstacle_label[0] = '\0';
  }

  s_latest_perception = *perception;
  s_has_latest_perception = 1;
  return any_confirmed;
}

int controller_webots_camera_get_latest_perception(
    ControllerWebotsCameraPerception *out_perception) {
  if (!out_perception || !s_has_latest_perception) return 0;
  *out_perception = s_latest_perception;
  return 1;
}

int controller_webots_camera_is_point_inside_detected_object(
    double world_x,
    double world_z,
    double robot_x,
    double robot_z,
    double robot_margin_m,
    char *out_label,
    size_t out_label_size) {
  if (!s_has_latest_perception || s_latest_perception.object_count <= 0) return 0;

  const double margin = clamp_value(robot_margin_m, 0.05, 0.12);
  const int limit = std::min(s_latest_perception.object_count, MAX_CAMERA_DETECTED_OBJECTS);

  for (int i = 0; i < limit; ++i) {
    const ControllerWebotsDetectedObject &obj = s_latest_perception.objects[i];
    if (obj.occluded_by_lidar || obj.pixel_count < 24 || obj.confidence < 0.65) continue;
    if (hypot(obj.world_x, obj.world_z) <= 1e-4 && !obj.lidar_confirmed) continue;

    const double sx = obj.world_x - robot_x;
    const double sz = obj.world_z - robot_z;
    const double surface_dist = hypot(sx, sz);
    if (surface_dist < 0.14 || surface_dist > 1.20) continue;

    const double ux = sx / surface_dist;
    const double uz = sz / surface_dist;
    const double wx = world_x - robot_x;
    const double wz = world_z - robot_z;

    const double along_ray = wx * ux + wz * uz;
    const double perp_ray = fabs(-wx * uz + wz * ux);

    const int is_compact = (obj.low_profile_confirmed || obj.features[9] < 0.34) ? 1 : 0;
    const double est_width = clamp_value(obj.features[8], is_compact ? 0.25 : 0.35, 3.0);
    const double est_depth =
        is_compact
            ? clamp_value(obj.features[8], 0.25, 0.55)
            : clamp_value(fmin(fmax(obj.features[8] * 0.50, 0.35), 0.70), 0.35, 0.70);

    const double front_limit = surface_dist - margin;
    const double back_limit = surface_dist + est_depth + margin;
    const double lateral_limit = 0.5 * est_width + margin;

    if (along_ray >= front_limit &&
        along_ray <= back_limit &&
        perp_ray <= lateral_limit) {
      if (out_label && out_label_size > 0) {
        std::snprintf(out_label, out_label_size, "%s", obj.label);
      }
      return 1;
    }
  }

  return 0;
}

int controller_webots_camera_count_box_matches(
    const ControllerWebotsCameraPerception *frame,
    const double position[3],
    const double orientation[9],
    const double size[3]) {
  if (!frame || !position || !orientation || !size) return 0;
  if (frame->camera.width <= 0 || frame->camera.height <= 0 ||
      !controller_math_is_finite(frame->camera.focal_px) ||
      frame->camera.focal_px <= 1e-6) {
    return 0;
  }
  for (int i = 0; i < 3; ++i) {
    if (!controller_math_is_finite(position[i]) ||
        !controller_math_is_finite(size[i]) || size[i] <= 0.0 ||
        !controller_math_is_finite(frame->camera.position[i])) {
      return 0;
    }
  }
  for (int i = 0; i < 9; ++i) {
    if (!controller_math_is_finite(orientation[i]) ||
        !controller_math_is_finite(frame->camera.orientation[i])) {
      return 0;
    }
  }

  const double half_x = 0.5 * size[0];
  const double half_y = 0.5 * size[1];
  const double half_z = 0.5 * size[2];
  const double cx = 0.5 * (double)frame->camera.width;
  const double cy = 0.5 * (double)frame->camera.height;
  const double f = frame->camera.focal_px;

  double proj_min_x = 1e18;
  double proj_max_x = -1e18;
  double proj_min_y = 1e18;
  double proj_max_y = -1e18;
  int valid_corners = 0;

  for (int sx = -1; sx <= 1; sx += 2) {
    for (int sy = -1; sy <= 1; sy += 2) {
      for (int sz = -1; sz <= 1; sz += 2) {
        const double lx = sx * half_x;
        const double ly = sy * half_y;
        const double lz = sz * half_z;

        const double wx =
            position[0] + orientation[0] * lx + orientation[1] * ly + orientation[2] * lz;
        const double wy =
            position[1] + orientation[3] * lx + orientation[4] * ly + orientation[5] * lz;
        const double wz =
            position[2] + orientation[6] * lx + orientation[7] * ly + orientation[8] * lz;

        const double dx = wx - frame->camera.position[0];
        const double dy = wy - frame->camera.position[1];
        const double dz = wz - frame->camera.position[2];

        const double cam_x = frame->camera.orientation[0] * dx +
                             frame->camera.orientation[3] * dy +
                             frame->camera.orientation[6] * dz;
        const double cam_y = frame->camera.orientation[1] * dx +
                             frame->camera.orientation[4] * dy +
                             frame->camera.orientation[7] * dz;
        const double cam_z = frame->camera.orientation[2] * dx +
                             frame->camera.orientation[5] * dy +
                             frame->camera.orientation[8] * dz;

        if (cam_x <= 0.04) continue;
        const double u = cx - f * (cam_y / cam_x);
        const double v = cy - f * (cam_z / cam_x);
        if (u < proj_min_x) proj_min_x = u;
        if (u > proj_max_x) proj_max_x = u;
        if (v < proj_min_y) proj_min_y = v;
        if (v > proj_max_y) proj_max_y = v;
        ++valid_corners;
      }
    }
  }

  if (valid_corners < 8) return 0;
  if (proj_min_x < 0.0 || proj_max_x >= (double)frame->camera.width ||
      proj_min_y < 0.0 || proj_max_y >= (double)frame->camera.height) {
    return 0;
  }

  const double box_dx = position[0] - frame->camera.position[0];
  const double box_dy = position[1] - frame->camera.position[1];
  const double box_dist_xy = hypot(box_dx, box_dy);

  const double pad_x = fmax(5.0, 0.35 * (proj_max_x - proj_min_x));
  const double pad_y = fmax(5.0, 0.35 * (proj_max_y - proj_min_y));
  const double exp_min_x = proj_min_x - pad_x;
  const double exp_max_x = proj_max_x + pad_x;
  const double exp_min_y = proj_min_y - pad_y;
  const double exp_max_y = proj_max_y + pad_y;

  const double proj_cx = 0.5 * (proj_min_x + proj_max_x);
  const double proj_cy = 0.5 * (proj_min_y + proj_max_y);
  const double world_tol = fmax(0.12, 2.0 * fmax(size[0], size[1]));

  int matches = 0;
  const int obj_limit = std::min(frame->object_count, MAX_CAMERA_DETECTED_OBJECTS);
  for (int i = 0; i < obj_limit; ++i) {
    const ControllerWebotsDetectedObject &obj = frame->objects[i];
    if (obj.occluded_by_lidar) continue;

    const double obj_cx = 0.5 * (double)(obj.min_x + obj.max_x);
    const double obj_cy = 0.5 * (double)(obj.min_y + obj.max_y);

    const int overlaps =
        (double)obj.max_x >= exp_min_x && (double)obj.min_x <= exp_max_x &&
        (double)obj.max_y >= exp_min_y && (double)obj.min_y <= exp_max_y;
    const int center_close =
        fabs(obj_cx - proj_cx) <= fmax(8.0, 0.65 * (proj_max_x - proj_min_x)) &&
        fabs(obj_cy - proj_cy) <= fmax(8.0, 0.65 * (proj_max_y - proj_min_y));

    if (!overlaps && !center_close) continue;

    const double obj_range = obj.range_m > 0.05 ? obj.range_m : obj.visual_range_m;
    if (obj_range > 0.05 && fabs(obj_range - box_dist_xy) > world_tol) continue;

    if (hypot(obj.world_x, obj.world_z) > 1e-4 || obj.lidar_confirmed) {
      if (hypot(obj.world_x - position[0], obj.world_z - position[1]) > world_tol) continue;
    }

    ++matches;
  }
  return matches;
}

int controller_webots_camera_get_best_target(
    double robot_x,
    double robot_z,
    double now_time,
    double max_age_seconds,
    ControllerWebotsTrackedTarget *out_target) {
  if (!out_target) return 0;
  int best_idx = -1;
  double best_score = -1e9;

  for (int i = 0; i < MAX_CAMERA_TRACKED_TARGETS; ++i) {
    const ControllerWebotsTrackedTarget &t = s_tracked_targets[i];
    if (!t.active) continue;
    if (max_age_seconds > 0.0 && now_time - t.last_seen_time > max_age_seconds) continue;

    const double dist = hypot(t.world_x - robot_x, t.world_z - robot_z);
    const double score =
        t.confidence * 2.0 +
        (t.lidar_confirmed ? 0.5 : 0.0) +
        fmin((double)t.seen_count * 0.05, 0.6) -
        dist * 0.35;
    if (score > best_score) {
      best_score = score;
      best_idx = i;
    }
  }

  if (best_idx < 0) return 0;
  *out_target = s_tracked_targets[best_idx];
  return 1;
}

void controller_webots_camera_reset_tracked_targets(void) {
  std::memset(s_tracked_targets, 0, sizeof(s_tracked_targets));
  std::memset(&s_latest_perception, 0, sizeof(s_latest_perception));
  s_has_latest_perception = 0;
}
