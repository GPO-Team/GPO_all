#ifndef YOUBOT_WEB_CONTROLLER_CONTROL_CONFIG_H
#define YOUBOT_WEB_CONTROLLER_CONTROL_CONFIG_H

#include "controller_lifecycle.h"
#include "controller_runtime.h"

typedef struct {
  double wheel_radius;
  double wheel_base_longitudinal;
  double wheel_base_lateral;
  double max_wheel_speed_rad_s;
  double acceleration_limit_rad_s2;
  double deceleration_limit_rad_s2;
} ControllerDriveSettings;

typedef struct {
  ControllerRuntimeNavigationConfig runtime;
  double final_align_gain;
  double min_angular_command;
  double lidar_caution_range_m;
  double lidar_stop_range_m;
  double lidar_gap_min_range_m;
} ControllerNavigationConfig;

typedef struct {
  double camera_min_score;
  double camera_range_fallback_m;
} ControllerPerceptionConfig;

typedef struct {
  double grid_cell_m;
  int max_boundary_points;
  double contour_offset_m;
  double interior_offset_m;
  double strip_m;
  double min_contour_step_m;
  double max_contour_step_m;
  double min_strip_length_m;
  double rdp_epsilon_m;
  double map_obstacle_clearance_m;
  double max_extent_x_m;
  double max_extent_y_m;
} ControllerMappingConfig;

typedef struct {
  ControllerLifecycleScheduleConfig lifecycle;
} ControllerScheduleConfig;

typedef struct {
  double robot_length_m;
  double robot_width_m;
  double robot_half_length_m;
  double robot_half_width_m;
  double start_height_m;
  double lidar_local_x_m;
  double lidar_local_y_m;
  double lidar_local_z_m;
  double camera_local_x_m;
  double camera_local_y_m;
  double camera_local_z_m;
  double camera_height_above_floor_m;
  int camera_default_width;
  int camera_default_height;
  double camera_default_fov_rad;
  double camera_horizon_ratio;
} ControllerRobotGeometryConfig;

typedef struct {
  double vision_cargo_max_size_x_m;
  double vision_cargo_max_size_y_m;
  double vision_cargo_max_size_z_m;
} ControllerManipulatorConfig;

typedef struct {
  int time_step_ms;
  ControllerRobotGeometryConfig geometry;
  ControllerDriveSettings drive;
  ControllerManipulatorConfig manipulator;
  ControllerNavigationConfig navigation;
  ControllerPerceptionConfig perception;
  ControllerMappingConfig mapping;
  ControllerScheduleConfig schedule;
} ControllerControlConfig;

ControllerControlConfig controller_control_config_default(void);

#endif
