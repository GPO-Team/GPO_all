#ifndef YOUBOT_WEB_CONTROLLER_DWA_PLANNER_H
#define YOUBOT_WEB_CONTROLLER_DWA_PLANNER_H

#include "controller_occupancy_grid.h"
#include "controller_types.h"

typedef struct {
  double control_dt_s;
  double horizon_s;
  int rollout_steps;
  double max_linear_accel;
  double max_angular_accel;
  double reverse_speed_mps;
  double footprint_margin_m;
  double zone_clearance_m;
  double lidar_max_range_m;
  int commit_hold_steps;
  int dead_end_jam_steps;
  double wheel_radius;
  double wheel_coupling;
  double max_wheel_speed_rad_s;
} ControllerDwaConfig;

typedef struct {
  double last_linear_speed;
  double last_angular_speed;
  int avoidance_active;
  double committed_turn_sign;
  int commit_hold_steps;
  int reverse_steps_remaining;
  double last_pose_x;
  double last_pose_z;
  double last_pose_heading;
  int has_last_pose;
  int no_progress_steps;
} ControllerDwaState;

typedef struct {
  double x;
  double z;
  double heading;
  double subgoal_x;
  double subgoal_z;
  double target_x;
  double target_z;
  double segment_start_x;
  double segment_start_z;
  int is_final_waypoint;
  int detour_active;
  double max_linear_speed;
  double max_angular_speed;
  const ControllerOccupancyGrid *grid;
  const ZoneData *zones;
  int room_zone_index;
  const float *lidar_ranges;
  int lidar_resolution;
  double lidar_fov;
  double lidar_local_x;
  double lidar_local_y;
  double ignore_obstacle_x;
  double ignore_obstacle_z;
  double ignore_obstacle_radius;
} ControllerDwaInput;

typedef struct {
  double linear_speed;
  double angular_speed;
  double min_clearance_m;
  int target_corridor_clear_ahead;
  int using_pure_rotation;
  int using_reverse;
  int dead_end_blocked;
} ControllerDwaOutput;

ControllerDwaConfig controller_dwa_default_config(void);

void controller_dwa_state_reset(ControllerDwaState *state);

void controller_dwa_planner_step(
    ControllerDwaState *state,
    const ControllerDwaInput *input,
    const ControllerDwaConfig *config,
    ControllerDwaOutput *output);

#endif
