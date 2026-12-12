#include "controller_navigation_state.h"
#include "controller_navigation_route.h"
#include <assert.h>

int main(void) {
  ControllerRuntime r = {0};
  r.current_waypoint_index = 4;
  r.path_planner.active = 1;
  r.dwa.avoidance_active = 1;
  r.dwa.committed_turn_sign = -1.0;

  controller_navigation_state_begin(&r, 4, 2.0, 3.0);
  assert(r.navigation_mode == NAV_MODE_TURN && r.navigation_segment_start_x == 2.0);
  assert(!r.path_planner.active && r.path_planner.target_waypoint_index == -1);
  assert(!r.dwa.avoidance_active && r.dwa.committed_turn_sign == 0.0);

  r.dwa.avoidance_active = 1;
  controller_navigation_state_clear_local(&r, 0, 0);
  assert(!r.dwa.avoidance_active);

  r.path_planner.active = 1;
  r.dwa.avoidance_active = 1;
  controller_navigation_state_reset(&r, 0, 0);
  assert(r.navigation_mode == NAV_MODE_IDLE && r.navigation_waypoint_index == -1);
  assert(!r.path_planner.active && !r.dwa.avoidance_active);

  // Ordered route 1 -> 2 -> 3 -> 4 (plus anchor at index 0) must advance strictly in order
  r.route.count = 5;
  r.route.waypoints[0] = Waypoint{0.0, 0.0, 0.0, 0};
  r.route.waypoints[1] = Waypoint{1.0, 0.0, 0.0, 0};
  r.route.waypoints[2] = Waypoint{2.0, 1.0, 0.0, 0};
  r.route.waypoints[3] = Waypoint{3.0, -1.0, 0.0, 0};
  r.route.waypoints[4] = Waypoint{4.0, 0.0, 0.0, 0};
  r.current_waypoint_index = 0;
  r.route_finished = 0;

  ControllerNavigationRouteOutput out = {0};
  assert(controller_navigation_route_evaluate(
             &r.route, &r.current_waypoint_index, &r.route_finished,
             0.0, 0.0, 0.0, 0.05, 0.08, &out) == CONTROLLER_NAVIGATION_ROUTE_ADVANCED);
  assert(r.current_waypoint_index == 1);
  controller_navigation_state_begin(&r, r.current_waypoint_index, 0.0, 0.0);
  assert(r.navigation_segment_start_x == 0.0 && r.navigation_segment_start_z == 0.0);

  assert(controller_navigation_route_evaluate(
             &r.route, &r.current_waypoint_index, &r.route_finished,
             1.0, 0.0, 0.0, 0.05, 0.08, &out) == CONTROLLER_NAVIGATION_ROUTE_ADVANCED);
  assert(r.current_waypoint_index == 2);
  controller_navigation_state_begin(&r, r.current_waypoint_index, 1.0, 0.0);
  assert(r.navigation_segment_start_x == 1.0 && r.navigation_segment_start_z == 0.0);

  assert(controller_navigation_route_evaluate(
             &r.route, &r.current_waypoint_index, &r.route_finished,
             2.0, 1.0, 0.0, 0.05, 0.08, &out) == CONTROLLER_NAVIGATION_ROUTE_ADVANCED);
  assert(r.current_waypoint_index == 3);

  assert(controller_navigation_route_evaluate(
             &r.route, &r.current_waypoint_index, &r.route_finished,
             3.0, -1.0, 0.0, 0.05, 0.08, &out) == CONTROLLER_NAVIGATION_ROUTE_ADVANCED);
  assert(r.current_waypoint_index == 4);

  assert(controller_navigation_route_evaluate(
             &r.route, &r.current_waypoint_index, &r.route_finished,
             4.0, 0.0, 0.0, 0.05, 0.08, &out) == CONTROLLER_NAVIGATION_ROUTE_COMPLETED);
  assert(r.route_finished == 1);
  return 0;
}
