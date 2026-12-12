#include "controller_mapping_survey_safety_service.h"

#include <assert.h>

int main(void) {
  ControllerRuntime runtime;
  ControllerMappingRuntime mapping_runtime;
  ControllerPerceptionRuntime perception_runtime;
  controller_runtime_init(&runtime);
  controller_mapping_runtime_init(&mapping_runtime, NULL);
  const ControllerOccupancyGridConfig grid_config = controller_occupancy_grid_default_config();
  assert(controller_mapping_runtime_init_occupancy_grid(&mapping_runtime, &grid_config));
  controller_perception_runtime_init(&perception_runtime);

  runtime.route.count = 1;
  runtime.route.waypoints[0] = Waypoint{2.0, 0.0, 0.0, 0};
  runtime.mapping_survey.route_active = 1;

  for (int i = 0; i < 4; ++i) {
    controller_occupancy_grid_observe_lidar_ray(
        &mapping_runtime.occupancy_grid, 0.0, 1.0, 1.0, 1.0, 1, 1.0);
  }
  controller_occupancy_grid_update_edt(&mapping_runtime.occupancy_grid);

  ControllerMappingSurveySafetyService service;
  controller_mapping_survey_safety_service_init(
      &service,
      &runtime,
      &mapping_runtime,
      &perception_runtime,
      ControllerMappingSurveySafetyServiceConfig{6.0, 0.18, 22.0, 17.0, 0.45, 0.25});

  assert(controller_mapping_survey_safety_service_point_safe(
      &service, 0.0, 0.0, -1, 0.30, 1.0));
  assert(!controller_mapping_survey_safety_service_point_safe(
      &service, 1.15, 1.0, -1, 0.30, 1.0));

  controller_mapping_runtime_shutdown(&mapping_runtime);
  return 0;
}
