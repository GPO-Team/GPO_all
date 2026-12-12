#include "controller_webots_camera_perception.h"

#include "controller_app_config.h"

#include <assert.h>
#include <cmath>
#include <stdio.h>
#include <string.h>

static void fill_bgra_rect(
    unsigned char *bgra,
    int width,
    int height,
    int x0,
    int y0,
    int x1,
    int y1,
    unsigned char r,
    unsigned char g,
    unsigned char b) {
  for (int y = y0; y <= y1; ++y) {
    if (y < 0 || y >= height) continue;
    for (int x = x0; x <= x1; ++x) {
      if (x < 0 || x >= width) continue;
      const int idx = (y * width + x) * 4;
      bgra[idx + 0] = b;
      bgra[idx + 1] = g;
      bgra[idx + 2] = r;
      bgra[idx + 3] = 255;
    }
  }
}

static void check_recorded_empty_floor(void) {
  FILE *file = fopen("fixtures/empty-floor.ppm", "rb");
  assert(file);
  char magic[3];
  int width, height, maximum;
  assert(fscanf(file, "%2s %d %d %d", magic, &width, &height, &maximum) == 4);
  assert(strcmp(magic, "P6") == 0 && width == 320 && height == 180 && maximum == 255);
  fgetc(file);
  static unsigned char rgb[320 * 180 * 3];
  static unsigned char bgra[320 * 180 * 4];
  assert(fread(rgb, 1, sizeof(rgb), file) == sizeof(rgb));
  fclose(file);
  for (int i = 0; i < 320 * 180; ++i) {
    bgra[i * 4] = rgb[i * 3 + 2];
    bgra[i * 4 + 1] = rgb[i * 3 + 1];
    bgra[i * 4 + 2] = rgb[i * 3];
    bgra[i * 4 + 3] = 255;
  }
  ControllerWebotsCameraPerception perception{};
  controller_webots_camera_perception_analyze(bgra, 320, 180, 1.2, .025, &perception);
  float clear[101];
  for (auto &range : clear) range = INFINITY;
  assert(!controller_webots_camera_perception_fuse_lidar(
      &perception, clear, 101, 1.2, .20, .12, 4.5, 0, 0, 0, 0, 0, 1));
  assert(!perception.visible);
  assert(!perception.obstacle_lidar_confirmed);
}

static void check_closer_lidar_obstacle(void) {
  ControllerWebotsCameraPerception perception{};
  perception.object_count = 1;
  auto &object = perception.objects[0];
  object.min_x = 110;
  object.max_x = 210;
  object.min_y = 40;
  object.max_y = 160;
  object.pixel_count = 2000;
  object.visual_range_m = 2.0;
  object.range_m = 2.0;
  object.half_angle_width = .20;

  float obstacle[101];
  for (auto &range : obstacle) range = .80f;
  assert(controller_webots_camera_perception_fuse_lidar(
      &perception, obstacle, 101, 1.2, .20, .12, 4.5, 0, 0, 0, 0, 0, 1));
  assert(object.occluded_by_lidar);
  assert(!object.lidar_confirmed);
  assert(fabs(object.range_m - 2.0) < 1e-6);
  assert(perception.visible && perception.obstacle_lidar_confirmed);
  assert(fabs(perception.fallback_range_m - .8) < 1e-6);
}

static void check_fragmented_cabinet_and_separate_box(void) {
  static unsigned char bgra[320 * 180 * 4];
  fill_bgra_rect(bgra, 320, 180, 0, 0, 319, 89, 200, 215, 230);    // sky
  fill_bgra_rect(bgra, 320, 180, 0, 90, 319, 179, 175, 175, 175);  // floor

  // Construct a fragmented cabinet at center-left with >8 distinct colored/shadowed parts
  // separated by 4px-6px horizontal/vertical gaps (< 0.16 m at range ~1.7 m).
  // Left upright leg (touches floor at y=144)
  fill_bgra_rect(bgra, 320, 180, 90, 32, 102, 144, 110, 75, 45);
  // Right upright leg (touches floor at y=144)
  fill_bgra_rect(bgra, 320, 180, 172, 32, 184, 144, 110, 75, 45);
  // Top shelf split into 3 multi-color boards with small 4px gaps
  fill_bgra_rect(bgra, 320, 180, 106, 34, 126, 44, 140, 100, 60);
  fill_bgra_rect(bgra, 320, 180, 130, 34, 148, 44, 90, 55, 30);
  fill_bgra_rect(bgra, 320, 180, 152, 34, 168, 44, 150, 115, 70);
  // Middle shelf fragments above horizon (y=58..68)
  fill_bgra_rect(bgra, 320, 180, 106, 58, 134, 68, 55, 40, 30);
  fill_bgra_rect(bgra, 320, 180, 138, 58, 168, 68, 60, 45, 35);
  // Lower shelf fragments crossing horizon/below floor (y=114..128)
  fill_bgra_rect(bgra, 320, 180, 106, 114, 134, 128, 125, 85, 50);
  fill_bgra_rect(bgra, 320, 180, 138, 114, 168, 128, 45, 45, 50);
  // Extra center vertical divider + bottom plinth connecting shelves to floor (y=72..144)
  fill_bgra_rect(bgra, 320, 180, 132, 72, 142, 144, 105, 70, 40);

  ControllerWebotsCameraPerception perception{};
  assert(controller_webots_camera_perception_analyze(
      bgra, 320, 180, CAMERA_DEFAULT_FOV_RAD, 0.025, &perception) == 0);
  assert(perception.object_count == 1);
  const ControllerWebotsDetectedObject &cab = perception.objects[0];
  assert(cab.min_x <= 92 && cab.max_x >= 182);
  assert(cab.min_y <= 34 && cab.max_y >= 142);
  assert(cab.half_angle_width > 0.14);
  assert(cab.visual_range_m > 1.35 && cab.visual_range_m < 2.10);

  // Add a separate low blue box far to the right (x=250..278, y=132..152), gap > 0.35 m.
  fill_bgra_rect(bgra, 320, 180, 250, 132, 278, 152, 40, 80, 210);
  ControllerWebotsCameraPerception two_objs{};
  assert(controller_webots_camera_perception_analyze(
      bgra, 320, 180, CAMERA_DEFAULT_FOV_RAD, 0.025, &two_objs) == 0);
  assert(two_objs.object_count == 2);

  // LiDAR misses the low blue box (clear rays), confirms the tall cabinet at ~1.7m.
  float lidar[101];
  for (int i = 0; i < 101; ++i) {
    const double angle = -0.5 * 1.2 + ((double)i / 100.0) * 1.2;
    lidar[i] = (angle <= -0.02 && angle >= -0.35) ? 1.70f : 4.0f;
  }
  assert(controller_webots_camera_perception_fuse_lidar(
      &two_objs, lidar, 101, 1.2, 0.20, 0.12, 3.0, 0.285, 0.0, 0.0, 0.0, 0.0, 2.0));

  int confirmed_cabinet = 0;
  int low_box_unoccluded = 0;
  for (int i = 0; i < two_objs.object_count; ++i) {
    const ControllerWebotsDetectedObject &o = two_objs.objects[i];
    if (o.lidar_confirmed && !o.occluded_by_lidar && o.half_angle_width > 0.14) {
      confirmed_cabinet = 1;
    }
    if (!o.lidar_confirmed && !o.occluded_by_lidar && o.low_profile_confirmed) {
      low_box_unoccluded = 1;
    }
  }
  assert(confirmed_cabinet);
  assert(low_box_unoccluded);
}

static void check_camera_tilt_ipm(void) {
  static unsigned char bgra[320 * 180 * 4];
  fill_bgra_rect(bgra, 320, 180, 0, 0, 319, 89, 200, 215, 230);
  fill_bgra_rect(bgra, 320, 180, 0, 90, 319, 179, 175, 175, 175);
  fill_bgra_rect(bgra, 320, 180, 145, 120, 175, 150, 35, 90, 200);

  ControllerWebotsCameraPerception level{};
  assert(controller_webots_camera_perception_analyze(
      bgra, 320, 180, CAMERA_DEFAULT_FOV_RAD, 0.025, &level) == 0);
  assert(level.object_count == 1);

  // Camera pitched down by 0.15 rad: pixel row 150 maps significantly closer on floor.
  ControllerWebotsCameraPerception pitched{};
  const double th = -0.15;
  pitched.camera.position[2] = CAMERA_HEIGHT_ABOVE_FLOOR_M;
  pitched.camera.orientation[0] = cos(th);
  pitched.camera.orientation[2] = -sin(th);
  pitched.camera.orientation[4] = 1.0;
  pitched.camera.orientation[6] = sin(th);
  pitched.camera.orientation[8] = cos(th);
  assert(controller_webots_camera_perception_analyze(
      bgra, 320, 180, CAMERA_DEFAULT_FOV_RAD, 0.025, &pitched) == 0);
  assert(pitched.object_count == 1);
  assert(pitched.objects[0].visual_range_m < level.objects[0].visual_range_m - 0.30);
}

static void check_box_association(void) {
  ControllerWebotsCameraPerception frame{};
  frame.camera = {.width = 320, .height = 180, .focal_px = 280,
                  .position = {0, 0, .327},
                  .orientation = {1, 0, 0, 0, 1, 0, 0, 0, 1}};
  frame.object_count = 1;
  auto &detection = frame.objects[0];
  detection.min_x = 155;
  detection.max_x = 165;
  detection.min_y = 146;
  detection.max_y = 167;
  detection.low_profile_confirmed = 1;
  detection.world_x = 1.2;
  const double orientation[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  const double size[3] = {.03, .03, .08};
  const double visible[3] = {1.2, 0, .04};
  const double beside_detection[3] = {1.2, .08, .04};
  const double behind_detection[3] = {1.36, 0, .04};
  assert(controller_webots_camera_count_box_matches(&frame, visible, orientation, size) == 1);
  assert(controller_webots_camera_count_box_matches(&frame, beside_detection, orientation, size) == 0);
  assert(controller_webots_camera_count_box_matches(&frame, behind_detection, orientation, size) == 0);

  detection.min_x = 0;
  detection.max_x = 10;
  detection.world_z = .64;
  const double clipped[3] = {1.2, .68, .04};
  assert(controller_webots_camera_count_box_matches(&frame, clipped, orientation, size) == 0);

  detection.min_x = 155;
  detection.max_x = 165;
  detection.world_z = 0;
  frame.objects[1] = detection;
  frame.object_count = 2;
  assert(controller_webots_camera_count_box_matches(&frame, visible, orientation, size) == 2);
}

static void check_distant_unconfirmed_patch_and_reset(void) {
  ControllerWebotsCameraPerception perception{};
  perception.visible = 1;
  perception.score = 0.94;
  perception.center_offset = 0.1;
  perception.angle = 0.05;
  perception.fallback_range_m = 3.0;
  perception.detection_count = 2158;
  strcpy(perception.obstacle_label, "obstacle");
  perception.object_count = 1;
  auto &patch = perception.objects[0];
  patch.min_x = 10;
  patch.max_x = 260;
  patch.min_y = 92;
  patch.max_y = 118;
  patch.pixel_count = 2158;
  patch.visual_range_m = 3.0;
  patch.range_m = 3.0;
  patch.confidence = 0.94;
  patch.score = 0.94;

  float clear[101];
  for (auto &range : clear) range = INFINITY;
  assert(!controller_webots_camera_perception_fuse_lidar(
      &perception, clear, 101, 1.2, 0.20, 0.12, 3.0, 0.285, 0.0, 0.0, 0.0, 0.0, 1.0));
  assert(!perception.visible);
  assert(perception.score == 0.0);
  assert(perception.detection_count == 0);
  assert(perception.center_offset == 0.0);
  assert(perception.angle == 0.0);
  assert(perception.fallback_range_m == 0.0);
  assert(perception.obstacle_label[0] == '\0');
}

int main(void) {
  check_recorded_empty_floor();
  check_closer_lidar_obstacle();
  check_fragmented_cabinet_and_separate_box();
  check_camera_tilt_ipm();
  check_box_association();
  check_distant_unconfirmed_patch_and_reset();
  return 0;
}
