#include "controller_mapping_survey_safety_service.h"

void controller_mapping_survey_safety_service_init(
    ControllerMappingSurveySafetyService *service,
    const ControllerRuntime *runtime,
    const ControllerMappingRuntime *mapping_runtime,
    const ControllerPerceptionRuntime *perception_runtime,
    ControllerMappingSurveySafetyServiceConfig config) {
  if (!service) return;
  *service = ControllerMappingSurveySafetyService{
      runtime,
      mapping_runtime,
      perception_runtime,
      config,
  };
}

ControllerMappingSurveySafetyContext controller_mapping_survey_safety_service_context(
    const ControllerMappingSurveySafetyService *service,
    double now) {
  if (!service || !service->runtime || !service->mapping_runtime || !service->perception_runtime) {
    return ControllerMappingSurveySafetyContext{0};
  }
  const ControllerMappingStore *store = &service->mapping_runtime->store;
  return ControllerMappingSurveySafetyContext{
      &service->runtime->limit_zones,
      store->persistent_map,
      store->persistent_count,
      service->perception_runtime->trace,
      service->perception_runtime->trace_count,
      now,
      service->config.trace_ttl_seconds,
      service->config.trace_clearance,
      service->config.max_extent_x,
      service->config.max_extent_y,
      service->config.obstacle_clearance,
      service->config.grid_cell,
      &service->mapping_runtime->occupancy_grid,
  };
}

int controller_mapping_survey_safety_service_point_safe(
    const ControllerMappingSurveySafetyService *service,
    double x,
    double y,
    int room_zone_index,
    double clearance,
    double now) {
  const ControllerMappingSurveySafetyContext context =
      controller_mapping_survey_safety_service_context(service, now);
  return controller_mapping_survey_runtime_point_safe(&context, x, y, room_zone_index, clearance);
}
