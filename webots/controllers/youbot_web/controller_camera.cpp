#include "controller_camera.h"

#include "controller_app_config.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stddef.h>
#include <vector>

static double clamp_value(double value, double min_value, double max_value) {
  if (value < min_value) return min_value;
  if (value > max_value) return max_value;
  return value;
}

ControllerCameraAnalysisConfig controller_camera_default_config(int width, int height) {
  return ControllerCameraAnalysisConfig{
      width,
      height,
      0.14,
      0.86,
      0.18,
      0.82,
      4,
      0.025,
  };
}

void controller_camera_observation_reset(ControllerCameraObservation *observation) {
  if (!observation) return;
  *observation = ControllerCameraObservation{
      .min_hit_x = -1,
      .max_hit_x = -1,
      .min_hit_y = -1,
      .max_hit_y = -1,
  };
}

void controller_camera_analyze(
    const ControllerCameraAnalysisConfig *config,
    ControllerCameraPixelReader read_pixel,
    void *pixel_context,
    ControllerCameraObservation *observation) {
  if (!observation) return;
  controller_camera_observation_reset(observation);
  if (!config || !read_pixel || config->width <= 0 || config->height <= 0 ||
      config->sample_step <= 0 || config->crop_x_min < 0.0 ||
      config->crop_x_max > 1.0 || config->crop_x_min >= config->crop_x_max ||
      config->crop_y_min < 0.0 || config->crop_y_max > 1.0 ||
      config->crop_y_min >= config->crop_y_max) {
    return;
  }

  const int x0 = (int)(config->width * config->crop_x_min);
  const int x1 = (int)(config->width * config->crop_x_max);
  const int y0 = (int)(config->height * config->crop_y_min);
  const int y1 = (int)(config->height * config->crop_y_max);
  const double center_x = config->width * 0.5;
  const double half_width = fmax(config->width * 0.5, 1.0);
  const double center_y = config->height * 0.5;
  const double focal_px = half_width / tan(0.5 * CAMERA_DEFAULT_FOV_RAD);

  // Estimate dominant background color across sampled grid without color-specific priors.
  struct BgSample {
    int r;
    int g;
    int b;
  };
  std::vector<BgSample> samples;
  for (int y = y0; y < y1; y += config->sample_step) {
    for (int x = x0; x < x1; x += config->sample_step) {
      const ControllerCameraPixel pixel = read_pixel(pixel_context, x, y);
      samples.push_back(BgSample{pixel.red, pixel.green, pixel.blue});
    }
  }
  if (samples.empty()) return;

  BgSample bg = samples[0];
  int best_support = -1;
  const size_t step_anchor = std::max<size_t>(1, samples.size() / 48);
  for (size_t i = 0; i < samples.size(); i += step_anchor) {
    int support = 0;
    for (size_t j = 0; j < samples.size(); j += step_anchor) {
      const int diff = std::abs(samples[i].r - samples[j].r) +
                       std::abs(samples[i].g - samples[j].g) +
                       std::abs(samples[i].b - samples[j].b);
      if (diff <= 36) ++support;
    }
    if (support > best_support) {
      best_support = support;
      bg = samples[i];
    }
  }

  const double bg_sum = std::max(1.0, (double)(bg.r + bg.g + bg.b));
  const double bg_rn = (double)bg.r / bg_sum;
  const double bg_gn = (double)bg.g / bg_sum;
  const double bg_bn = (double)bg.b / bg_sum;

  double weighted_offset_sum = 0.0;
  double weight_sum = 0.0;

  for (int y = y0; y < y1; y += config->sample_step) {
    const double y_weight =
        0.65 + 0.70 * ((double)(y - y0) / fmax((double)(y1 - y0), 1.0));
    for (int x = x0; x < x1; x += config->sample_step) {
      const ControllerCameraPixel pixel = read_pixel(pixel_context, x, y);
      const int l1_diff = std::abs(pixel.red - bg.r) +
                          std::abs(pixel.green - bg.g) +
                          std::abs(pixel.blue - bg.b);
      const double p_sum = std::max(1.0, (double)(pixel.red + pixel.green + pixel.blue));
      const double chrom_diff =
          fabs(((double)pixel.red / p_sum) - bg_rn) +
          fabs(((double)pixel.green / p_sum) - bg_gn) +
          fabs(((double)pixel.blue / p_sum) - bg_bn);
      const int is_foreground = (l1_diff > 45 || chrom_diff > 0.16) ? 1 : 0;

      observation->samples += 1;
      if (!is_foreground) continue;

      observation->hits += 1;
      weighted_offset_sum += ((double)x - center_x) / half_width * y_weight;
      weight_sum += y_weight;
      if (observation->min_hit_x < 0 || x < observation->min_hit_x) observation->min_hit_x = x;
      if (observation->max_hit_x < 0 || x > observation->max_hit_x) observation->max_hit_x = x;
      if (observation->min_hit_y < 0 || y < observation->min_hit_y) observation->min_hit_y = y;
      if (observation->max_hit_y < 0 || y > observation->max_hit_y) observation->max_hit_y = y;
    }
  }

  if (observation->samples <= 0 || weight_sum <= 1e-9) return;

  observation->score = (double)observation->hits / (double)observation->samples;
  if (observation->score < config->min_obstacle_score) return;

  observation->visible = 1;
  observation->center_offset = clamp_value(weighted_offset_sum / weight_sum, -1.0, 1.0);

  if ((double)observation->max_hit_y > center_y + 1.0) {
    const double ray_depression =
        atan2((double)observation->max_hit_y - center_y, focal_px);
    observation->fallback_range_m = clamp_value(
        CAMERA_HEIGHT_ABOVE_FLOOR_M / tan(ray_depression),
        0.14,
        4.50);
  } else {
    observation->fallback_range_m = CAMERA_RANGE_FALLBACK_M;
  }
}

ControllerCameraObstacleHint controller_camera_observation_hint(
    const ControllerCameraObservation *observation,
    double effective_fov) {
  ControllerCameraObstacleHint hint = {0};
  if (!observation) return hint;

  hint.score = observation->score;
  if (!observation->visible) return hint;

  hint.visible = 1;
  hint.center_offset = observation->center_offset;
  hint.angle =
      hint.center_offset * (effective_fov > 1e-6 ? effective_fov : CAMERA_DEFAULT_FOV_RAD) * 0.5;
  hint.confidence_boost =
      2 + (int)(hint.score * 14.0) +
      (observation->max_hit_x - observation->min_hit_x > 18 ? 2 : 0);
  return hint;
}
