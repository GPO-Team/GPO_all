#include "controller_occupancy_grid.h"

#include <cmath>
#include <cstdlib>

namespace {
constexpr double kPi = 3.14159265358979323846;

int nearly_equal(double a, double b, double tol = 1e-4) {
  return fabs(a - b) <= tol;
}

ControllerOccupancyGridConfig make_local_config(void) {
  ControllerOccupancyGridConfig cfg = controller_occupancy_grid_default_config();
  cfg.min_x = -3.0;
  cfg.max_x = 3.0;
  cfg.min_y = -3.0;
  cfg.max_y = 3.0;
  cfg.cell_size = 0.06;
  return cfg;
}
}  // namespace

int main(void) {
  /* 1. Test full workspace bounds [-22..22] x [-17..17] at 0.06 m */
  {
    ControllerOccupancyGrid *full_grid =
        (ControllerOccupancyGrid *)std::malloc(sizeof(ControllerOccupancyGrid));
    if (!full_grid) return 1;
    if (!controller_occupancy_grid_init(full_grid, nullptr)) {
      std::free(full_grid);
      return 2;
    }
    if (!controller_occupancy_grid_is_ready(full_grid)) return 3;
    if (full_grid->width < 733 || full_grid->height < 567) return 4;

    controller_occupancy_grid_observe_lidar_ray(
        full_grid, 0.0, 0.0, 1.20, 0.0, 1, 1.0);
    if (controller_occupancy_grid_cell_state(full_grid, 1.20, 0.0) != OCC_CELL_OCCUPIED) {
      return 5;
    }
    if (!nearly_equal(controller_occupancy_grid_distance_at(full_grid, 1.20, 0.60), 0.60, 1e-3)) {
      return 6;
    }
    controller_occupancy_grid_free(full_grid);
    std::free(full_grid);
  }

  /* 2. Test log-odds accumulation, raycast clearing, sharp corners, and EDT */
  ControllerOccupancyGrid grid;
  const ControllerOccupancyGridConfig cfg = make_local_config();
  if (!controller_occupancy_grid_init(&grid, &cfg)) return 7;

  /* Place an L-shaped sharp corner at (1.02, 0.0) .. (1.02, 0.30) and (1.02, 0.0) .. (1.32, 0.0) */
  for (int k = 0; k <= 5; ++k) {
    const double y = (double)k * 0.06;
    controller_occupancy_grid_observe_lidar_ray(&grid, 0.0, 0.0, 1.02, y, 1, 1.0);
    controller_occupancy_grid_observe_lidar_ray(&grid, 0.0, 0.0, 1.02, y, 1, 1.1);
  }
  for (int k = 1; k <= 5; ++k) {
    const double x = 1.02 + (double)k * 0.06;
    controller_occupancy_grid_observe_lidar_ray(&grid, x, -0.50, x, 0.0, 1, 1.0);
  }

  if (controller_occupancy_grid_cell_state(&grid, 1.02, 0.0) != OCC_CELL_OCCUPIED) return 8;
  /* Adjacent cell in front of the corner must stay FREE (no EMA smearing) */
  if (controller_occupancy_grid_cell_state(&grid, 0.90, 0.0) != OCC_CELL_FREE) return 9;
  if (controller_occupancy_grid_cell_state(&grid, 0.96, 0.0) == OCC_CELL_OCCUPIED) return 10;

  /* Verify exact Euclidean distance transform at straight and diagonal offsets */
  if (!nearly_equal(controller_occupancy_grid_distance_at(&grid, 1.02, 0.0), 0.0)) return 11;
  if (!nearly_equal(controller_occupancy_grid_distance_at(&grid, 0.42, 0.0), 0.60)) return 12;
  /* Nearest occupied cell to (0.72, -0.42) is the corner (1.02, 0.0): sqrt(0.30^2 + 0.42^2) */
  const double expected_diag = hypot(0.30, 0.42);
  if (!nearly_equal(controller_occupancy_grid_distance_at(&grid, 0.72, -0.42), expected_diag)) {
    return 13;
  }

  /* Repeated LiDAR free rays passing through a removed obstacle must clear it */
  for (int s = 0; s < 6; ++s) {
    controller_occupancy_grid_observe_lidar_ray(
        &grid, 0.0, 0.0, 2.40, 0.0, 0, 2.0 + 0.1 * s);
  }
  if (controller_occupancy_grid_cell_state(&grid, 1.02, 0.0) != OCC_CELL_FREE) return 14;
  /* Nearest remaining obstacle to (0.42, 0.0) is now (1.02, 0.06) or (1.08, 0.0):
   * dist((0.42,0), (1.02,0.06)) = sqrt(0.60^2 + 0.06^2) > 0.602 */
  if (controller_occupancy_grid_distance_at(&grid, 0.42, 0.0) <= 0.601) return 15;

  /* 3. Test camera weighting (l_cam < l_lidar) & clearing */
  controller_occupancy_grid_clear(&grid);
  controller_occupancy_grid_observe_camera_obstacle(&grid, 0.90, 0.0, 1.0);
  /* One camera hit is below l_occ_threshold (0.30 < 0.50) */
  if (controller_occupancy_grid_cell_state(&grid, 0.90, 0.0) == OCC_CELL_OCCUPIED) return 16;
  /* Second camera hit confirms it as occupied */
  controller_occupancy_grid_observe_camera_obstacle(&grid, 0.90, 0.0, 1.1);
  if (controller_occupancy_grid_cell_state(&grid, 0.90, 0.0) != OCC_CELL_OCCUPIED) return 17;
  /* While camera protection is active (dt <= 0.45s), one LiDAR free ray over it does not wipe it */
  controller_occupancy_grid_observe_lidar_ray(&grid, 0.0, 0.0, 2.40, 0.0, 0, 1.2);
  if (controller_occupancy_grid_cell_state(&grid, 0.90, 0.0) != OCC_CELL_OCCUPIED) return 18;
  /* Camera free-floor observation clears the low obstacle */
  controller_occupancy_grid_observe_camera_free_ray(&grid, 0.0, 0.0, 1.50, 0.0, 1.3);
  if (controller_occupancy_grid_cell_state(&grid, 0.90, 0.0) == OCC_CELL_OCCUPIED) return 19;

  /* 4. Test O(1) 3-circle rectangular footprint (0.60 x 0.40 m) under rotation */
  controller_occupancy_grid_clear(&grid);
  /* Place obstacle at (0.24, 0.12). At heading = 0, front circle (+0.14, 0) is at distance
   * hypot(0.10, 0.12) = 0.1562 m < 0.20 m -> collides! */
  controller_occupancy_grid_observe_lidar_ray(&grid, -0.5, 0.12, 0.24, 0.12, 1, 1.0);
  if (!controller_occupancy_grid_pose_collides(&grid, 0.0, 0.0, 0.0, 0.0)) return 20;

  /* Rotate robot by +90 deg (heading = pi/2, longitudinal axis along +Y):
   * circles are at (0, -0.14), (0, 0), (0, +0.14).
   * Closest circle to (0.24, 0.12) is (0, +0.14) at distance hypot(0.24, -0.02) = 0.2408 m > 0.20 m */
  const double rotated_clearance =
      controller_occupancy_grid_pose_clearance(&grid, 0.0, 0.0, 0.5 * kPi, 0.0);
  if (rotated_clearance <= 0.03 ||
      controller_occupancy_grid_pose_collides(&grid, 0.0, 0.0, 0.5 * kPi, 0.0)) {
    return 21;
  }
  /* With safety_margin = 0.05 m (required radius = 0.25 m), 0.2408 m now collides */
  if (!controller_occupancy_grid_pose_collides(&grid, 0.0, 0.0, 0.5 * kPi, 0.05)) return 22;

  /* 5. Test layer projection into persistent_map, camera_map, camera_free_map */
  controller_occupancy_grid_observe_camera_obstacle(&grid, 0.60, -0.30, 2.0);
  controller_occupancy_grid_observe_camera_obstacle(&grid, 0.60, -0.30, 2.1);
  controller_occupancy_grid_observe_camera_free_ray(&grid, 0.0, 0.0, 0.42, -0.21, 2.2);
  controller_occupancy_grid_observe_camera_free_ray(&grid, 0.0, 0.0, 0.42, -0.21, 2.3);
  MapCell persistent[64] = {};
  MapCell cam_occ[64] = {};
  MapCell cam_free[64] = {};
  int p_cnt = 0, c_cnt = 0, cf_cnt = 0;
  controller_occupancy_grid_export_layers(
      &grid, persistent, &p_cnt, 64, cam_occ, &c_cnt, 64, cam_free, &cf_cnt, 64, 0.10);
  if (p_cnt < 2 || c_cnt != 1 || cf_cnt < 1) return 23;

  controller_occupancy_grid_free(&grid);
  return 0;
}
