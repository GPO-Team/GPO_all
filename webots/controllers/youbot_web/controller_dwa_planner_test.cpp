#include "controller_dwa_planner.h"
#include "controller_path_planner.h"

#include "controller_app_config.h"

#include <assert.h>
#include <cmath>
#include <stdio.h>
#include <vector>

static void init_grid(ControllerOccupancyGrid *grid) {
  ControllerOccupancyGridConfig cfg = controller_occupancy_grid_default_config();
  assert(controller_occupancy_grid_init(grid, &cfg));
}

static void stamp_rect(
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

static void check_goal_before_wall_no_detour(void) {
  ControllerOccupancyGrid grid{};
  init_grid(&grid);
  // Wall at x >= 2.00; goal is 0.25 m before wall at (1.75, 0.0).
  stamp_rect(&grid, 2.00, 2.40, -1.50, 1.50);

  ControllerDwaState state{};
  controller_dwa_state_reset(&state);
  const ControllerDwaConfig cfg = controller_dwa_default_config();

  // Also present instantaneous LiDAR beams hitting wall at x = 2.00
  float lidar[101];
  const double rx = 1.25;
  for (int i = 0; i < 101; ++i) {
    const double alpha = (double)i / 100.0;
    const double beam = -0.6 + alpha * 1.2;
    const double dx = 2.00 - (rx + LIDAR_LOCAL_X);
    lidar[i] = (float)(dx / cos(beam));
  }

  ControllerDwaInput in{};
  in.x = rx;
  in.z = 0.0;
  in.heading = 0.0;
  in.subgoal_x = 1.75;
  in.subgoal_z = 0.0;
  in.target_x = 1.75;
  in.target_z = 0.0;
  in.segment_start_x = 0.0;
  in.segment_start_z = 0.0;
  in.is_final_waypoint = 1;
  in.detour_active = 0;
  in.max_linear_speed = 0.36;
  in.max_angular_speed = 1.2;
  in.grid = &grid;
  in.room_zone_index = -1;
  in.lidar_ranges = lidar;
  in.lidar_resolution = 101;
  in.lidar_fov = 1.2;
  in.lidar_local_x = LIDAR_LOCAL_X;
  in.lidar_local_y = LIDAR_LOCAL_Y;

  ControllerDwaOutput out{};
  controller_dwa_planner_step(&state, &in, &cfg, &out);
  assert(out.target_corridor_clear_ahead);
  assert(out.linear_speed > 0.10);
  assert(fabs(out.angular_speed) < 0.05);
  assert(!state.avoidance_active);

  controller_occupancy_grid_free(&grid);
}

static void check_wide_cabinet_hysteresis_and_mline_return(void) {
  ControllerOccupancyGrid grid{};
  init_grid(&grid);
  // Wide cabinet blocking (0,0) -> (4,0): x in [1.40, 2.05], y in [-0.70, +1.05]
  stamp_rect(&grid, 1.40, 2.05, -0.70, 1.05);

  ControllerPathPlannerState path_state{};
  controller_path_planner_state_reset(&path_state);
  const ControllerPathPlannerConfig path_cfg = controller_path_planner_default_config();

  ControllerDwaState dwa_state{};
  controller_dwa_state_reset(&dwa_state);
  const ControllerDwaConfig dwa_cfg = controller_dwa_default_config();

  double rx = 0.20;
  double rz = 0.0;
  double heading = 0.0;
  double first_turn_sign = 0.0;
  int sign_flips = 0;
  double prev_commit_sign = 0.0;
  int reached_past_cabinet = 0;

  for (int step = 0; step < 650; ++step) {
    ControllerPathPlannerOutput path_out{};
    const ControllerPathStatus pst = controller_path_planner_evaluate(
        &path_state, &grid, nullptr, -1, 0, rx, rz, 4.0, 0.0, 0, &path_cfg, &path_out);
    assert(pst == CONTROLLER_PATH_DIRECT || pst == CONTROLLER_PATH_DETOUR);

    ControllerDwaInput in{};
    in.x = rx;
    in.z = rz;
    in.heading = heading;
    in.subgoal_x = path_out.subgoal_x;
    in.subgoal_z = path_out.subgoal_z;
    in.target_x = path_out.resolved_target_x;
    in.target_z = path_out.resolved_target_z;
    in.segment_start_x = 0.0;
    in.segment_start_z = 0.0;
    in.is_final_waypoint = 1;
    in.detour_active = path_out.detour_active;
    in.max_linear_speed = 0.36;
    in.max_angular_speed = 1.2;
    in.grid = &grid;
    in.room_zone_index = -1;

    ControllerDwaOutput out{};
    controller_dwa_planner_step(&dwa_state, &in, &dwa_cfg, &out);

    // Must never collide with rectangular body
    assert(!controller_occupancy_grid_pose_collides(&grid, rx, rz, heading, 0.0));

    if (fabs(dwa_state.committed_turn_sign) > 0.5) {
      if (first_turn_sign == 0.0) first_turn_sign = dwa_state.committed_turn_sign;
      if (prev_commit_sign != 0.0 && prev_commit_sign != dwa_state.committed_turn_sign) {
        ++sign_flips;
      }
      prev_commit_sign = dwa_state.committed_turn_sign;
    }

    rx += out.linear_speed * cos(heading) * 0.032;
    rz += out.linear_speed * sin(heading) * 0.032;
    heading = atan2(sin(heading + out.angular_speed * 0.032),
                    cos(heading + out.angular_speed * 0.032));

    if (hypot(4.0 - rx, 0.0 - rz) < 0.15) {
      reached_past_cabinet = 1;
      break;
    }
  }

  if (!reached_past_cabinet) {
    assert(reached_past_cabinet);
  }
  assert(sign_flips == 0);
  // Returned close to original M-line (z = 0.0)
  assert(fabs(rz) < 0.15);

  controller_occupancy_grid_free(&grid);
}

static void check_narrow_corridor_and_dead_end_safety(void) {
  // Part A: Narrow corridor width 0.68 m (walls at y <= -0.34 and y >= +0.34).
  // Robot (0.60 x 0.40 m) must drive straight without executing sideways corner-clipping spins.
  ControllerOccupancyGrid grid{};
  init_grid(&grid);
  stamp_rect(&grid, -0.50, 3.00, 0.36, 0.80);
  stamp_rect(&grid, -0.50, 3.00, -0.80, -0.36);

  ControllerDwaState state{};
  controller_dwa_state_reset(&state);
  const ControllerDwaConfig cfg = controller_dwa_default_config();

  // Sharp turn to target perpendicular to corridor (+pi/2) would clip 0.60m corners -> must stay aligned or zero collision
  ControllerDwaInput corridor_in{};
  corridor_in.x = 0.50;
  corridor_in.z = 0.0;
  corridor_in.heading = 0.0;
  corridor_in.subgoal_x = 2.50;
  corridor_in.subgoal_z = 0.0;
  corridor_in.target_x = 2.50;
  corridor_in.target_z = 0.0;
  corridor_in.segment_start_x = 0.0;
  corridor_in.segment_start_z = 0.0;
  corridor_in.is_final_waypoint = 1;
  corridor_in.max_linear_speed = 0.36;
  corridor_in.max_angular_speed = 1.2;
  corridor_in.grid = &grid;
  corridor_in.room_zone_index = -1;

  ControllerDwaOutput out{};
  controller_dwa_planner_step(&state, &corridor_in, &cfg, &out);
  assert(out.linear_speed > 0.15);
  assert(fabs(out.angular_speed) < 0.15);
  assert(out.min_clearance_m >= cfg.footprint_margin_m);

  // Part B: Dead-end box ahead at x = 0.90 inside narrow corridor -> reverse safely without hitting corners
  stamp_rect(&grid, 0.90, 1.30, -0.36, 0.36);
  controller_dwa_state_reset(&state);
  corridor_in.subgoal_x = 0.0;
  corridor_in.subgoal_z = 0.0;
  corridor_in.target_x = 0.0;
  corridor_in.target_z = 0.0;
  corridor_in.x = 0.52;
  corridor_in.heading = 0.0;  // Facing dead-end wall, needs to turn or back out safely

  controller_dwa_planner_step(&state, &corridor_in, &cfg, &out);
  assert(!out.dead_end_blocked);
  // In a 0.72m narrow dead-end corridor, turning in place rotates corners across +/-0.36m;
  // DWA must safely reverse along free corridor instead of driving forward into the dead-end!
  assert(out.linear_speed <= 0.0);
  if (out.using_reverse) {
    assert(out.min_clearance_m >= cfg.footprint_margin_m);
  }

  controller_occupancy_grid_free(&grid);
}

static void check_instant_lidar_avoidance_before_grid(void) {
  // Empty grid, sudden unmapped obstacle detected ONLY on current LiDAR scan at 0.55 m ahead.
  ControllerOccupancyGrid grid{};
  init_grid(&grid);

  ControllerDwaState state{};
  controller_dwa_state_reset(&state);
  const ControllerDwaConfig cfg = controller_dwa_default_config();

  float lidar[101];
  for (int i = 0; i < 101; ++i) {
    const double beam = -0.6 + ((double)i / 100.0) * 1.2;
    lidar[i] = (beam > -0.25 && beam < 0.45) ? 0.55f : 3.0f;
  }

  ControllerDwaInput in{};
  in.x = 0.0;
  in.z = 0.0;
  in.heading = 0.0;
  in.subgoal_x = 2.0;
  in.subgoal_z = 0.0;
  in.target_x = 2.0;
  in.target_z = 0.0;
  in.segment_start_x = 0.0;
  in.segment_start_z = 0.0;
  in.is_final_waypoint = 1;
  in.max_linear_speed = 0.36;
  in.max_angular_speed = 1.2;
  in.grid = &grid;
  in.room_zone_index = -1;
  in.lidar_ranges = lidar;
  in.lidar_resolution = 101;
  in.lidar_fov = 1.2;
  in.lidar_local_x = LIDAR_LOCAL_X;
  in.lidar_local_y = LIDAR_LOCAL_Y;

  ControllerDwaOutput out{};
  controller_dwa_planner_step(&state, &in, &cfg, &out);
  // Obstacle covers center & right (beam > 0), left (beam < -0.25 -> +omega) is open -> steer left!
  assert(out.angular_speed > 0.15);
  assert(out.min_clearance_m >= cfg.footprint_margin_m);

  controller_occupancy_grid_free(&grid);
}

static void check_cargo_pickup_approach_ignores_target_cargo(void) {
  ControllerOccupancyGrid grid{};
  init_grid(&grid);
  // Cargo itself at x = 1.39, z = 0.0; dock target is 0.39 m in front at x = 1.00.
  stamp_rect(&grid, 1.36, 1.42, -0.03, 0.03);

  ControllerDwaState state{};
  controller_dwa_state_reset(&state);
  const ControllerDwaConfig cfg = controller_dwa_default_config();

  float lidar[101];
  for (int i = 0; i < 101; ++i) {
    const double beam = -0.6 + ((double)i / 100.0) * 1.2;
    lidar[i] = (fabs(beam) < 0.08) ? 0.85f : 3.0f;  // Hit on cargo ~0.85 m from sensor at x=0.535
  }

  ControllerDwaInput in{};
  in.x = 0.25;
  in.z = 0.0;
  in.heading = 0.0;
  in.subgoal_x = 1.00;
  in.subgoal_z = 0.0;
  in.target_x = 1.00;
  in.target_z = 0.0;
  in.segment_start_x = 0.0;
  in.segment_start_z = 0.0;
  in.is_final_waypoint = 1;
  in.max_linear_speed = 0.22;
  in.max_angular_speed = 0.30;
  in.grid = &grid;
  in.room_zone_index = -1;
  in.lidar_ranges = lidar;
  in.lidar_resolution = 101;
  in.lidar_fov = 1.2;
  in.lidar_local_x = LIDAR_LOCAL_X;
  in.lidar_local_y = LIDAR_LOCAL_Y;
  in.ignore_obstacle_x = 1.39;
  in.ignore_obstacle_z = 0.0;
  in.ignore_obstacle_radius = 0.24;

  ControllerDwaOutput out{};
  controller_dwa_planner_step(&state, &in, &cfg, &out);
  assert(!out.dead_end_blocked);
  assert(out.linear_speed > 0.10);
  assert(fabs(out.angular_speed) < 0.05);

  controller_occupancy_grid_free(&grid);
}

static void check_wheel_speed_feasibility(void) {
  ControllerOccupancyGrid grid{};
  init_grid(&grid);

  ControllerDwaState state{};
  controller_dwa_state_reset(&state);
  const ControllerDwaConfig cfg = controller_dwa_default_config();
  const double coupling = WHEEL_BASE_LONGITUDINAL + WHEEL_BASE_LATERAL;

  // High requested limits with off-angle goal: DWA must never select (v, w) exceeding 14.81 rad/s.
  ControllerDwaInput in{};
  in.x = 0.0;
  in.z = 0.0;
  in.heading = 0.0;
  in.subgoal_x = 1.6;
  in.subgoal_z = 1.2;
  in.target_x = 1.6;
  in.target_z = 1.2;
  in.segment_start_x = 0.0;
  in.segment_start_z = 0.0;
  in.is_final_waypoint = 0;
  in.max_linear_speed = 0.90;
  in.max_angular_speed = 1.80;
  in.grid = &grid;
  in.room_zone_index = -1;

  for (int step = 0; step < 30; ++step) {
    ControllerDwaOutput out{};
    controller_dwa_planner_step(&state, &in, &cfg, &out);
    assert(!out.dead_end_blocked);
    const double max_wheel =
        (fabs(out.linear_speed) + coupling * fabs(out.angular_speed)) / WHEEL_RADIUS;
    assert(max_wheel <= MAX_WHEEL_SPEED_RAD_S + 1e-6);
    in.x += out.linear_speed * cos(in.heading) * 0.016;
    in.z += out.linear_speed * sin(in.heading) * 0.016;
    in.heading = atan2(
        sin(in.heading + out.angular_speed * 0.016),
        cos(in.heading + out.angular_speed * 0.016));
  }

  controller_occupancy_grid_free(&grid);
}

static void check_start_pinched_near_cabinet_rescues_toward_waypoint_1(void) {
  ControllerOccupancyGrid grid{};
  init_grid(&grid);
  // Cabinet wall at z <= -0.14 while robot starts at (0.0, 0.0) with half-width 0.20 m.
  stamp_rect(&grid, -0.60, 0.80, -0.60, -0.14);

  ControllerDwaState state{};
  controller_dwa_state_reset(&state);
  const ControllerDwaConfig cfg = controller_dwa_default_config();

  ControllerDwaInput in{};
  in.x = 0.0;
  in.z = 0.0;
  in.heading = 0.0;
  in.subgoal_x = 1.20;
  in.subgoal_z = 0.45;
  in.target_x = 1.20;
  in.target_z = 0.45;
  in.segment_start_x = 0.0;
  in.segment_start_z = 0.0;
  in.is_final_waypoint = 0;
  in.max_linear_speed = 0.36;
  in.max_angular_speed = 1.20;
  in.grid = &grid;
  in.room_zone_index = -1;

  ControllerDwaOutput out{};
  controller_dwa_planner_step(&state, &in, &cfg, &out);
  assert(!out.dead_end_blocked);
  assert(out.linear_speed > 0.0 || out.angular_speed > 0.05);
  assert(out.angular_speed >= 0.0);  // Steers into +z open space toward Waypoint 1

  controller_occupancy_grid_free(&grid);
}

int main(void) {
  check_goal_before_wall_no_detour();
  check_wide_cabinet_hysteresis_and_mline_return();
  check_narrow_corridor_and_dead_end_safety();
  check_instant_lidar_avoidance_before_grid();
  check_cargo_pickup_approach_ignores_target_cargo();
  check_wheel_speed_feasibility();
  check_start_pinched_near_cabinet_rescues_toward_waypoint_1();
  return 0;
}
