#include "controller_lidar_runtime.h"

#include "controller_app_config.h"
#include "controller_app_internal.h"
#include "controller_lidar_math.h"
#include "controller_lidar_scan.h"
#include "controller_mapping_runtime.h"
#include "controller_math.h"
#include "controller_webots_sensors.h"

#include <cmath>
#include <webots/robot.h>

void read_pose(double *x, double *y, double *heading);

static int lidar_cluster_is_wide_enough(
    const float *ranges,
    int resolution,
    int index,
    double range,
    double fov,
    double min_width_m,
    double jump_tolerance) {
  if (!ranges || resolution <= 1 || fov <= EPS || range <= EPS) return 0;
  const double step_angle = fov / (double)(resolution - 1);
  if (step_angle <= EPS) return 0;

  int left_idx = index;
  while (left_idx > 0) {
    const double r = (double)ranges[left_idx - 1];
    if (!controller_math_is_finite(r) || fabs(r - range) > jump_tolerance) break;
    --left_idx;
  }

  int right_idx = index;
  while (right_idx + 1 < resolution) {
    const double r = (double)ranges[right_idx + 1];
    if (!controller_math_is_finite(r) || fabs(r - range) > jump_tolerance) break;
    ++right_idx;
  }

  const int span_beams = right_idx - left_idx;
  if (span_beams <= 0) return 0;
  if (range >= 0.30) return 1;
  const double arc_width = (double)span_beams * step_angle * range;
  return arc_width >= min_width_m;
}

void compute_lidar_obstacle_context(LidarObstacleContext *context,
                                    double target_beam_angle,
                                    double preferred_turn_sign) {
  if (!context) return;

  const double effective_max_range =
      perception_runtime.lidar.max_range > EPS
          ? fmin(perception_runtime.lidar.max_range, LIDAR_MAX_TRACE_RANGE)
          : LIDAR_MAX_TRACE_RANGE;
  controller_lidar_context_init(context, effective_max_range);

  if (!perception_runtime.lidar.available ||
      !controller_webots_sensors_has_lidar(&webots_sensors) ||
      perception_runtime.lidar.resolution <= 1 || perception_runtime.lidar.fov <= EPS) return;

  const float *ranges = controller_webots_sensors_lidar_ranges(&webots_sensors);
  if (!ranges) return;

  double robot_x = 0.0;
  double robot_y = 0.0;
  double heading = 0.0;
  read_pose(&robot_x, &robot_y, &heading);

  const double lidar_local_x = control_config.geometry.lidar_local_x_m;
  const double lidar_local_y = control_config.geometry.lidar_local_y_m;
  const double sensor_origin_x =
      robot_x + cos(heading) * lidar_local_x - sin(heading) * lidar_local_y;
  const double sensor_origin_y =
      robot_y + sin(heading) * lidar_local_x + cos(heading) * lidar_local_y;
  const double sigma = fmax(perception_runtime.lidar.fov * 0.22, 0.22);
  const ControllerLidarContextConfig context_config = {
      effective_max_range,
      control_config.navigation.lidar_caution_range_m,
      control_config.navigation.lidar_stop_range_m,
      control_config.navigation.lidar_gap_min_range_m,
      LIDAR_FRONT_SECTOR_RAD,
      LIDAR_CENTER_SECTOR_RAD,
      LIDAR_FRONT_CORNER_MIN_RAD,
      LIDAR_FRONT_CORNER_MAX_RAD,
      sigma,
  };

  for (int i = 0; i < perception_runtime.lidar.resolution; ++i) {
    const double raw_range = (double)ranges[i];
    const int range_is_finite = controller_math_is_finite(raw_range);
    const int raw_hit =
        range_is_finite &&
        raw_range >= 0.03 &&
        raw_range < effective_max_range - 0.02;
    const int obstacle_hit =
        raw_hit &&
        controller_lidar_hit_is_consistent(
            ranges,
            perception_runtime.lidar.resolution,
            i,
            raw_range,
            effective_max_range,
            1,
            0.03,
            LIDAR_RANGE_JUMP_TOLERANCE) &&
        lidar_cluster_is_wide_enough(
            ranges,
            perception_runtime.lidar.resolution,
            i,
            raw_range,
            perception_runtime.lidar.fov,
            0.045,
            0.18);
    const double sensed_range = obstacle_hit
                                    ? clamp_value(raw_range, 0.0, effective_max_range)
                                    : effective_max_range;

    const double alpha = perception_runtime.lidar.resolution > 1
                             ? (double)i / (double)(perception_runtime.lidar.resolution - 1)
                             : 0.5;
    const double beam_angle =
        -0.5 * perception_runtime.lidar.fov + alpha * perception_runtime.lidar.fov;
    int expected_zone_wall = 0;

    if (obstacle_hit) {
      const double world_angle = heading - beam_angle;
      const double hit_x = sensor_origin_x + cos(world_angle) * raw_range;
      const double hit_y = sensor_origin_y + sin(world_angle) * raw_range;

      for (int zone_index = 0; zone_index < controller_runtime.limit_zones.count; ++zone_index) {
        if (point_near_zone_boundary(hit_x,
                                     hit_y,
                                     &controller_runtime.limit_zones.zones[zone_index],
                                     ZONE_WALL_EXPECTED_TOLERANCE)) {
          expected_zone_wall = 1;
          break;
        }
      }
    }

    controller_lidar_context_observe(
        context,
        &context_config,
        sensed_range,
        beam_angle,
        obstacle_hit,
        expected_zone_wall,
        target_beam_angle,
        preferred_turn_sign);
  }

  const double now_time = wb_robot_get_time();
  const double cos_h = cos(heading);
  const double sin_h = sin(heading);
  for (int i = 0; i < perception_runtime.trace_count; ++i) {
    const ObstacleTracePoint *pt = &perception_runtime.trace[i];
    if (now_time - pt->last_seen_time > 2.5) continue;
    const double dx = pt->x - robot_x;
    const double dy = pt->y - robot_y;
    const double local_x = cos_h * dx + sin_h * dy;
    const double local_y = -sin_h * dx + cos_h * dy;

    if (local_x >= -0.36 && local_x <= 0.36 && fabs(local_y) <= 0.48) {
      const double hull_air_gap = fmax(0.02, fabs(local_y) - 0.20);
      const double side_pressure = clamp_value((0.28 - hull_air_gap) / 0.28, 0.0, 1.0);
      if (local_y > 0.0) {
        if (hull_air_gap < context->unexpected_left_min_range) {
          context->unexpected_left_min_range = hull_air_gap;
        }
        context->unexpected_left_score += 0.35 * side_pressure;
      } else {
        if (hull_air_gap < context->unexpected_right_min_range) {
          context->unexpected_right_min_range = hull_air_gap;
        }
        context->unexpected_right_score += 0.35 * side_pressure;
      }
    }
  }
}

void capture_lidar_trace(void) {
  double robot_x = 0.0;
  double robot_y = 0.0;
  double heading = 0.0;
  read_pose(&robot_x, &robot_y, &heading);
  const float *ranges = controller_webots_sensors_lidar_ranges(&webots_sensors);
  const double now_time = wb_robot_get_time();
  const ControllerLidarScanConfig scan_config = {
      LIDAR_SAMPLE_STRIDE,
      LIDAR_MIN_TRACE_RANGE,
      LIDAR_MAX_TRACE_RANGE,
      LIDAR_RANGE_JUMP_TOLERANCE,
      control_config.geometry.lidar_local_x_m,
      control_config.geometry.lidar_local_y_m,
      LIDAR_FRONT_SECTOR_RAD,
      LIDAR_CENTER_SECTOR_RAD,
      LIDAR_FRONT_CORNER_MIN_RAD,
      LIDAR_FRONT_CORNER_MAX_RAD,
      LIDAR_NEAR_ROBOT_IGNORE_RADIUS,
      LIDAR_SNAP_STEP,
      LIDAR_TRACE_SPACING,
  };
  controller_perception_runtime_capture_lidar(
      &perception_runtime,
      &scan_config,
      ranges,
      robot_x,
      robot_y,
      heading,
      now_time,
      LIDAR_TRACE_TTL_SECONDS);

  if (controller_occupancy_grid_is_ready(&mapping_runtime.occupancy_grid) &&
      perception_runtime.lidar.available && ranges &&
      perception_runtime.lidar.resolution > 1 &&
      perception_runtime.lidar.fov > EPS) {
    const double effective_max_range =
        perception_runtime.lidar.max_range > EPS
            ? fmin(perception_runtime.lidar.max_range, LIDAR_MAX_TRACE_RANGE)
            : LIDAR_MAX_TRACE_RANGE;
    controller_occupancy_grid_observe_lidar_scan(
        &mapping_runtime.occupancy_grid,
        ranges,
        perception_runtime.lidar.resolution,
        perception_runtime.lidar.fov,
        LIDAR_MIN_TRACE_RANGE,
        effective_max_range,
        LIDAR_RANGE_JUMP_TOLERANCE,
        control_config.geometry.lidar_local_x_m,
        control_config.geometry.lidar_local_y_m,
        robot_x,
        robot_y,
        heading,
        now_time);
  }
}

void merge_trace_into_map(double now_time) {
  controller_mapping_runtime_merge_trace(
      &mapping_runtime,
      perception_runtime.trace,
      perception_runtime.trace_count,
      now_time,
      MAP_MERGE_MAX_AGE_S,
      MAP_MERGE_MIN_HIT_COUNT,
      EPS);
}