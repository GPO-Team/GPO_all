#include "controller_navigation_runtime.h"

#include "controller_app_config.h"
#include "controller_app_internal.h"
#include "controller_application_state.h"
#include "controller_dwa_planner.h"
#include "controller_input_runtime.h"
#include "controller_lidar_runtime.h"
#include "controller_math.h"
#include "controller_navigation_adapter.h"
#include "controller_navigation_context.h"
#include "controller_navigation_metrics.h"
#include "controller_navigation_service.h"
#include "controller_navigation_state.h"
#include "controller_path_planner.h"
#include "controller_survey_runtime.h"
#include "controller_survey_state.h"
#include "controller_webots_adapter.h"
#include "controller_webots_devices.h"
#include "controller_webots_sensors.h"

#include <cmath>
#include <string.h>
#include <webots/robot.h>

double scaled_linear_floor(double factor) {
  return clamp_value(
      active_linear_speed_limit * factor,
      fmin(TRACK_MIN_LINEAR_SPEED, active_linear_speed_limit),
      active_linear_speed_limit);
}

double scaled_linear_cap(double factor) {
  const double floor = scaled_linear_floor(0.28);
  return clamp_value(active_linear_speed_limit * factor, floor, active_linear_speed_limit);
}

void drive_webots_base(
    void *context,
    const ControllerDriveConfig *config,
    double vx,
    double vy,
    double omega) {
  controller_webots_devices_drive((ControllerWebotsDevices *)context, config, vx, vy, omega);
}

void set_base_velocity(double vx, double vy, double omega) {
  controller_webots_adapter_apply_velocity(&webots_adapter, vx, vy, omega);
}

void stop_robot(void) {
  controller_runtime.dwa.last_linear_speed = 0.0;
  controller_runtime.dwa.last_angular_speed = 0.0;
  controller_webots_adapter_stop(&webots_adapter);
}

void init_pose_tracking(void) {
  controller_webots_adapter_init_pose(&webots_pose);
}

void reset_robot_pose(void) {
  if (!controller_webots_adapter_reset_pose(
          &webots_pose, START_X, START_Z, START_HEIGHT, 0.0)) {
    return;
  }
  controller_webots_devices_reset_wheels(&webots_devices);
  controller_runtime.navigation_pose_history = ControllerNavigationPoseHistory{
      START_X,
      START_Z,
      0.0,
      1,
  };
  reset_navigation_mode();
  stop_robot();
}

void read_pose(double *x, double *z, double *heading) {
  controller_webots_adapter_read_pose(&webots_pose, x, z, heading);
}

double sign_or_one(double value) {
  return value < 0.0 ? -1.0 : 1.0;
}

void reset_navigation_mode(void) {
  controller_navigation_state_reset(&controller_runtime, START_X, START_Z);
}

void begin_navigation_for_waypoint(int waypoint_index, double current_x, double current_z) {
  controller_runtime.avoidance.active = 0;
  controller_navigation_state_begin(&controller_runtime, waypoint_index, current_x, current_z);
}

void ensure_navigation_waypoint_initialized(double current_x, double current_z) {
  controller_navigation_state_ensure(&controller_runtime, current_x, current_z);
}

void clear_local_navigation_state(void) {
  controller_navigation_state_clear_local(&controller_runtime, START_X, START_Z);
}

void reset_route_avoidance_metrics(void) {
  controller_application_state_reset_route_avoidance(&application_state);
}

int route_off_route_active_now(void) {
  return controller_navigation_metrics_off_route(
      controller_runtime.route_finished,
      controller_runtime.route.count,
      controller_runtime.avoidance.active,
      navigation_status);
}

void update_route_avoidance_metrics(void) {
  if (route_off_route_active_now()) {
    controller_application_state_tick_route_avoidance(
        &application_state, 1, (double)TIME_STEP / 1000.0);
  }
}

void run_navigation_step(void) {
  if (controller_runtime.cancelled_mission_id[0] &&
      strcmp(controller_runtime.cancelled_mission_id, controller_runtime.route.command_id) == 0) {
    controller_runtime.route_finished = 1;
    controller_runtime.mapping_survey.route_active = 0;
    controller_runtime.avoidance.active = 0;
    stop_robot();
    set_status("mission_cancelled");
    return;
  }
  if (controller_runtime.failed_mission_id[0] &&
      strcmp(controller_runtime.failed_mission_id, controller_runtime.route.command_id) == 0) {
    controller_runtime.route_finished = 1;
    controller_runtime.mapping_survey.route_active = 0;
    controller_runtime.avoidance.active = 0;
    stop_robot();
    set_status("route_failed");
    return;
  }

  double x = 0.0;
  double z = 0.0;
  double heading = 0.0;
  read_pose(&x, &z, &heading);

  const ControllerRuntimeSensorFrame sensor_frame = {x, z, heading, 0};
  const ControllerRuntimeNavigationResult navigation_result =
      controller_runtime_process_navigation_frame(
          &controller_runtime, &sensor_frame, &control_config.navigation.runtime);

  ControllerNavigationAdapterEffect terminal_effect;
  if (controller_navigation_adapter_terminal_effect(&navigation_result, &terminal_effect) &&
      !terminal_effect.relocalize &&
      navigation_result.action != CONTROLLER_RUNTIME_ACTION_ROUTE_COMPLETED) {
    if (terminal_effect.clear_route_finished) controller_runtime.route_finished = 0;
    if (terminal_effect.reset_navigation) reset_navigation_mode();
    controller_runtime.distance_to_target = terminal_effect.distance_to_target;
    set_status(terminal_effect.status);
    stop_robot();
    return;
  }

  controller_mapping_survey_state_tick(&controller_runtime.mapping_survey);

  if (terminal_effect.relocalize) {
    clear_local_navigation_state();
    controller_runtime.navigation_waypoint_index = controller_runtime.current_waypoint_index;
    controller_runtime.navigation_segment_start_x = terminal_effect.segment_start_x;
    controller_runtime.navigation_segment_start_z = terminal_effect.segment_start_z;
    controller_runtime.navigation_mode = NAV_MODE_TRACK;
    controller_runtime.distance_to_target = terminal_effect.distance_to_target;
    clear_error();
    set_status(terminal_effect.status);
    stop_robot();
    return;
  }

  ensure_navigation_waypoint_initialized(x, z);

  if (navigation_result.action == CONTROLLER_RUNTIME_ACTION_ROUTE_COMPLETED) {
    reset_navigation_mode();
    controller_runtime.distance_to_target = terminal_effect.distance_to_target;
    set_status(terminal_effect.status);
    stop_robot();
    return;
  }
  if (navigation_result.navigation.route_decision == CONTROLLER_NAVIGATION_ROUTE_ADVANCED) {
    begin_navigation_for_waypoint(controller_runtime.current_waypoint_index, x, z);
  }

  const float *lidar_ranges =
      (perception_runtime.lidar.available && controller_webots_sensors_has_lidar(&webots_sensors))
          ? controller_webots_sensors_lidar_ranges(&webots_sensors)
          : nullptr;

  auto lidar_hits_target_zone = [&](double tx, double tz) -> int {
    if (!lidar_ranges || perception_runtime.lidar.resolution <= 1 ||
        perception_runtime.lidar.fov <= 1e-6) {
      return 0;
    }
    if (hypot2(tx - x, tz - z) <= control_config.navigation.runtime.position_tolerance) {
      return 0;
    }
    const double ox = x + cos(heading) * control_config.geometry.lidar_local_x_m -
                      sin(heading) * control_config.geometry.lidar_local_y_m;
    const double oz = z + sin(heading) * control_config.geometry.lidar_local_x_m +
                      cos(heading) * control_config.geometry.lidar_local_y_m;
    const double max_r = fmin(
        LIDAR_MAX_TRACE_RANGE,
        perception_runtime.lidar.max_range > 0.1 ? perception_runtime.lidar.max_range : LIDAR_MAX_TRACE_RANGE);
    const double target_radius = ROBOT_HALF_WIDTH_M - 0.02;
    int hits = 0;
    for (int i = 0; i < perception_runtime.lidar.resolution; ++i) {
      const double r = (double)lidar_ranges[i];
      if (!controller_math_is_finite(r) || r < 0.05 || r >= max_r - 0.03) continue;
      const double alpha = (double)i / (double)(perception_runtime.lidar.resolution - 1);
      const double beam = -0.5 * perception_runtime.lidar.fov + alpha * perception_runtime.lidar.fov;
      const double w_ang = heading - beam;
      const double hx = ox + cos(w_ang) * r;
      const double hz = oz + sin(w_ang) * r;
      if (hypot2(hx - tx, hz - tz) <= target_radius) {
        if (++hits >= 2) return 1;
      }
    }
    return 0;
  };

  auto skip_current_waypoint = [&](const char *intermediate_status) -> int {
    ++controller_runtime.current_waypoint_index;
    if (controller_runtime.current_waypoint_index >= controller_runtime.route.count) {
      controller_runtime.route_finished = 1;
      reset_navigation_mode();
      controller_runtime.distance_to_target = 0.0;
      clear_error();
      set_status("route_completed_with_skipped_terminal");
      stop_robot();
      return 1;
    }
    begin_navigation_for_waypoint(controller_runtime.current_waypoint_index, x, z);
    clear_error();
    set_status(intermediate_status);
    return 0;
  };

  Waypoint target = navigation_result.target;
  int is_final_waypoint = navigation_result.navigation.route.route.is_final_waypoint;
  const int room_zone_index =
      controller_runtime.mapping_survey.route_active
          ? controller_runtime.mapping_survey.room_zone_index
          : -1;

  if (navigation_result.action == CONTROLLER_RUNTIME_ACTION_SKIP_BLOCKED_TARGET ||
      navigation_result.action == CONTROLLER_RUNTIME_ACTION_SKIP_BLOCKED_SEGMENT ||
      navigation_result.action == CONTROLLER_RUNTIME_ACTION_BLOCKED_TARGET) {
    const char *skip_msg =
        navigation_result.action == CONTROLLER_RUNTIME_ACTION_SKIP_BLOCKED_TARGET
            ? "mapping_survey_skipped_blocked_waypoint"
            : navigation_result.action == CONTROLLER_RUNTIME_ACTION_SKIP_BLOCKED_SEGMENT
                ? "mapping_survey_skipped_blocked_segment"
                : "skipped_obstructed_waypoint";
    if (skip_current_waypoint(skip_msg)) return;
  }

  ControllerPathPlannerOutput path_out{};
  for (int skip_pass = 0; skip_pass < controller_runtime.route.count; ++skip_pass) {
    ControllerNavigationRouteOutput step_route_out{};
    const ControllerNavigationRouteDecision step_route_dec =
        controller_navigation_route_evaluate(
            &controller_runtime.route,
            &controller_runtime.current_waypoint_index,
            &controller_runtime.route_finished,
            x,
            z,
            heading,
            control_config.navigation.runtime.position_tolerance,
            control_config.navigation.runtime.heading_tolerance_rad,
            &step_route_out);
    if (step_route_dec == CONTROLLER_NAVIGATION_ROUTE_COMPLETED ||
        step_route_dec == CONTROLLER_NAVIGATION_ROUTE_FINISHED) {
      controller_runtime.route_finished = 1;
      reset_navigation_mode();
      controller_runtime.distance_to_target = 0.0;
      clear_error();
      set_status("finished");
      stop_robot();
      return;
    }
    if (step_route_dec == CONTROLLER_NAVIGATION_ROUTE_ADVANCED) {
      begin_navigation_for_waypoint(controller_runtime.current_waypoint_index, x, z);
    }

    target = controller_runtime.route.waypoints[controller_runtime.current_waypoint_index];
    is_final_waypoint =
        controller_runtime.current_waypoint_index + 1 >= controller_runtime.route.count;

    const ControllerNavigationZoneDecision zone_dec =
        controller_navigation_zone_guard_evaluate(
            &controller_runtime.limit_zones,
            x,
            z,
            &target,
            control_config.navigation.runtime.zone_clearance,
            controller_runtime.mapping_survey.route_active,
            room_zone_index,
            !is_final_waypoint);
    if (zone_dec == CONTROLLER_NAVIGATION_ZONE_SKIP_BLOCKED_TARGET ||
        zone_dec == CONTROLLER_NAVIGATION_ZONE_SKIP_BLOCKED_SEGMENT ||
        zone_dec == CONTROLLER_NAVIGATION_ZONE_BLOCKED_TARGET) {
      if (skip_current_waypoint("skipped_obstructed_waypoint")) return;
      continue;
    }

    if (lidar_hits_target_zone(target.x, target.z)) {
      if (skip_current_waypoint("skipped_obstructed_waypoint")) return;
      continue;
    }

    // Final heading alignment when already within arrival position tolerance
    const double raw_dist_to_target = hypot2(target.x - x, target.z - z);
    if (is_final_waypoint && target.has_heading &&
        raw_dist_to_target <= control_config.navigation.runtime.position_tolerance * 1.4) {
      const double align_err = wrap_angle(target.heading_rad - heading);
      double align_w = clamp_value(
          align_err * control_config.navigation.final_align_gain,
          -active_angular_speed_limit,
          active_angular_speed_limit);
      if (fabs(align_err) > control_config.navigation.runtime.heading_tolerance_rad &&
          fabs(align_w) < control_config.navigation.min_angular_command) {
        align_w = sign_or_one(align_err) * control_config.navigation.min_angular_command;
      }
      controller_runtime.navigation_mode = NAV_MODE_FINAL_ALIGN;
      controller_runtime.distance_to_target = raw_dist_to_target;
      controller_runtime.avoidance.active = 0;
      clear_error();
      set_status("aligning_final_heading");
      set_base_velocity(0.0, 0.0, align_w);
      return;
    }

    // Level 1: Global/Local Any-Angle Theta* Path Planner over OccupancyGrid C-Space + LimitZones
    ControllerPathPlannerConfig path_config = controller_path_planner_default_config();
    path_config.zone_clearance_m = control_config.navigation.runtime.zone_clearance;
    memset(&path_out, 0, sizeof(path_out));

    const ControllerPathStatus path_status = controller_path_planner_evaluate(
        &controller_runtime.path_planner,
        &mapping_runtime.occupancy_grid,
        &controller_runtime.limit_zones,
        room_zone_index,
        controller_runtime.current_waypoint_index,
        x,
        z,
        target.x,
        target.z,
        0,
        &path_config,
        &path_out);

    if (path_status == CONTROLLER_PATH_SKIP_WAYPOINT) {
      if (skip_current_waypoint("skipped_obstructed_waypoint")) return;
      continue;
    }

    if (path_status == CONTROLLER_PATH_BLOCKED) {
      controller_runtime.distance_to_target = raw_dist_to_target;
      controller_runtime.avoidance.active = 0;
      set_status("blocked_by_obstacle");
      set_error("Current target is unreachable in C-Space");
      stop_robot();
      return;
    }
    break;
  }

  // Level 2: Unified DWA Local Planner (0.60x0.40m EDT + instantaneous LiDAR + M-line + hysteresis)

  const ControllerDwaInput dwa_input = {
      .x = x,
      .z = z,
      .heading = heading,
      .subgoal_x = path_out.subgoal_x,
      .subgoal_z = path_out.subgoal_z,
      .target_x = path_out.resolved_target_x,
      .target_z = path_out.resolved_target_z,
      .segment_start_x = controller_runtime.navigation_segment_start_x,
      .segment_start_z = controller_runtime.navigation_segment_start_z,
      .is_final_waypoint = is_final_waypoint,
      .detour_active = path_out.detour_active,
      .max_linear_speed = active_linear_speed_limit,
      .max_angular_speed = active_angular_speed_limit,
      .grid = &mapping_runtime.occupancy_grid,
      .zones = &controller_runtime.limit_zones,
      .room_zone_index = room_zone_index,
      .lidar_ranges = lidar_ranges,
      .lidar_resolution = perception_runtime.lidar.resolution,
      .lidar_fov = perception_runtime.lidar.fov,
      .lidar_local_x = control_config.geometry.lidar_local_x_m,
      .lidar_local_y = control_config.geometry.lidar_local_y_m,
  };
  ControllerDwaConfig dwa_config = controller_dwa_default_config();
  dwa_config.wheel_radius = control_config.drive.wheel_radius;
  dwa_config.wheel_coupling =
      control_config.drive.wheel_base_longitudinal + control_config.drive.wheel_base_lateral;
  dwa_config.max_wheel_speed_rad_s = control_config.drive.max_wheel_speed_rad_s;
  ControllerDwaOutput dwa_output{};
  controller_dwa_planner_step(&controller_runtime.dwa, &dwa_input, &dwa_config, &dwa_output);

  const double raw_dist_to_target = hypot2(target.x - x, target.z - z);
  const double body_clearance_now = controller_occupancy_grid_pose_clearance(
      &mapping_runtime.occupancy_grid, x, z, heading, 0.0);
  const int near_obstacle_before_goal =
      dwa_output.dead_end_blocked || dwa_output.using_reverse ||
      lidar_hits_target_zone(target.x, target.z) ||
      (raw_dist_to_target < 1.80 &&
       ((perception_runtime.lidar.available &&
         perception_runtime.lidar.stats.front_min_range < 0.70) ||
        body_clearance_now < 0.06 ||
        controller_runtime.dwa.no_progress_steps >= 15)) ||
      (controller_runtime.dwa.no_progress_steps >= 15 && body_clearance_now < 0.08);
  if (controller_navigation_state_update_obstacle_stall(
          &controller_runtime,
          raw_dist_to_target,
          !is_final_waypoint,
          near_obstacle_before_goal,
          190)) {
    if (skip_current_waypoint("skipped_obstructed_waypoint")) return;
    stop_robot();
    return;
  }

  controller_runtime.distance_to_target =
      hypot2(path_out.resolved_target_x - x, path_out.resolved_target_z - z);
  controller_runtime.avoidance.active =
      (path_out.detour_active || controller_runtime.dwa.avoidance_active) ? 1 : 0;
  controller_runtime.navigation_mode =
      dwa_output.using_pure_rotation ? NAV_MODE_TURN : NAV_MODE_TRACK;

  if (dwa_output.dead_end_blocked) {
    set_status("blocked_in_dead_end");
    set_error("No collision-free velocity in DWA");
    stop_robot();
    return;
  }

  clear_error();
  if (dwa_output.using_reverse) {
    set_status("dwa_reversing_dead_end");
  } else if (controller_runtime.avoidance.active) {
    set_status("dwa_avoiding_obstacle");
  } else if (dwa_output.using_pure_rotation) {
    set_status("turning_to_target");
  } else {
    set_status("following_route");
  }

  const double limited_linear = clamp_value(
      dwa_output.linear_speed,
      -active_linear_speed_limit,
      active_linear_speed_limit);
  const double limited_angular = clamp_value(
      dwa_output.angular_speed,
      -active_angular_speed_limit,
      active_angular_speed_limit);
  set_base_velocity(limited_linear, 0.0, limited_angular);
}
