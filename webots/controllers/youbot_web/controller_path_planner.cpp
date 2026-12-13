#include "controller_path_planner.h"

#include "controller_app_config.h"
#include "controller_math.h"
#include "controller_zone_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace {
struct HeapNode {
  double f;
  int idx;
};

struct HeapCompare {
  bool operator()(const HeapNode &a, const HeapNode &b) const {
    return a.f > b.f;
  }
};

struct BfsNode {
  int idx;
  double dist;
};

int point_zones_ok(
    const ZoneData *zones,
    int room_zone_index,
    double x,
    double y,
    double zone_clearance_m) {
  if (!zones || zones->count <= 0) return 1;
  if (room_zone_index >= 0 && room_zone_index < zones->count) {
    const LimitZone *room = &zones->zones[room_zone_index];
    if (!controller_zone_geometry_point_in(x, y, room) ||
        controller_zone_geometry_point_near_boundary(x, y, room, zone_clearance_m * 0.72)) {
      return 0;
    }
  }
  for (int i = 0; i < zones->count; ++i) {
    if (i == room_zone_index) continue;
    if (controller_zone_geometry_point_near(x, y, &zones->zones[i], zone_clearance_m)) {
      return 0;
    }
  }
  return 1;
}

int point_ok_with_escape(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double x,
    double y,
    double robot_clearance_m,
    double zone_clearance_m,
    double escape_origin_x,
    double escape_origin_z,
    double escape_radius_m) {
  if (!point_zones_ok(zones, room_zone_index, x, y, zone_clearance_m)) {
    return 0;
  }

  if (grid && controller_occupancy_grid_is_ready(grid)) {
    int gx = 0, gy = 0;
    if (!controller_occupancy_grid_world_to_cell(grid, x, y, &gx, &gy)) {
      return 0;
    }
    const double d = controller_occupancy_grid_distance_at(grid, x, y);
    if (escape_radius_m > 0.0 &&
        hypot(x - escape_origin_x, y - escape_origin_z) <= escape_radius_m) {
      return d + 1e-4 >= fmin(robot_clearance_m, 0.10);
    }
    if (d + 1e-4 < robot_clearance_m) return 0;
  }

  return 1;
}

int goal_pose_has_body_clearance(
    const ControllerOccupancyGrid *grid,
    double x,
    double z,
    double robot_clearance_m) {
  if (!grid || !controller_occupancy_grid_is_ready(grid)) return 1;
  if (robot_clearance_m < ROBOT_HALF_WIDTH_M - 1e-4) return 1;
  const double safety_margin = fmax(0.0, robot_clearance_m - ROBOT_HALF_WIDTH_M);
  for (int k = 0; k < 8; ++k) {
    const double heading = (double)k * (PI / 8.0);
    if (controller_occupancy_grid_pose_clearance(grid, x, z, heading, safety_margin) >= 0.0) {
      return 1;
    }
  }
  return 0;
}

int segment_ok_with_escape(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double ax,
    double ay,
    double bx,
    double by,
    double robot_clearance_m,
    double zone_clearance_m,
    double escape_origin_x,
    double escape_origin_z,
    double escape_radius_m) {
  const double dist = hypot(bx - ax, by - ay);
  const int steps = std::max(1, (int)ceil(dist / 0.05));
  for (int s = 0; s <= steps; ++s) {
    const double t = (double)s / (double)steps;
    const double px = ax + (bx - ax) * t;
    const double py = ay + (by - ay) * t;
    if (!point_ok_with_escape(
            grid,
            zones,
            room_zone_index,
            px,
            py,
            robot_clearance_m,
            zone_clearance_m,
            escape_origin_x,
            escape_origin_z,
            escape_radius_m)) {
      return 0;
    }
  }
  return 1;
}

double grid_distance_or_clear(
    const ControllerOccupancyGrid *grid, double wx, double wz) {
  if (!grid || !controller_occupancy_grid_is_ready(grid)) return 2.50;
  int gx = 0, gy = 0;
  if (!controller_occupancy_grid_world_to_cell(grid, wx, wz, &gx, &gy)) return -1.0;
  return controller_occupancy_grid_distance_at(grid, wx, wz);
}

int run_theta_star_roi(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double start_x,
    double start_z,
    double goal_x,
    double goal_z,
    double detour_clearance,
    double zone_clearance_m,
    double roi_pad_m,
    int max_expansions,
    SurveyPoint *out_path,
    int *out_count,
    int *out_start_connected,
    int *out_hit_limit) {
  if (out_start_connected) *out_start_connected = 0;
  if (out_hit_limit) *out_hit_limit = 0;

  const double step_m =
      (grid && controller_occupancy_grid_is_ready(grid))
          ? fmax(0.12, grid->config.cell_size * 2.0)
          : 0.16;

  double min_x = std::min(start_x, goal_x) - roi_pad_m;
  double max_x = std::max(start_x, goal_x) + roi_pad_m;
  double min_z = std::min(start_z, goal_z) - roi_pad_m;
  double max_z = std::max(start_z, goal_z) + roi_pad_m;

  if (grid && controller_occupancy_grid_is_ready(grid)) {
    min_x = std::max(min_x, grid->config.min_x + 0.05);
    max_x = std::min(max_x, grid->config.max_x - 0.05);
    min_z = std::max(min_z, grid->config.min_y + 0.05);
    max_z = std::min(max_z, grid->config.max_y - 0.05);
  }

  const int cols = std::max(3, (int)ceil((max_x - min_x) / step_m) + 1);
  const int rows = std::max(3, (int)ceil((max_z - min_z) / step_m) + 1);
  if (cols * rows > 120000) {
    if (out_hit_limit) *out_hit_limit = 1;
    return 0;
  }

  auto to_grid = [&](double wx, double wz, int *gx, int *gz) {
    *gx = (int)clamp_value(round((wx - min_x) / step_m), 0.0, (double)(cols - 1));
    *gz = (int)clamp_value(round((wz - min_z) / step_m), 0.0, (double)(rows - 1));
  };
  auto to_world = [&](int gx, int gz, double *wx, double *wz) {
    *wx = min_x + (double)gx * step_m;
    *wz = min_z + (double)gz * step_m;
  };

  int sgx = 0, sgz = 0, ggx = 0, ggz = 0;
  to_grid(start_x, start_z, &sgx, &sgz);
  to_grid(goal_x, goal_z, &ggx, &ggz);

  const int total = cols * rows;
  const int start_idx = sgz * cols + sgx;
  const int goal_idx = ggz * cols + ggx;

  std::vector<double> g_cost((size_t)total, 1e18);
  std::vector<int> parent((size_t)total, -1);
  std::vector<unsigned char> closed((size_t)total, 0);
  std::vector<signed char> passable_cache((size_t)total, -1);

  auto is_node_passable = [&](int idx) -> int {
    if (passable_cache[(size_t)idx] >= 0) return passable_cache[(size_t)idx];
    const int nx = idx % cols;
    const int nz = idx / cols;
    double wx = 0.0, wz = 0.0;
    to_world(nx, nz, &wx, &wz);
    const int ok = point_ok_with_escape(
        grid, zones, room_zone_index, wx, wz, detour_clearance, zone_clearance_m, 0.0, 0.0, 0.0);
    passable_cache[(size_t)idx] = (signed char)(ok ? 1 : 0);
    return ok;
  };

  std::vector<HeapNode> heap;
  heap.reserve(512);

  const int dx8[8] = {1, -1, 0, 0, 1, 1, -1, -1};
  const int dz8[8] = {0, 0, 1, -1, 1, -1, 1, -1};

  g_cost[(size_t)start_idx] = 0.0;
  parent[(size_t)start_idx] = start_idx;

  if (point_ok_with_escape(
          grid, zones, room_zone_index, start_x, start_z, detour_clearance, zone_clearance_m, 0.0, 0.0, 0.0)) {
    double sx_w = 0.0, sz_w = 0.0;
    to_world(sgx, sgz, &sx_w, &sz_w);
    heap.push_back(HeapNode{hypot(goal_x - sx_w, goal_z - sz_w), start_idx});
    std::push_heap(heap.begin(), heap.end(), HeapCompare{});
  } else {
    // Robot started tight against a cabinet/wall inside nominal C-Space inflation.
    // Walk locally out of the pinched border without jumping across walls to seed valid Theta* starts.
    const double d_start = grid_distance_or_clear(grid, start_x, start_z);
    const int start_zone_ok = point_zones_ok(zones, room_zone_index, start_x, start_z, zone_clearance_m);
    std::vector<unsigned char> bfs_seen((size_t)total, 0);
    std::vector<BfsNode> bfs_q;
    bfs_q.reserve(128);
    bfs_seen[(size_t)start_idx] = 1;
    bfs_q.push_back(BfsNode{start_idx, 0.0});

    for (size_t head = 0; head < bfs_q.size(); ++head) {
      const BfsNode cur = bfs_q[head];
      const int ux = cur.idx % cols;
      const int uz = cur.idx / cols;
      double uwx = 0.0, uwz = 0.0;
      to_world(ux, uz, &uwx, &uwz);
      const double du = grid_distance_or_clear(grid, uwx, uwz);

      for (int dir = 0; dir < 8; ++dir) {
        const int vx = ux + dx8[dir];
        const int vz = uz + dz8[dir];
        if (vx < 0 || vx >= cols || vz < 0 || vz >= rows) continue;
        const int v_idx = vz * cols + vx;
        if (bfs_seen[(size_t)v_idx]) continue;

        double vwx = 0.0, vwz = 0.0;
        to_world(vx, vz, &vwx, &vwz);
        if (hypot(vwx - start_x, vwz - start_z) > 1.05) continue;

        const double dv = grid_distance_or_clear(grid, vwx, vwz);
        if (dv < 0.0) continue;

        // Forbid crossing occupied cells unless stepping directly out of a boundary cell with rising clearance
        const double d_mid = grid_distance_or_clear(grid, 0.5 * (uwx + vwx), 0.5 * (uwz + vwz));
        if (dv + 1e-4 < fmin(du, detour_clearance) - 0.03) continue;
        if (d_mid < 0.025 && du >= 0.03) continue;
        if (dv < 0.025 && d_start >= 0.03) continue;
        if (start_zone_ok && !point_zones_ok(zones, room_zone_index, vwx, vwz, zone_clearance_m)) {
          continue;
        }

        const double step_dist = hypot(vwx - uwx, vwz - uwz);
        const double next_g = cur.dist + step_dist;
        bfs_seen[(size_t)v_idx] = 1;
        g_cost[(size_t)v_idx] = next_g;
        parent[(size_t)v_idx] = cur.idx;

        if (point_ok_with_escape(
                grid, zones, room_zone_index, vwx, vwz, detour_clearance, zone_clearance_m, 0.0, 0.0, 0.0)) {
          passable_cache[(size_t)v_idx] = 1;
          heap.push_back(HeapNode{next_g + hypot(goal_x - vwx, goal_z - vwz), v_idx});
          std::push_heap(heap.begin(), heap.end(), HeapCompare{});
        } else {
          bfs_q.push_back(BfsNode{v_idx, next_g});
        }
      }
    }
  }

  if (out_start_connected) *out_start_connected = !heap.empty() ? 1 : 0;
  if (heap.empty()) return 0;

  int expansions = 0;
  int found = 0;

  while (!heap.empty() && expansions < max_expansions) {
    std::pop_heap(heap.begin(), heap.end(), HeapCompare{});
    const HeapNode cur = heap.back();
    heap.pop_back();

    if (closed[(size_t)cur.idx]) continue;
    closed[(size_t)cur.idx] = 1;
    ++expansions;

    if (cur.idx == goal_idx) {
      found = 1;
      break;
    }

    const int ux = cur.idx % cols;
    const int uz = cur.idx / cols;
    double uwx = 0.0, uwz = 0.0;
    to_world(ux, uz, &uwx, &uwz);

    // Direct visibility jump straight to exact goal if clear.
    if (segment_ok_with_escape(
            grid,
            zones,
            room_zone_index,
            uwx,
            uwz,
            goal_x,
            goal_z,
            detour_clearance,
            zone_clearance_m,
            0.0,
            0.0,
            0.0)) {
      const double g_direct = g_cost[(size_t)cur.idx] + hypot(goal_x - uwx, goal_z - uwz);
      if (g_direct < g_cost[(size_t)goal_idx]) {
        g_cost[(size_t)goal_idx] = g_direct;
        parent[(size_t)goal_idx] = cur.idx;
        heap.push_back(HeapNode{g_direct, goal_idx});
        std::push_heap(heap.begin(), heap.end(), HeapCompare{});
      }
    }

    const int p_idx = parent[(size_t)cur.idx];
    double pwx = 0.0, pwz = 0.0;
    if (p_idx >= 0 && p_idx != cur.idx && p_idx != start_idx) {
      to_world(p_idx % cols, p_idx / cols, &pwx, &pwz);
    }

    for (int dir = 0; dir < 8; ++dir) {
      const int vx = ux + dx8[dir];
      const int vz = uz + dz8[dir];
      if (vx < 0 || vx >= cols || vz < 0 || vz >= rows) continue;
      const int v_idx = vz * cols + vx;
      if (v_idx == goal_idx || closed[(size_t)v_idx] || !is_node_passable(v_idx)) continue;

      double vwx = 0.0, vwz = 0.0;
      to_world(vx, vz, &vwx, &vwz);

      double cand_g = g_cost[(size_t)cur.idx] + hypot(vwx - uwx, vwz - uwz);
      int cand_parent = cur.idx;

      // Theta* any-angle line-of-sight parent shortcutting
      if (p_idx >= 0 && p_idx != cur.idx && p_idx != start_idx && is_node_passable(p_idx) &&
          segment_ok_with_escape(
              grid,
              zones,
              room_zone_index,
              pwx,
              pwz,
              vwx,
              vwz,
              detour_clearance,
              zone_clearance_m,
              0.0,
              0.0,
              0.0)) {
        const double shortcut_g = g_cost[(size_t)p_idx] + hypot(vwx - pwx, vwz - pwz);
        if (shortcut_g < cand_g) {
          cand_g = shortcut_g;
          cand_parent = p_idx;
        }
      }

      if (cand_g + 1e-6 < g_cost[(size_t)v_idx]) {
        g_cost[(size_t)v_idx] = cand_g;
        parent[(size_t)v_idx] = cand_parent;
        const double h = hypot(goal_x - vwx, goal_z - vwz);
        heap.push_back(HeapNode{cand_g + h, v_idx});
        std::push_heap(heap.begin(), heap.end(), HeapCompare{});
      }
    }
  }

  if (out_hit_limit) {
    *out_hit_limit = (!found && !heap.empty() && expansions >= max_expansions) ? 1 : 0;
  }
  if (!found || parent[(size_t)goal_idx] < 0) return 0;

  std::vector<SurveyPoint> rev;
  rev.push_back(SurveyPoint{goal_x, goal_z});
  int trace = parent[(size_t)goal_idx];
  int guard = 0;
  while (trace >= 0 && trace != start_idx && guard++ < total) {
    double wx = 0.0, wz = 0.0;
    to_world(trace % cols, trace / cols, &wx, &wz);
    if (hypot(wx - rev.back().x, wz - rev.back().y) > 0.05) {
      rev.push_back(SurveyPoint{wx, wz});
    }
    if (parent[(size_t)trace] == trace) break;
    trace = parent[(size_t)trace];
  }
  rev.push_back(SurveyPoint{start_x, start_z});
  std::reverse(rev.begin(), rev.end());

  // String-pulling shortcut smoothing (preserve start -> escape vertex when start was pinched)
  std::vector<SurveyPoint> smooth;
  smooth.push_back(rev[0]);
  size_t anchor = 0;
  while (anchor + 1 < rev.size()) {
    size_t furthest = anchor + 1;
    for (size_t k = rev.size() - 1; k > anchor + 1; --k) {
      if (segment_ok_with_escape(
              grid,
              zones,
              room_zone_index,
              rev[anchor].x,
              rev[anchor].y,
              rev[k].x,
              rev[k].y,
              detour_clearance,
              zone_clearance_m,
              start_x,
              start_z,
              anchor == 0 ? 0.30 : 0.0)) {
        furthest = k;
        break;
      }
    }
    smooth.push_back(rev[furthest]);
    anchor = furthest;
  }

  const int copy_count = std::min((int)smooth.size(), CONTROLLER_PATH_MAX_WAYPOINTS);
  for (int i = 0; i < copy_count; ++i) {
    out_path[i] = smooth[(size_t)i];
  }
  if (copy_count == CONTROLLER_PATH_MAX_WAYPOINTS) {
    out_path[CONTROLLER_PATH_MAX_WAYPOINTS - 1] = SurveyPoint{goal_x, goal_z};
  }
  *out_count = copy_count;
  return copy_count >= 2;
}

void find_local_escape_subgoal(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double robot_x,
    double robot_z,
    double target_x,
    double target_z,
    double *out_x,
    double *out_z) {
  double best_x = target_x;
  double best_z = target_z;
  double best_score = -1e9;
  const double d_start = grid_distance_or_clear(grid, robot_x, robot_z);
  const double to_t_dist = hypot(target_x - robot_x, target_z - robot_z);
  const double ux = to_t_dist > 1e-6 ? (target_x - robot_x) / to_t_dist : 1.0;
  const double uz = to_t_dist > 1e-6 ? (target_z - robot_z) / to_t_dist : 0.0;

  for (int k = 0; k < 24; ++k) {
    const double ang = (double)k * (2.0 * PI / 24.0);
    for (double r = 0.25; r <= 0.75 + 1e-6; r += 0.25) {
      const double cx = robot_x + cos(ang) * r;
      const double cz = robot_z + sin(ang) * r;
      if (!point_zones_ok(zones, room_zone_index, cx, cz, 0.04)) continue;
      const double dc = grid_distance_or_clear(grid, cx, cz);
      if (dc <= fmax(0.02, d_start)) continue;
      const double align = cos(ang) * ux + sin(ang) * uz;
      const double score = dc * 2.5 + 0.35 * align;
      if (score > best_score) {
        best_score = score;
        best_x = cx;
        best_z = cz;
      }
    }
  }
  *out_x = best_x;
  *out_z = best_z;
}

int goal_is_enclosed(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double goal_x,
    double goal_z,
    double robot_x,
    double robot_z,
    double robot_clearance_m,
    double zone_clearance_m) {
  if (!grid || !controller_occupancy_grid_is_ready(grid)) return 0;
  if (hypot(robot_x - goal_x, robot_z - goal_z) <= 0.35) return 0;

  const double step_m = fmax(0.12, grid->config.cell_size * 2.0);
  const double half_span = 2.0;
  const double min_x = goal_x - half_span;
  const double min_z = goal_z - half_span;
  const int span = (int)ceil((2.0 * half_span) / step_m) + 1;
  const int total = span * span;
  if (span <= 2 || total > 4096) return 0;

  auto to_grid = [&](double wx, double wz, int *gx, int *gz) {
    *gx = (int)clamp_value(round((wx - min_x) / step_m), 0.0, (double)(span - 1));
    *gz = (int)clamp_value(round((wz - min_z) / step_m), 0.0, (double)(span - 1));
  };
  auto to_world = [&](int gx, int gz, double *wx, double *wz) {
    *wx = min_x + (double)gx * step_m;
    *wz = min_z + (double)gz * step_m;
  };

  int ggx = 0, ggz = 0;
  to_grid(goal_x, goal_z, &ggx, &ggz);
  const int start_idx = ggz * span + ggx;

  std::vector<unsigned char> seen((size_t)total, 0);
  std::vector<int> q;
  q.reserve(256);
  seen[(size_t)start_idx] = 1;
  q.push_back(start_idx);

  const int dx8[8] = {1, -1, 0, 0, 1, 1, -1, -1};
  const int dz8[8] = {0, 0, 1, -1, 1, -1, 1, -1};

  for (size_t head = 0; head < q.size(); ++head) {
    const int cur = q[head];
    const int ux = cur % span;
    const int uz = cur / span;
    double uwx = 0.0, uwz = 0.0;
    to_world(ux, uz, &uwx, &uwz);

    if (hypot(uwx - goal_x, uwz - goal_z) >= 1.75 ||
        hypot(uwx - robot_x, uwz - robot_z) <= 0.35) {
      return 0;
    }

    for (int dir = 0; dir < 8; ++dir) {
      const int vx = ux + dx8[dir];
      const int vz = uz + dz8[dir];
      if (vx < 0 || vx >= span || vz < 0 || vz >= span) continue;
      const int v_idx = vz * span + vx;
      if (seen[(size_t)v_idx]) continue;

      double vwx = 0.0, vwz = 0.0;
      to_world(vx, vz, &vwx, &vwz);
      if (!point_ok_with_escape(
              grid, zones, room_zone_index, vwx, vwz, robot_clearance_m, zone_clearance_m, 0.0, 0.0, 0.0) ||
          !goal_pose_has_body_clearance(grid, vwx, vwz, robot_clearance_m)) {
        continue;
      }
      if (!segment_ok_with_escape(
              grid, zones, room_zone_index, uwx, uwz, vwx, vwz,
              robot_clearance_m, zone_clearance_m, 0.0, 0.0, 0.0)) {
        continue;
      }
      seen[(size_t)v_idx] = 1;
      q.push_back(v_idx);
    }
  }
  return 1;
}
}  // namespace

ControllerPathPlannerConfig controller_path_planner_default_config(void) {
  return ControllerPathPlannerConfig{
      ROBOT_HALF_WIDTH_M + 0.025,
      ZONE_CLEARANCE,
      0.75,
      0.90,
      25000,
  };
}

void controller_path_planner_state_reset(ControllerPathPlannerState *state) {
  if (!state) return;
  std::memset(state, 0, sizeof(*state));
  state->target_waypoint_index = -1;
}

int controller_path_planner_point_passable(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double x,
    double y,
    double robot_clearance_m,
    double zone_clearance_m) {
  return point_ok_with_escape(
      grid, zones, room_zone_index, x, y, robot_clearance_m, zone_clearance_m, 0.0, 0.0, 0.0);
}

int controller_path_planner_segment_passable(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double ax,
    double ay,
    double bx,
    double by,
    double robot_clearance_m,
    double zone_clearance_m) {
  return segment_ok_with_escape(
      grid, zones, room_zone_index, ax, ay, bx, by, robot_clearance_m, zone_clearance_m, 0.0, 0.0, 0.0);
}

ControllerPathStatus controller_path_planner_evaluate(
    ControllerPathPlannerState *state,
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    int waypoint_index,
    double robot_x,
    double robot_z,
    double raw_target_x,
    double raw_target_z,
    int snap_if_occupied,
    const ControllerPathPlannerConfig *config,
    ControllerPathPlannerOutput *output) {
  (void)snap_if_occupied;
  if (!state || !output) return CONTROLLER_PATH_BLOCKED;
  std::memset(output, 0, sizeof(*output));
  const ControllerPathPlannerConfig cfg =
      config ? *config : controller_path_planner_default_config();

  const double resolved_tx = raw_target_x;
  const double resolved_tz = raw_target_z;

  // Universal rule: any waypoint (intermediate or final) that itself sits inside occupied C-Space,
  // violates 0.60x0.40 m body clearance, or lies in a limit zone is skipped immediately.
  if (!controller_path_planner_point_passable(
          grid, zones, room_zone_index, raw_target_x, raw_target_z, cfg.robot_clearance_m, cfg.zone_clearance_m) ||
      !goal_pose_has_body_clearance(grid, raw_target_x, raw_target_z, cfg.robot_clearance_m)) {
    controller_path_planner_state_reset(state);
    state->target_waypoint_index = waypoint_index;
    state->status = CONTROLLER_PATH_SKIP_WAYPOINT;
    output->status = CONTROLLER_PATH_SKIP_WAYPOINT;
    output->subgoal_x = raw_target_x;
    output->subgoal_z = raw_target_z;
    output->resolved_target_x = raw_target_x;
    output->resolved_target_z = raw_target_z;
    return CONTROLLER_PATH_SKIP_WAYPOINT;
  }

  output->resolved_target_x = resolved_tx;
  output->resolved_target_z = resolved_tz;

  const int start_passable = controller_path_planner_point_passable(
      grid, zones, room_zone_index, robot_x, robot_z, cfg.robot_clearance_m, cfg.zone_clearance_m);

  // Direct unobstructed path from robot to target (only relax start radius when start itself is tight)
  if (segment_ok_with_escape(
          grid,
          zones,
          room_zone_index,
          robot_x,
          robot_z,
          resolved_tx,
          resolved_tz,
          cfg.robot_clearance_m,
          cfg.zone_clearance_m,
          robot_x,
          robot_z,
          start_passable ? 0.0 : 0.24)) {
    state->active = 1;
    state->target_waypoint_index = waypoint_index;
    state->path_count = 2;
    state->path[0] = SurveyPoint{robot_x, robot_z};
    state->path[1] = SurveyPoint{resolved_tx, resolved_tz};
    state->resolved_target_x = resolved_tx;
    state->resolved_target_z = resolved_tz;
    state->target_snapped = 0;
    state->last_plan_x = robot_x;
    state->last_plan_z = robot_z;
    state->grid_revision = grid ? grid->revision : 0;
    state->status = CONTROLLER_PATH_DIRECT;

    output->status = CONTROLLER_PATH_DIRECT;
    output->subgoal_x = resolved_tx;
    output->subgoal_z = resolved_tz;
    output->detour_active = 0;
    return CONTROLLER_PATH_DIRECT;
  }

  const int grid_rev = grid ? grid->revision : 0;
  int cache_valid =
      state->active &&
      state->target_waypoint_index == waypoint_index &&
      state->path_count >= 2 &&
      hypot(state->resolved_target_x - resolved_tx, state->resolved_target_z - resolved_tz) < 0.08;

  if (cache_valid && state->grid_revision != grid_rev) {
    for (int i = 0; i + 1 < state->path_count; ++i) {
      if (!segment_ok_with_escape(
              grid,
              zones,
              room_zone_index,
              state->path[i].x,
              state->path[i].y,
              state->path[i + 1].x,
              state->path[i + 1].y,
              cfg.robot_clearance_m,
              cfg.zone_clearance_m,
              robot_x,
              robot_z,
              i == 0 ? 0.30 : 0.0)) {
        cache_valid = 0;
        break;
      }
    }
    if (cache_valid) state->grid_revision = grid_rev;
  }

  if (!cache_valid) {
    if (goal_is_enclosed(
            grid,
            zones,
            room_zone_index,
            raw_target_x,
            raw_target_z,
            robot_x,
            robot_z,
            cfg.robot_clearance_m,
            cfg.zone_clearance_m)) {
      controller_path_planner_state_reset(state);
      state->target_waypoint_index = waypoint_index;
      state->status = CONTROLLER_PATH_SKIP_WAYPOINT;
      output->status = CONTROLLER_PATH_SKIP_WAYPOINT;
      output->subgoal_x = resolved_tx;
      output->subgoal_z = resolved_tz;
      return CONTROLLER_PATH_SKIP_WAYPOINT;
    }

    SurveyPoint planned[CONTROLLER_PATH_MAX_WAYPOINTS];
    int planned_count = 0;
    const double nominal_clearance = fmax(cfg.robot_clearance_m, 0.28);
    int start_connected = 0;
    int hit_limit = 0;

    int ok = run_theta_star_roi(
        grid,
        zones,
        room_zone_index,
        robot_x,
        robot_z,
        resolved_tx,
        resolved_tz,
        nominal_clearance,
        cfg.zone_clearance_m,
        7.5,
        cfg.max_search_expansions,
        planned,
        &planned_count,
        &start_connected,
        &hit_limit);
    int pass1_disconnected = (!ok && start_connected && !hit_limit);
    if (!ok && !pass1_disconnected) {
      ok = run_theta_star_roi(
          grid,
          zones,
          room_zone_index,
          robot_x,
          robot_z,
          resolved_tx,
          resolved_tz,
          nominal_clearance,
          cfg.zone_clearance_m,
          24.0,
          cfg.max_search_expansions * 2,
          planned,
          &planned_count,
          &start_connected,
          &hit_limit);
    }
    if (!ok && cfg.robot_clearance_m < nominal_clearance - 1e-4) {
      ok = run_theta_star_roi(
          grid,
          zones,
          room_zone_index,
          robot_x,
          robot_z,
          resolved_tx,
          resolved_tz,
          cfg.robot_clearance_m,
          cfg.zone_clearance_m,
          24.0,
          cfg.max_search_expansions * 2,
          planned,
          &planned_count,
          &start_connected,
          &hit_limit);
    }

    if (!ok) {
      // Skip a waypoint when full C-Space search from valid free space proved disconnection
      // (whether target interior stayed UNKNOWN or was marked FREE inside a hollow cabinet contour).
      if (pass1_disconnected || (start_connected && !hit_limit)) {
        controller_path_planner_state_reset(state);
        state->target_waypoint_index = waypoint_index;
        state->status = CONTROLLER_PATH_SKIP_WAYPOINT;
        output->status = CONTROLLER_PATH_SKIP_WAYPOINT;
        output->subgoal_x = resolved_tx;
        output->subgoal_z = resolved_tz;
        return CONTROLLER_PATH_SKIP_WAYPOINT;
      }

      // Otherwise the robot is tightly pinched near a wall at start or the search hit expansion budget:
      // never cascade-skip valid waypoints 1..N; guide DWA out into free space toward the waypoint.
      double esc_x = resolved_tx;
      double esc_z = resolved_tz;
      find_local_escape_subgoal(
          grid, zones, room_zone_index, robot_x, robot_z, resolved_tx, resolved_tz, &esc_x, &esc_z);
      controller_path_planner_state_reset(state);
      state->target_waypoint_index = waypoint_index;
      state->resolved_target_x = resolved_tx;
      state->resolved_target_z = resolved_tz;
      state->status = CONTROLLER_PATH_DIRECT;
      output->status = CONTROLLER_PATH_DIRECT;
      output->subgoal_x = esc_x;
      output->subgoal_z = esc_z;
      output->detour_active = 0;
      return CONTROLLER_PATH_DIRECT;
    }

    state->active = 1;
    state->target_waypoint_index = waypoint_index;
    state->path_count = planned_count;
    for (int i = 0; i < planned_count; ++i) state->path[i] = planned[i];
    state->resolved_target_x = resolved_tx;
    state->resolved_target_z = resolved_tz;
    state->target_snapped = 0;
    state->last_plan_x = robot_x;
    state->last_plan_z = robot_z;
    state->grid_revision = grid_rev;
    state->status = CONTROLLER_PATH_DETOUR;
  }

  // Advance past intermediate vertices already reached or passed, then pick furthest visible ahead
  int min_forward_idx = 1;
  while (min_forward_idx + 1 < state->path_count) {
    const double d_cur = hypot(
        state->path[min_forward_idx].x - robot_x,
        state->path[min_forward_idx].y - robot_z);
    if (d_cur <= 0.26) {
      ++min_forward_idx;
      continue;
    }
    const double seg_dx = state->path[min_forward_idx + 1].x - state->path[min_forward_idx].x;
    const double seg_dy = state->path[min_forward_idx + 1].y - state->path[min_forward_idx].y;
    const double seg_len = hypot(seg_dx, seg_dy);
    if (seg_len > 1e-4 && d_cur <= 0.55) {
      const double proj =
          ((robot_x - state->path[min_forward_idx].x) * seg_dx +
           (robot_z - state->path[min_forward_idx].y) * seg_dy) /
          seg_len;
      if (proj > 0.05) {
        ++min_forward_idx;
        continue;
      }
    }
    break;
  }

  int chosen_idx = min_forward_idx;
  for (int i = state->path_count - 1; i >= min_forward_idx; --i) {
    if (segment_ok_with_escape(
            grid,
            zones,
            room_zone_index,
            robot_x,
            robot_z,
            state->path[i].x,
            state->path[i].y,
            cfg.robot_clearance_m,
            cfg.zone_clearance_m,
            robot_x,
            robot_z,
            start_passable ? 0.0 : 0.30)) {
      chosen_idx = i;
      break;
    }
  }

  output->status = CONTROLLER_PATH_DETOUR;
  output->subgoal_x = state->path[chosen_idx].x;
  output->subgoal_z = state->path[chosen_idx].y;
  output->detour_active = (chosen_idx < state->path_count - 1) ? 1 : 0;
  return output->status;
}
