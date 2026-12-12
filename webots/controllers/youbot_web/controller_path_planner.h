#ifndef YOUBOT_WEB_CONTROLLER_PATH_PLANNER_H
#define YOUBOT_WEB_CONTROLLER_PATH_PLANNER_H

#include "controller_occupancy_grid.h"
#include "controller_types.h"

#define CONTROLLER_PATH_MAX_WAYPOINTS 64

typedef enum {
  CONTROLLER_PATH_DIRECT = 0,
  CONTROLLER_PATH_DETOUR = 1,
  CONTROLLER_PATH_SNAPPED_TARGET = 2,
  CONTROLLER_PATH_SKIP_WAYPOINT = 3,
  CONTROLLER_PATH_BLOCKED = 4,
} ControllerPathStatus;

typedef struct {
  int active;
  int target_waypoint_index;
  int path_count;
  SurveyPoint path[CONTROLLER_PATH_MAX_WAYPOINTS];
  double resolved_target_x;
  double resolved_target_z;
  int target_snapped;
  double last_plan_x;
  double last_plan_z;
  int grid_revision;
  ControllerPathStatus status;
} ControllerPathPlannerState;

typedef struct {
  double robot_clearance_m;
  double zone_clearance_m;
  double lookahead_distance_m;
  double target_snap_max_m;
  int max_search_expansions;
} ControllerPathPlannerConfig;

typedef struct {
  ControllerPathStatus status;
  double subgoal_x;
  double subgoal_z;
  double resolved_target_x;
  double resolved_target_z;
  int detour_active;
} ControllerPathPlannerOutput;

ControllerPathPlannerConfig controller_path_planner_default_config(void);

void controller_path_planner_state_reset(ControllerPathPlannerState *state);

int controller_path_planner_point_passable(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double x,
    double y,
    double robot_clearance_m,
    double zone_clearance_m);

int controller_path_planner_segment_passable(
    const ControllerOccupancyGrid *grid,
    const ZoneData *zones,
    int room_zone_index,
    double ax,
    double ay,
    double bx,
    double by,
    double robot_clearance_m,
    double zone_clearance_m);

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
    ControllerPathPlannerOutput *output);

#endif
