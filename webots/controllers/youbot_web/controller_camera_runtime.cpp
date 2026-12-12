#include "controller_camera_runtime.h"

#include "controller_app_config.h"
#include "controller_app_context.h"
#include "controller_camera.h"
#include "controller_camera_render.h"
#include "controller_camera_virtual.h"
#include "controller_io.h"
#include "controller_mapping_runtime.h"
#include "controller_math.h"
#include "controller_navigation_runtime.h"
#include "controller_occupancy_grid.h"
#include "controller_webots_adapter.h"
#include "controller_webots_camera_adapter.h"
#include "controller_webots_camera_map_sync.h"
#include "controller_webots_camera_perception.h"
#include "controller_webots_camera_range.h"

#include <algorithm>
#include <cmath>
#include <string.h>
#include <webots/supervisor.h>

static ControllerWebotsCameraMapSyncContext camera_map_sync_context(void) {
  double robot_x = 0.0;
  double robot_y = 0.0;
  double heading = 0.0;
  read_pose(&robot_x, &robot_y, &heading);

  return ControllerWebotsCameraMapSyncContext{
      controller_app.mapping_runtime.store.camera_map,
      &controller_app.mapping_runtime.store.camera_count,
      MAX_CAMERA_MAP_POINTS,
      controller_app.mapping_runtime.store.camera_free_map,
      &controller_app.mapping_runtime.store.camera_free_count,
      MAX_CAMERA_FREE_MAP_POINTS,
      CAMERA_MAP_CELL_SIZE,
      EPS,
      {
          controller_app.control_config.geometry.lidar_local_x_m,
          controller_app.control_config.geometry.lidar_local_y_m,
          LIDAR_MIN_TRACE_RANGE,
          LIDAR_MAX_TRACE_RANGE,
          CAMERA_FREE_RAY_MIN_RANGE_M,
          CAMERA_FREE_RAY_MARGIN_M,
          CAMERA_FREE_RAY_STEP_M,
          LIDAR_NEAR_ROBOT_IGNORE_RADIUS,
      },
      {robot_x, robot_y, heading},
  };
}

void merge_camera_free_ray_into_map(double relative_angle, double range, int confidence_boost) {
  ControllerWebotsCameraMapSyncContext context = camera_map_sync_context();
  if (controller_occupancy_grid_is_ready(&controller_app.mapping_runtime.occupancy_grid)) {
    if (!controller_math_is_finite(relative_angle) || !controller_math_is_finite(range) ||
        range < context.geometry.free_ray_min_range) {
      return;
    }
    const double usable_range = clamp_value(
        range - context.geometry.free_ray_margin,
        context.geometry.free_ray_min_range,
        context.geometry.max_trace_range);
    const double origin_x =
        context.pose.x + cos(context.pose.heading) * context.geometry.sensor_local_x -
        sin(context.pose.heading) * context.geometry.sensor_local_y;
    const double origin_y =
        context.pose.y + sin(context.pose.heading) * context.geometry.sensor_local_x +
        cos(context.pose.heading) * context.geometry.sensor_local_y;
    const double world_angle = context.pose.heading - relative_angle;
    const double end_x = origin_x + cos(world_angle) * usable_range;
    const double end_y = origin_y + sin(world_angle) * usable_range;
    controller_occupancy_grid_observe_camera_free_ray(
        &controller_app.mapping_runtime.occupancy_grid,
        origin_x,
        origin_y,
        end_x,
        end_y,
        wb_robot_get_time());
    controller_mapping_runtime_sync_projections(&controller_app.mapping_runtime);
    return;
  }
  if (controller_webots_camera_map_sync_free_ray(
          &context, relative_angle, range, confidence_boost)) {
    controller_app.mapping_runtime.store.camera_dirty = 1;
  }
}

void merge_camera_observation_into_map(double relative_angle, double range, int confidence_boost) {
  ControllerWebotsCameraMapSyncContext context = camera_map_sync_context();
  if (controller_occupancy_grid_is_ready(&controller_app.mapping_runtime.occupancy_grid)) {
    if (!controller_math_is_finite(relative_angle) || !controller_math_is_finite(range) ||
        range > 2.20 || confidence_boost < 1) {
      return;
    }
    ControllerCameraMapPoint point;
    if (!controller_camera_obstacle_point(
            &context.geometry, &context.pose, relative_angle, range, &point)) {
      return;
    }
    controller_occupancy_grid_observe_camera_obstacle(
        &controller_app.mapping_runtime.occupancy_grid,
        point.x,
        point.y,
        wb_robot_get_time());
    controller_mapping_runtime_sync_projections(&controller_app.mapping_runtime);
    return;
  }
  if (controller_webots_camera_map_sync_observation(
          &context, relative_angle, range, confidence_boost)) {
    controller_app.mapping_runtime.store.camera_dirty = 1;
  }
}

static double camera_time(const ControllerCameraRuntime *runtime) {
  return runtime->operations.current_time
             ? runtime->operations.current_time(runtime->operations.context)
             : 0.0;
}

static double estimate_range(
    const ControllerCameraRuntime *runtime,
    double relative_angle,
    double fallback_range) {
  return controller_webots_camera_range_from_lidar(
      runtime->sensors,
      runtime->perception->lidar.available,
      runtime->perception->lidar.resolution,
      runtime->perception->lidar.fov,
      relative_angle,
      runtime->config.range_search_window,
      runtime->config.min_trace_range,
      runtime->config.max_trace_range,
      fallback_range);
}

static void populate_camera_projection(
    ControllerCameraRuntime *runtime,
    double effective_fov,
    double robot_x,
    double robot_z,
    double robot_heading,
    ControllerWebotsCameraPerception *result) {
  result->camera.width = runtime->perception->camera.width;
  result->camera.height = runtime->perception->camera.height;
  result->camera.focal_px =
      (result->camera.width > 0 && effective_fov > 1e-6)
          ? (0.5 * (double)result->camera.width) / tan(0.5 * effective_fov)
          : 0.0;

  const WbNodeRef camera = wb_supervisor_node_get_from_device(runtime->sensors->camera);
  const double *camera_position = camera ? wb_supervisor_node_get_position(camera) : nullptr;
  const double *orientation = camera ? wb_supervisor_node_get_orientation(camera) : nullptr;
  if (camera_position && orientation) {
    memcpy(result->camera.position, camera_position, sizeof(result->camera.position));
    memcpy(result->camera.orientation, orientation, sizeof(result->camera.orientation));
    return;
  }

  const double c = cos(robot_heading);
  const double s = sin(robot_heading);
  const double lx = controller_app.control_config.geometry.camera_local_x_m;
  const double ly = controller_app.control_config.geometry.camera_local_y_m;
  result->camera.position[0] = robot_x + c * lx - s * ly;
  result->camera.position[1] = robot_z + s * lx + c * ly;
  result->camera.position[2] =
      controller_app.control_config.geometry.camera_height_above_floor_m;
  result->camera.orientation[0] = c;
  result->camera.orientation[1] = -s;
  result->camera.orientation[2] = 0.0;
  result->camera.orientation[3] = s;
  result->camera.orientation[4] = c;
  result->camera.orientation[5] = 0.0;
  result->camera.orientation[6] = 0.0;
  result->camera.orientation[7] = 0.0;
  result->camera.orientation[8] = 1.0;
}

static void merge_visible_frustum(
    ControllerCameraRuntime *runtime,
    double effective_fov,
    double default_range,
    const ControllerWebotsCameraPerception *perception) {
  if (!runtime->perception->camera.available || !runtime->operations.merge_free_ray) return;
  const double half_fov =
      (effective_fov > 1e-6 ? effective_fov : runtime->config.default_fov) * 0.5;
  const int sample_count = 12;
  for (int index = 0; index <= sample_count; ++index) {
    const double t = ((double)index / (double)sample_count) * 2.0 - 1.0;
    const double angle = t * half_fov * 0.92;
    double range = estimate_range(runtime, angle, default_range);
    int suppress_free_ray = 0;

    if (perception) {
      for (int k = 0; k < perception->object_count; ++k) {
        const ControllerWebotsDetectedObject &obj = perception->objects[k];
        if (obj.occluded_by_lidar) continue;
        const double sector_half = fmax(obj.half_angle_width, 0.02) + 0.03;
        if (fabs(angle - obj.angle) <= sector_half) {
          const double obj_range =
              obj.range_m > 0.05 ? obj.range_m : obj.visual_range_m;
          if (obj_range <= runtime->config.max_trace_range) {
            suppress_free_ray = 1;
            break;
          }
        }
      }
      if (!suppress_free_ray && perception->visible && perception->obstacle_lidar_confirmed &&
          fabs(angle - perception->angle) <= 0.14) {
        suppress_free_ray = 1;
      }
    }

    if (suppress_free_ray) continue;
    runtime->operations.merge_free_ray(
        runtime->operations.context,
        angle,
        clamp_value(range, runtime->config.free_ray_min_range, runtime->config.max_trace_range),
        1);
  }
}

static void update_obstacle_hint(ControllerCameraRuntime *runtime) {
  const int step = *runtime->step_counter;
  controller_perception_runtime_reset_camera_observation(runtime->perception, step);
  if (!runtime->perception->camera.available ||
      !controller_webots_sensors_has_camera(runtime->sensors) ||
      runtime->perception->camera.width <= 0 || runtime->perception->camera.height <= 0) {
    return;
  }
  const unsigned char *image = controller_webots_sensors_camera_image(runtime->sensors);
  if (!image) return;
  const double effective_fov = runtime->perception->camera.fov > 1e-9
                                   ? runtime->perception->camera.fov
                                   : runtime->config.default_fov;

  double robot_x = 0.0;
  double robot_z = 0.0;
  double robot_heading = 0.0;
  if (runtime->operations.read_pose) {
    runtime->operations.read_pose(runtime->operations.context, &robot_x, &robot_z, &robot_heading);
  } else {
    read_pose(&robot_x, &robot_z, &robot_heading);
  }

  ControllerWebotsCameraPerception result{};
  populate_camera_projection(
      runtime, effective_fov, robot_x, robot_z, robot_heading, &result);

  controller_webots_camera_perception_analyze(
      image,
      runtime->perception->camera.width,
      runtime->perception->camera.height,
      effective_fov,
      runtime->config.min_obstacle_score,
      &result);

  const float *lidar_ranges =
      (runtime->perception->lidar.available && controller_webots_sensors_has_lidar(runtime->sensors))
          ? controller_webots_sensors_lidar_ranges(runtime->sensors)
          : nullptr;

  controller_webots_camera_perception_fuse_lidar(
      &result,
      lidar_ranges,
      runtime->perception->lidar.resolution,
      runtime->perception->lidar.fov,
      runtime->config.range_search_window,
      runtime->config.min_trace_range,
      runtime->config.max_trace_range,
      controller_app.control_config.geometry.lidar_local_x_m,
      controller_app.control_config.geometry.lidar_local_y_m,
      robot_x,
      robot_z,
      robot_heading,
      camera_time(runtime));

  ControllerPerceptionCameraObservation observation = {
      .score = 0.0,
      .update_step = step,
  };

  bool has_visible_unoccluded_object = false;
  for (int i = 0; i < result.object_count; ++i) {
    const ControllerWebotsDetectedObject &obj = result.objects[i];
    if (!obj.occluded_by_lidar && obj.pixel_count >= 14) {
      has_visible_unoccluded_object = true;
      break;
    }
  }

  if (has_visible_unoccluded_object && result.visible &&
      (result.obstacle_lidar_confirmed ||
       (result.score >= 0.65 && result.detection_count >= 14))) {
    const double resolved_range = clamp_value(
        result.fallback_range_m > 0.05 ? result.fallback_range_m : runtime->config.range_fallback,
        runtime->config.min_trace_range,
        runtime->config.max_trace_range);

    observation.visible = 1;
    observation.score = result.score;
    observation.center_offset = result.center_offset;
    observation.angle = result.angle;
    observation.range = resolved_range;
    observation.detection_count = result.detection_count;

    merge_visible_frustum(
        runtime,
        effective_fov,
        runtime->config.range_fallback,
        &result);

    if (runtime->operations.merge_observation) {
      int merged_any_object = 0;
      for (int i = 0; i < result.object_count; ++i) {
        const ControllerWebotsDetectedObject &obj = result.objects[i];
        if (obj.occluded_by_lidar || obj.pixel_count < 14) continue;
        const double obj_range =
            obj.range_m > 0.05 ? obj.range_m : obj.visual_range_m;
        if (obj_range < runtime->config.min_trace_range || obj_range > 2.20) continue;

        const int boost = obj.lidar_confirmed ? 5 : 3;
        const double half_w = fmax(obj.half_angle_width, 0.0);
        const double angular_step = fmax(0.03, atan2(0.05, fmax(obj_range, 0.35)));
        if (half_w <= 0.5 * angular_step) {
          runtime->operations.merge_observation(
              runtime->operations.context, obj.angle, obj_range, boost);
        } else {
          const int steps = std::max(1, (int)ceil((2.0 * half_w) / angular_step));
          const int capped_steps = std::min(steps, 16);
          for (int s = 0; s <= capped_steps; ++s) {
            const double alpha = (double)s / (double)capped_steps;
            const double sample_angle = (obj.angle - half_w) + alpha * (2.0 * half_w);
            runtime->operations.merge_observation(
                runtime->operations.context, sample_angle, obj_range, boost);
          }
        }
        merged_any_object = 1;
      }
      if (!merged_any_object && resolved_range <= 2.20 &&
          result.obstacle_lidar_confirmed) {
        runtime->operations.merge_observation(
            runtime->operations.context,
            observation.angle,
            observation.range,
            result.confidence_boost > 0 ? result.confidence_boost : 5);
      }
    }
  } else {
    merge_visible_frustum(
        runtime,
        effective_fov,
        runtime->config.range_fallback,
        &result);
  }

  controller_perception_runtime_update_camera(runtime->perception, &observation);
}

static void draw_overlay(
    ControllerCameraRuntime *runtime,
    unsigned char *pixels,
    double effective_fov) {
  controller_camera_render_reticle(
      pixels, runtime->config.frame_width, runtime->config.frame_height);
  if (runtime->controller->route.count <= 0 ||
      runtime->controller->current_waypoint_index >= runtime->controller->route.count ||
      !controller_webots_pose_is_ready(runtime->pose) || !runtime->operations.read_pose) {
    return;
  }
  double x = 0.0;
  double y = 0.0;
  double heading = 0.0;
  runtime->operations.read_pose(runtime->operations.context, &x, &y, &heading);
  const Waypoint *target =
      &runtime->controller->route.waypoints[runtime->controller->current_waypoint_index];
  const double target_angle = wrap_angle(atan2(target->z - y, target->x - x) - heading);
  if (fabs(target_angle) >= effective_fov * 0.5) return;
  const double offset = clamp_value(target_angle / (effective_fov * 0.5), -1.0, 1.0);
  const int target_x =
      (int)((offset * 0.5 + 0.5) * (runtime->config.frame_width - 1));
  controller_camera_render_waypoint_marker(
      pixels, runtime->config.frame_width, runtime->config.frame_height, target_x);
}

static int write_virtual_frame(ControllerCameraRuntime *runtime) {
  const int width = runtime->config.frame_width;
  const int height = runtime->config.frame_height;
  static unsigned char pixels[CAMERA_FRAME_WIDTH * CAMERA_FRAME_HEIGHT * 3];
  ControllerCameraVirtualCluster clusters[CAMERA_MAX_VIRTUAL_CLUSTERS];
  ControllerCameraVirtualSummary summary = {};
  controller_camera_render_background(pixels, width, height);
  controller_perception_runtime_reset_camera_observation(
      runtime->perception, *runtime->step_counter);
  const double effective_fov = runtime->perception->camera.fov > 1e-9
                                   ? runtime->perception->camera.fov
                                   : runtime->config.default_fov;
  const ControllerCameraVirtualConfig virtual_config = {
      runtime->perception->lidar.fov,
      effective_fov,
      runtime->config.min_trace_range,
      runtime->config.max_trace_range,
      runtime->config.track_caution_range,
      runtime->config.avoid_stop_range,
      0.42,
  };
  const float *ranges = NULL;
  if (runtime->perception->lidar.available &&
      controller_webots_sensors_has_lidar(runtime->sensors) &&
      runtime->perception->lidar.resolution > 1 && runtime->perception->lidar.fov > 1e-9) {
    ranges = controller_webots_sensors_lidar_ranges(runtime->sensors);
    controller_camera_virtual_collect(
        ranges,
        runtime->perception->lidar.resolution,
        &virtual_config,
        clusters,
        runtime->config.max_virtual_clusters,
        &summary);
    for (int index = 0; ranges && index < runtime->perception->lidar.resolution; ++index) {
      const double alpha =
          (double)index / (double)(runtime->perception->lidar.resolution - 1);
      const double beam_angle =
          -0.5 * runtime->perception->lidar.fov + alpha * runtime->perception->lidar.fov;
      const double range = ranges[index];
      if (fabs(beam_angle) <= effective_fov * 0.5 &&
          controller_math_is_finite(range) && range > runtime->config.min_trace_range &&
          (index % 10) == 0 && runtime->operations.merge_free_ray) {
        runtime->operations.merge_free_ray(
            runtime->operations.context,
            beam_angle,
            clamp_value(
                range, runtime->config.free_ray_min_range, runtime->config.max_trace_range),
            1);
      }
    }
  }
  controller_camera_virtual_sort_by_range_desc(clusters, summary.cluster_count);
  for (int index = 0; index < summary.cluster_count; ++index) {
    const double range = clamp_value(
        clusters[index].range, 0.12, runtime->config.max_trace_range);
    ControllerCameraVirtualBox box;
    if (!controller_camera_virtual_box(
            &clusters[index], &virtual_config, width, height, &box)) continue;
    controller_camera_render_box(
        pixels, width, height, box.screen_x, box.bottom_y, box.width, box.height, box.danger);
    if (runtime->operations.merge_observation) {
      runtime->operations.merge_observation(
          runtime->operations.context,
          clusters[index].angle,
          range,
          1 + (int)clamp_value((double)clusters[index].beams / 2.0, 1.0, 8.0));
    }
  }
  const ControllerCameraVirtualObservation result =
      controller_camera_virtual_observation(&summary, runtime->config.min_obstacle_score);
  ControllerPerceptionCameraObservation observation = {
      .score = result.score,
      .update_step = *runtime->step_counter,
  };
  if (result.visible) {
    observation.visible = 1;
    observation.center_offset = result.center_offset;
    observation.angle = result.center_offset * effective_fov * 0.5;
    observation.range = estimate_range(runtime, observation.angle, runtime->config.range_fallback);
    observation.detection_count = result.detection_count;
  }
  controller_perception_runtime_update_camera(runtime->perception, &observation);
  draw_overlay(runtime, pixels, effective_fov);
  return write_bmp24(runtime->config.bmp_temp_path, pixels, width, height);
}

void controller_camera_runtime_init(
    ControllerCameraRuntime *runtime,
    ControllerWebotsSensors *sensors,
    ControllerPerceptionRuntime *perception,
    ControllerRuntime *controller,
    ControllerWebotsPose *pose,
    int *step_counter,
    const ControllerCameraRuntimeConfig *config,
    const ControllerCameraRuntimeOperations *operations) {
  if (!runtime) return;
  memset(runtime, 0, sizeof(*runtime));
  runtime->sensors = sensors;
  runtime->perception = perception;
  runtime->controller = controller;
  runtime->pose = pose;
  runtime->step_counter = step_counter;
  if (config) runtime->config = *config;
  if (operations) runtime->operations = *operations;
}

void controller_camera_runtime_configure_sensors(ControllerCameraRuntime *runtime) {
  if (!runtime || !runtime->sensors || !runtime->perception) return;
  const ControllerWebotsAdapterSensorState state = controller_webots_adapter_init_sensors(
      runtime->sensors,
      runtime->config.time_step_ms,
      runtime->config.capture_interval,
      runtime->config.frame_width,
      runtime->config.frame_height,
      runtime->config.default_fov);
  const ControllerPerceptionSensorMetadata metadata = {
      state.lidar_available, state.lidar_resolution, state.lidar_fov, state.lidar_max_range,
      state.camera_available, state.camera_virtual_mode, state.camera_width,
      state.camera_height, state.camera_fov,
  };
  controller_perception_runtime_configure(runtime->perception, &metadata);
}

void controller_camera_runtime_capture(ControllerCameraRuntime *runtime) {
  if (!runtime || !runtime->perception || !runtime->sensors || !runtime->step_counter) return;
  if (!runtime->perception->camera.available || runtime->perception->camera.virtual_mode ||
      !controller_webots_sensors_has_camera(runtime->sensors) ||
      (*runtime->step_counter % runtime->config.capture_interval) != 0) return;
  update_obstacle_hint(runtime);
}

void controller_camera_runtime_publish(ControllerCameraRuntime *runtime) {
  if (!runtime || !runtime->perception || !runtime->sensors || !runtime->step_counter) return;
  const ControllerCameraPublicationRequest request =
      controller_perception_runtime_camera_publication_request(
          runtime->perception,
          (*runtime->step_counter % runtime->config.write_interval) == 0);
  if (!request.requested) return;
  if (request.virtual_mode) {
    if (write_virtual_frame(runtime) == 0) {
      controller_webots_camera_adapter_publish_frame(
          runtime->config.bmp_temp_path,
          runtime->config.bmp_path,
          "camera_frame.bmp",
          "image/bmp",
          camera_time(runtime),
          &runtime->perception->camera.frame);
    }
    return;
  }
  if (!controller_webots_sensors_has_camera(runtime->sensors)) return;
  if (runtime->perception->camera.obstacle_update_step != *runtime->step_counter) {
    update_obstacle_hint(runtime);
  }
  if (controller_webots_sensors_save_camera_image(
          runtime->sensors, runtime->config.jpeg_temp_path, 70) == 0) {
    controller_webots_camera_adapter_publish_frame(
        runtime->config.jpeg_temp_path,
        runtime->config.jpeg_path,
        "camera_frame.jpg",
        "image/jpeg",
        camera_time(runtime),
        &runtime->perception->camera.frame);
  }
}