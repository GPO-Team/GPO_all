#ifndef YOUBOT_WEB_CONTROLLER_OCCUPANCY_GRID_H
#define YOUBOT_WEB_CONTROLLER_OCCUPANCY_GRID_H

#include "controller_types.h"

#include <stdint.h>

typedef enum {
  OCC_CELL_UNKNOWN = 0,
  OCC_CELL_FREE = 1,
  OCC_CELL_OCCUPIED = 2,
} ControllerOccupancyCellState;

enum {
  OCC_SRC_NONE = 0,
  OCC_SRC_LIDAR_OCC = 1 << 0,
  OCC_SRC_CAMERA_OCC = 1 << 1,
  OCC_SRC_CAMERA_FREE = 1 << 2,
};

typedef struct {
  double min_x;
  double max_x;
  double min_y;
  double max_y;
  double cell_size;
  double l_min;
  double l_max;
  double l_occ_threshold;
  double l_free_threshold;
  double l_lidar_occ;
  double l_lidar_free;
  double l_camera_occ;
  double l_camera_free;
  double camera_protection_seconds;
  double edt_max_distance_m;
} ControllerOccupancyGridConfig;

typedef struct {
  ControllerOccupancyGridConfig config;
  double origin_x;
  double origin_y;
  int width;
  int height;
  int cell_count;
  float *log_odds;
  uint8_t *state;
  uint8_t *source_flags;
  float *distance_m;
  float *last_camera_occ_time;
  int *edt_col_dist_sq;
  int *edt_parabola_v;
  double *edt_parabola_z;
  int edt_dirty;
  int dirty_min_x;
  int dirty_max_x;
  int dirty_min_y;
  int dirty_max_y;
  int has_touched_bounds;
  int touched_min_x;
  int touched_max_x;
  int touched_min_y;
  int touched_max_y;
  int revision;
} ControllerOccupancyGrid;

ControllerOccupancyGridConfig controller_occupancy_grid_default_config(void);

int controller_occupancy_grid_init(
    ControllerOccupancyGrid *grid,
    const ControllerOccupancyGridConfig *config);

void controller_occupancy_grid_free(ControllerOccupancyGrid *grid);

void controller_occupancy_grid_clear(ControllerOccupancyGrid *grid);

int controller_occupancy_grid_is_ready(const ControllerOccupancyGrid *grid);

int controller_occupancy_grid_world_to_cell(
    const ControllerOccupancyGrid *grid,
    double world_x,
    double world_y,
    int *out_gx,
    int *out_gy);

void controller_occupancy_grid_cell_to_world(
    const ControllerOccupancyGrid *grid,
    int gx,
    int gy,
    double *out_x,
    double *out_y);

void controller_occupancy_grid_observe_lidar_ray(
    ControllerOccupancyGrid *grid,
    double origin_x,
    double origin_y,
    double end_x,
    double end_y,
    int is_hit,
    double now_time);

void controller_occupancy_grid_observe_lidar_scan(
    ControllerOccupancyGrid *grid,
    const float *ranges,
    int resolution,
    double fov,
    double min_range,
    double max_range,
    double range_jump_tolerance,
    double sensor_local_x,
    double sensor_local_y,
    double robot_x,
    double robot_y,
    double heading,
    double now_time);

void controller_occupancy_grid_observe_camera_obstacle(
    ControllerOccupancyGrid *grid,
    double world_x,
    double world_y,
    double now_time);

void controller_occupancy_grid_observe_camera_free_ray(
    ControllerOccupancyGrid *grid,
    double origin_x,
    double origin_y,
    double end_x,
    double end_y,
    double now_time);

void controller_occupancy_grid_forget_rectangle(
    ControllerOccupancyGrid *grid,
    double center_x,
    double center_y,
    double size_x,
    double size_y,
    double margin);

void controller_occupancy_grid_update_edt(ControllerOccupancyGrid *grid);

ControllerOccupancyCellState controller_occupancy_grid_cell_state(
    const ControllerOccupancyGrid *grid,
    double world_x,
    double world_y);

double controller_occupancy_grid_distance_at(
    const ControllerOccupancyGrid *grid,
    double world_x,
    double world_y);

/* O(1) rectangular footprint (0.60 x 0.40 m) clearance using 3 inscribed circles
 * at local_x = -0.14, 0.0, +0.14 with radius = 0.20 m + safety_margin. */
double controller_occupancy_grid_pose_clearance(
    const ControllerOccupancyGrid *grid,
    double x,
    double z,
    double heading,
    double safety_margin);

int controller_occupancy_grid_pose_collides(
    const ControllerOccupancyGrid *grid,
    double x,
    double z,
    double heading,
    double safety_margin);

void controller_occupancy_grid_export_layers(
    const ControllerOccupancyGrid *grid,
    MapCell *persistent_map,
    int *persistent_count,
    int persistent_capacity,
    MapCell *camera_map,
    int *camera_count,
    int camera_capacity,
    MapCell *camera_free_map,
    int *camera_free_count,
    int camera_free_capacity,
    double camera_cell_size);

#endif
