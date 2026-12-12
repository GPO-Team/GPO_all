#include "controller_mapping_survey_runtime_safety.h"

#include "controller_occupancy_grid.h"

#include <assert.h>
#include <stddef.h>

int main(void) {
  ZoneData zones = {0};
  zones.count = 1;
  zones.zones[0].point_count = 4;
  zones.zones[0].points[0].x = -2.0;
  zones.zones[0].points[0].y = -2.0;
  zones.zones[0].points[1].x = 2.0;
  zones.zones[0].points[1].y = -2.0;
  zones.zones[0].points[2].x = 2.0;
  zones.zones[0].points[2].y = 2.0;
  zones.zones[0].points[3].x = -2.0;
  zones.zones[0].points[3].y = 2.0;

  const MapCell map[1] = {{0.0, 0.0, 1}};
  const ControllerMappingSurveySafetyContext fallback_context = {
      &zones, map, 1, NULL, 0, 1.0, 10.0, 0.18, 3.0, 3.0, 0.18, 0.25, NULL};
  assert(controller_mapping_survey_runtime_point_safe(
             &fallback_context, 1.0, 1.0, 0, 0.20) == 1);
  assert(controller_mapping_survey_runtime_point_safe(
             &fallback_context, 0.05, 0.0, 0, 0.20) == 0);
  assert(controller_mapping_survey_runtime_point_safe(
             &fallback_context, 1.95, 0.0, 0, 0.20) == 0);

  ControllerOccupancyGrid grid;
  const ControllerOccupancyGridConfig grid_config = controller_occupancy_grid_default_config();
  assert(controller_occupancy_grid_init(&grid, &grid_config));
  for (int i = 0; i < 4; ++i) {
    controller_occupancy_grid_observe_lidar_ray(&grid, -1.0, 0.0, 0.0, 0.0, 1, 1.0);
  }
  controller_occupancy_grid_update_edt(&grid);

  const ControllerMappingSurveySafetyContext cspace_context = {
      &zones, NULL, 0, NULL, 0, 1.0, 10.0, 0.18, 3.0, 3.0, 0.30, 0.25, &grid};
  assert(controller_mapping_survey_runtime_point_safe(
             &cspace_context, 1.0, 1.0, 0, 0.30) == 1);
  assert(controller_mapping_survey_runtime_point_safe(
             &cspace_context, 0.15, 0.0, 0, 0.30) == 0);
  assert(controller_mapping_survey_runtime_point_safe(
             &cspace_context, 1.95, 0.0, 0, 0.30) == 0);
  assert(controller_mapping_survey_runtime_segment_safe(
             &cspace_context, -1.0, 0.0, 1.0, 0.0, 0, 0.30) == 0);
  assert(controller_mapping_survey_runtime_segment_safe(
             &cspace_context, -1.0, 1.0, 1.0, 1.0, 0, 0.30) == 1);

  controller_occupancy_grid_free(&grid);
  return 0;
}
