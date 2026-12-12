#include "controller_path_planner.h"

#include "controller_app_config.h"

#include <assert.h>
#include <cmath>
#include <cstring>

static void init_empty_grid(ControllerOccupancyGrid *grid) {
  ControllerOccupancyGridConfig cfg = controller_occupancy_grid_default_config();
  assert(controller_occupancy_grid_init(grid, &cfg));
}

static void stamp_box_obstacle(
    ControllerOccupancyGrid *grid,
    double min_x,
    double max_x,
    double min_y,
    double max_y) {
  for (double y = min_y; y <= max_y + 1e-6; y += 0.04) {
    for (double x = min_x; x <= max_x + 1e-6; x += 0.04) {
      controller_occupancy_grid_observe_lidar_ray(grid, x, y, x, y, 1, 1.0);
      controller_occupancy_grid_observe_lidar_ray(grid, x, y, x, y, 1, 1.0);
    }
  }
  controller_occupancy_grid_update_edt(grid);
}

static void check_goal_before_wall_stays_direct(void) {
  ControllerOccupancyGrid grid{};
  init_empty_grid(&grid);
  // Wall/cabinet occupies x >= 2.00; goal is 0.25 m in front of it at (1.75, 0.0).
  stamp_box_obstacle(&grid, 2.00, 2.40, -1.20, 1.20);

  ControllerPathPlannerState state{};
  controller_path_planner_state_reset(&state);
  ControllerPathPlannerConfig cfg = controller_path_planner_default_config();
  ControllerPathPlannerOutput out{};

  const ControllerPathStatus st = controller_path_planner_evaluate(
      &state, &grid, nullptr, -1, 0, 0.50, 0.0, 1.75, 0.0, 0, &cfg, &out);
  assert(st == CONTROLLER_PATH_DIRECT);
  assert(!out.detour_active);
  assert(fabs(out.subgoal_x - 1.75) < 1e-6);
  assert(fabs(out.subgoal_z - 0.0) < 1e-6);

  controller_occupancy_grid_free(&grid);
}

static void check_theta_star_routes_around_wide_cabinet(void) {
  ControllerOccupancyGrid grid{};
  init_empty_grid(&grid);
  // Wide asymmetric cabinet blocking direct M-line (0,0) -> (4,0):
  // x in [1.40, 2.10], y in [-0.70, +1.10]. Shorter bypass is around y < -0.70.
  stamp_box_obstacle(&grid, 1.40, 2.10, -0.70, 1.10);

  ControllerPathPlannerState state{};
  controller_path_planner_state_reset(&state);
  ControllerPathPlannerConfig cfg = controller_path_planner_default_config();
  ControllerPathPlannerOutput out{};

  const ControllerPathStatus st = controller_path_planner_evaluate(
      &state, &grid, nullptr, -1, 0, 0.0, 0.0, 4.0, 0.0, 0, &cfg, &out);
  assert(st == CONTROLLER_PATH_DETOUR);
  assert(out.detour_active);
  assert(out.subgoal_z < -0.80);
  // Every segment of planned polyline must respect C-Space clearance.
  assert(state.path_count >= 3);
  for (int i = 0; i + 1 < state.path_count; ++i) {
    assert(controller_path_planner_segment_passable(
        &grid,
        nullptr,
        -1,
        state.path[i].x,
        state.path[i].y,
        state.path[i + 1].x,
        state.path[i + 1].y,
        cfg.robot_clearance_m,
        cfg.zone_clearance_m));
  }

  controller_occupancy_grid_free(&grid);
}

static void check_unreachable_waypoints_always_skip_no_snap(void) {
  ControllerOccupancyGrid grid{};
  init_empty_grid(&grid);
  // Cabinet occupies [2.00, 2.80] x [-0.50, 0.50]; waypoint (2.40, 0.0) is inside it.
  stamp_box_obstacle(&grid, 2.00, 2.80, -0.50, 0.50);

  ControllerPathPlannerState state{};
  controller_path_planner_state_reset(&state);
  ControllerPathPlannerConfig cfg = controller_path_planner_default_config();
  ControllerPathPlannerOutput out{};

  // Both intermediate and terminal targets inside an obstacle must skip without parking at wall edge.
  const ControllerPathStatus skip_mid = controller_path_planner_evaluate(
      &state, &grid, nullptr, -1, 0, 0.0, 0.0, 2.40, 0.0, 0, &cfg, &out);
  assert(skip_mid == CONTROLLER_PATH_SKIP_WAYPOINT);

  const ControllerPathStatus skip_final = controller_path_planner_evaluate(
      &state, &grid, nullptr, -1, 3, 0.0, 0.0, 2.40, 0.0, 1, &cfg, &out);
  assert(skip_final == CONTROLLER_PATH_SKIP_WAYPOINT);

  // LimitZone enclosing waypoint -> also immediately skip (no snap).
  ZoneData zones{};
  zones.count = 1;
  zones.zones[0].point_count = 4;
  zones.zones[0].points[0] = {-1.0, 2.0};
  zones.zones[0].points[1] = {1.0, 2.0};
  zones.zones[0].points[2] = {1.0, 4.0};
  zones.zones[0].points[3] = {-1.0, 4.0};

  const ControllerPathStatus zone_skip = controller_path_planner_evaluate(
      &state, &grid, &zones, -1, 1, 0.0, 0.0, 0.0, 3.0, 0, &cfg, &out);
  assert(zone_skip == CONTROLLER_PATH_SKIP_WAYPOINT);

  controller_occupancy_grid_free(&grid);
}

static void check_start_near_cabinet_preserves_order_1_to_4(void) {
  ControllerOccupancyGrid grid{};
  init_empty_grid(&grid);
  // Cabinet stands tightly beside robot's start at (0.0, 0.0): obstacle x in [-0.40, 0.90], z in [-0.70, -0.14].
  // Robot center is 0.14 m from cabinet wall (inside C-Space inflation < 0.225 m and < 0.28 m).
  stamp_box_obstacle(&grid, -0.40, 0.90, -0.70, -0.14);

  const SurveyPoint route[4] = {
      {1.50, -0.40},  // Waypoint 1 (behind the cabinet's corner so detour/escape is needed!)
      {2.20, 0.50},   // Waypoint 2
      {2.80, -0.20},  // Waypoint 3
      {3.50, 0.00},   // Waypoint 4
  };

  ControllerPathPlannerState state{};
  controller_path_planner_state_reset(&state);
  ControllerPathPlannerConfig cfg = controller_path_planner_default_config();
  ControllerPathPlannerOutput out{};

  // Evaluating Waypoint 1, 2, 3 from tightly pinched start MUST NEVER skip any of them.
  for (int wp = 0; wp < 4; ++wp) {
    const ControllerPathStatus st = controller_path_planner_evaluate(
        &state, &grid, nullptr, -1, wp, 0.0, 0.0, route[wp].x, route[wp].y, 0, &cfg, &out);
    assert(st != CONTROLLER_PATH_SKIP_WAYPOINT);
    assert(st != CONTROLLER_PATH_BLOCKED);
    assert(st != CONTROLLER_PATH_SNAPPED_TARGET);
  }

  // Verify waypoint 1 specifically routes cleanly out away from z = -0.14 toward +z before turning to (1.50, -0.40)
  const ControllerPathStatus st1 = controller_path_planner_evaluate(
      &state, &grid, nullptr, -1, 0, 0.0, 0.0, route[0].x, route[0].y, 0, &cfg, &out);
  assert(st1 == CONTROLLER_PATH_DETOUR || st1 == CONTROLLER_PATH_DIRECT);
  assert(out.subgoal_z >= 0.0);

  controller_occupancy_grid_free(&grid);
}

static void check_dynamic_unknown_shell_skipped_once_scanned(void) {
  ControllerOccupancyGrid grid{};
  init_empty_grid(&grid);
  ControllerPathPlannerState state{};
  controller_path_planner_state_reset(&state);
  ControllerPathPlannerConfig cfg = controller_path_planner_default_config();
  ControllerPathPlannerOutput out{};

  // Large closed cabinet shell [2.00..3.00] x [-0.50..0.50]; interior at (2.50, 0.0) stays UNKNOWN.
  // Before scanning: target is unscanned (unknown) -> robot drives directly toward it.
  const ControllerPathStatus pre_scan = controller_path_planner_evaluate(
      &state, &grid, nullptr, -1, 0, 0.0, 0.0, 2.50, 0.0, 0, &cfg, &out);
  assert(pre_scan == CONTROLLER_PATH_DIRECT);

  // Upon approach, robot scans outer shell perimeter of cabinet while interior (2.50, 0.0) remains UNKNOWN.
  stamp_box_obstacle(&grid, 1.98, 2.08, -0.52, 0.52);
  stamp_box_obstacle(&grid, 2.92, 3.02, -0.52, 0.52);
  stamp_box_obstacle(&grid, 1.98, 3.02, -0.52, -0.42);
  stamp_box_obstacle(&grid, 1.98, 3.02, 0.42, 0.52);

  // Robot in free space outside shell at (1.20, 0.0): enclosed unknown interior must skip cleanly!
  const ControllerPathStatus post_scan = controller_path_planner_evaluate(
      &state, &grid, nullptr, -1, 0, 1.20, 0.0, 2.50, 0.0, 0, &cfg, &out);
  assert(post_scan == CONTROLLER_PATH_SKIP_WAYPOINT);

  controller_occupancy_grid_free(&grid);
}

int main(void) {
  check_goal_before_wall_stays_direct();
  check_theta_star_routes_around_wide_cabinet();
  check_unreachable_waypoints_always_skip_no_snap();
  check_start_near_cabinet_preserves_order_1_to_4();
  check_dynamic_unknown_shell_skipped_once_scanned();
  return 0;
}
