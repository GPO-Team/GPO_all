#include "controller_control_config.h"

ControllerControlConfig controller_control_config_default(void) {
  const ControllerControlConfig config = {
      .time_step_ms = 16,
      .geometry = {
          .robot_length_m = 0.60,
          .robot_width_m = 0.40,
          .robot_half_length_m = 0.30,
          .robot_half_width_m = 0.20,
          .start_height_m = 0.102838,
          .lidar_local_x_m = 0.285,
          .lidar_local_y_m = 0.0,
          .lidar_local_z_m = 0.17,
          .camera_local_x_m = 0.285,
          .camera_local_y_m = 0.0,
          .camera_local_z_m = 0.225,
          .camera_height_above_floor_m = 0.327,
          .camera_default_width = 320,
          .camera_default_height = 180,
          .camera_default_fov_rad = 1.05,
          .camera_horizon_ratio = 0.5,
      },
      .drive = {
          .wheel_radius = 0.05,
          .wheel_base_longitudinal = 0.228,
          .wheel_base_lateral = 0.158,
          .max_wheel_speed_rad_s = 14.81,
          .acceleration_limit_rad_s2 = 150.0,
          .deceleration_limit_rad_s2 = 220.0,
      },
      .manipulator = {
          .vision_cargo_max_size_x_m = 0.05,
          .vision_cargo_max_size_y_m = 0.05,
          .vision_cargo_max_size_z_m = 0.12,
      },
      .navigation = {
          .runtime = {
              .position_tolerance = 0.05,
              .heading_tolerance_rad = 0.08,
              .zone_clearance = 0.32,
              .relocation_distance = 0.45,
              .relocation_heading_rad = 1.20,
          },
          .final_align_gain = 3.4,
          .min_angular_command = 0.28,
          .lidar_caution_range_m = 1.45,
          .lidar_stop_range_m = 0.31,
          .lidar_gap_min_range_m = 0.46,
      },
      .perception = {
          .camera_min_score = 0.025,
          .camera_range_fallback_m = 1.55,
      },
      .mapping = {
          .grid_cell_m = 0.25,
          .max_boundary_points = 4096,
          .contour_offset_m = 0.45,
          .interior_offset_m = 0.70,
          .strip_m = 1.10,
          .min_contour_step_m = 1.15,
          .max_contour_step_m = 1.45,
          .min_strip_length_m = 0.65,
          .rdp_epsilon_m = 0.34,
          .map_obstacle_clearance_m = 0.45,
          .max_extent_x_m = 22.0,
          .max_extent_y_m = 17.0,
      },
      .schedule = {
          .lifecycle = {
              .zone_reload_interval = 10,
              .route_reload_interval = 20,
              .motion_reload_interval = 20,
              .runtime_command_reload_interval = 6,
              .map_write_interval = 60,
              .camera_capture_interval = 4,
              .camera_write_interval = 12,
              .state_write_interval = 4,
          },
      },
  };
  return config;
}
