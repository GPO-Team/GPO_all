#include "controller_control_config.h"

#include <cmath>

static int near(double actual, double expected) {
  return fabs(actual - expected) < 1e-9;
}

int main(void) {
  const ControllerControlConfig config = controller_control_config_default();

  if (config.time_step_ms != 16) return 1;
  if (!near(config.geometry.robot_length_m, 0.60)) return 2;
  if (!near(config.geometry.robot_width_m, 0.40)) return 3;
  if (!near(config.geometry.robot_half_length_m, 0.30)) return 4;
  if (!near(config.geometry.robot_half_width_m, 0.20)) return 5;
  if (!near(config.geometry.lidar_local_x_m, 0.285)) return 6;
  if (!near(config.geometry.lidar_local_y_m, 0.0)) return 7;
  if (!near(config.geometry.lidar_local_z_m, 0.17)) return 8;
  if (!near(config.geometry.camera_local_x_m, 0.285)) return 9;
  if (!near(config.geometry.camera_height_above_floor_m, 0.327)) return 10;
  if (config.geometry.camera_default_width != 320) return 11;
  if (config.geometry.camera_default_height != 180) return 12;
  if (!near(config.geometry.camera_default_fov_rad, 1.05)) return 13;

  if (!near(config.drive.wheel_radius, 0.05)) return 14;
  if (!near(config.drive.wheel_base_longitudinal, 0.228)) return 15;
  if (!near(config.drive.wheel_base_lateral, 0.158)) return 16;
  if (!near(config.drive.max_wheel_speed_rad_s, 14.81)) return 17;
  if (!near(config.drive.acceleration_limit_rad_s2, 150.0)) return 18;
  if (!near(config.drive.deceleration_limit_rad_s2, 220.0)) return 19;

  if (!near(config.manipulator.vision_cargo_max_size_x_m, 0.05)) return 20;
  if (!near(config.manipulator.vision_cargo_max_size_y_m, 0.05)) return 21;
  if (!near(config.manipulator.vision_cargo_max_size_z_m, 0.12)) return 22;

  if (!near(config.navigation.runtime.position_tolerance, 0.05)) return 23;
  if (!near(config.navigation.runtime.heading_tolerance_rad, 0.08)) return 24;
  if (!near(config.navigation.runtime.zone_clearance, 0.32)) return 25;
  if (!near(config.navigation.final_align_gain, 3.4)) return 26;
  if (!near(config.navigation.min_angular_command, 0.28)) return 27;
  if (!near(config.navigation.lidar_caution_range_m, 1.45)) return 28;

  if (!near(config.perception.camera_range_fallback_m, 1.55)) return 29;
  if (!near(config.perception.camera_min_score, 0.025)) return 30;

  if (!near(config.mapping.grid_cell_m, 0.25)) return 31;
  if (!near(config.mapping.max_extent_x_m, 22.0)) return 32;
  if (!near(config.mapping.max_extent_y_m, 17.0)) return 33;

  if (config.schedule.lifecycle.zone_reload_interval != 10) return 34;
  if (config.schedule.lifecycle.route_reload_interval != 20) return 35;
  if (config.schedule.lifecycle.motion_reload_interval != 20) return 36;
  if (config.schedule.lifecycle.runtime_command_reload_interval != 6) return 37;
  if (config.schedule.lifecycle.map_write_interval != 60) return 38;
  if (config.schedule.lifecycle.camera_capture_interval != 4) return 39;
  if (config.schedule.lifecycle.camera_write_interval != 12) return 40;
  if (config.schedule.lifecycle.state_write_interval != 4) return 41;
  return 0;
}
