#include "controller_navigation_state.h"

void controller_navigation_state_reset(ControllerRuntime *r, double x, double z) {
  if (!r) return;
  r->navigation_mode = NAV_MODE_IDLE;
  r->navigation_waypoint_index = -1;
  r->navigation_segment_start_x = x;
  r->navigation_segment_start_z = z;
  r->waypoint_best_distance_m = 1e9;
  r->waypoint_no_progress_steps = 0;
  r->avoidance.active = 0;
  controller_path_planner_state_reset(&r->path_planner);
  controller_dwa_state_reset(&r->dwa);
  r->mapping_survey.replan_cooldown_steps = 0;
}

void controller_navigation_state_begin(ControllerRuntime *r, int w, double x, double z) {
  if (!r) return;
  r->navigation_waypoint_index = w;
  r->navigation_segment_start_x = x;
  r->navigation_segment_start_z = z;
  r->waypoint_best_distance_m = 1e9;
  r->waypoint_no_progress_steps = 0;
  r->navigation_mode = NAV_MODE_TURN;
  controller_path_planner_state_reset(&r->path_planner);
  controller_dwa_state_reset(&r->dwa);
}

void controller_navigation_state_ensure(ControllerRuntime *r, double x, double z) {
  if (r && r->navigation_waypoint_index != r->current_waypoint_index) {
    controller_navigation_state_begin(r, r->current_waypoint_index, x, z);
  }
}

void controller_navigation_state_clear_local(ControllerRuntime *r, double x, double z) {
  if (!r) return;
  (void)x;
  (void)z;
  r->avoidance.active = 0;
  controller_dwa_state_reset(&r->dwa);
}

int controller_navigation_state_update_obstacle_stall(
    ControllerRuntime *r,
    double dist_to_target,
    int has_next_waypoint,
    int near_obstacle,
    int timeout_steps) {
  if (!r) return 0;
  if (r->waypoint_best_distance_m <= 0.0 || r->waypoint_best_distance_m > 1e8 ||
      dist_to_target + 0.05 < r->waypoint_best_distance_m) {
    r->waypoint_best_distance_m = dist_to_target;
    r->waypoint_no_progress_steps = 0;
    return 0;
  }
  if (!has_next_waypoint || !near_obstacle) {
    r->waypoint_no_progress_steps = 0;
    return 0;
  }
  ++r->waypoint_no_progress_steps;
  return r->waypoint_no_progress_steps >= (timeout_steps > 0 ? timeout_steps : 1);
}
