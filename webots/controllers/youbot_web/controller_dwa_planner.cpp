#include "controller_dwa_planner.h"

#include "controller_app_config.h"
#include "controller_math.h"
#include "controller_zone_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace {
struct WorldPoint {
  double x;
  double z;
};

double dist_point_to_segment(
    double px, double pz, double ax, double az, double bx, double bz) {
  const double abx = bx - ax;
  const double abz = bz - az;
  const double len_sq = abx * abx + abz * abz;
  if (len_sq <= 1e-9) return hypot(px - ax, pz - az);
  double t = ((px - ax) * abx + (pz - az) * abz) / len_sq;
  t = clamp_value(t, 0.0, 1.0);
  return hypot(px - (ax + abx * t), pz - (az + abz * t));
}

double rect_footprint_sdf(
    double px,
    double pz,
    double pheading,
    double ox,
    double oz,
    double half_length,
    double half_width) {
  const double dx = ox - px;
  const double dz = oz - pz;
  const double c = cos(pheading);
  const double s = sin(pheading);
  const double bx = c * dx + s * dz;
  const double bz = -s * dx + c * dz;
  const double qx = fabs(bx) - half_length;
  const double qz = fabs(bz) - half_width;
  if (qx <= 0.0 && qz <= 0.0) {
    return std::max(qx, qz);
  }
  return hypot(fmax(qx, 0.0), fmax(qz, 0.0));
}

double smooth_grid_distance(
    const ControllerOccupancyGrid *grid, double wx, double wz) {
  if (!grid || !controller_occupancy_grid_is_ready(grid) || !grid->distance_m) return 2.50;
  ControllerOccupancyGrid *mutable_grid = const_cast<ControllerOccupancyGrid *>(grid);
  controller_occupancy_grid_update_edt(mutable_grid);

  const double cell = grid->config.cell_size;
  const double fx = ((wx - grid->origin_x) / cell) - 0.5;
  const double fy = ((wz - grid->origin_y) / cell) - 0.5;
  const int x0 = (int)clamp_value(floor(fx), 0.0, (double)(grid->width - 1));
  const int y0 = (int)clamp_value(floor(fy), 0.0, (double)(grid->height - 1));
  const int x1 = std::min(x0 + 1, grid->width - 1);
  const int y1 = std::min(y0 + 1, grid->height - 1);
  const double tx = clamp_value(fx - (double)x0, 0.0, 1.0);
  const double ty = clamp_value(fy - (double)y0, 0.0, 1.0);

  const double d00 = grid->distance_m[y0 * grid->width + x0];
  const double d10 = grid->distance_m[y0 * grid->width + x1];
  const double d01 = grid->distance_m[y1 * grid->width + x0];
  const double d11 = grid->distance_m[y1 * grid->width + x1];
  const double top = d00 * (1.0 - tx) + d10 * tx;
  const double bot = d01 * (1.0 - tx) + d11 * tx;
  return top * (1.0 - ty) + bot * ty;
}

double rect_grid_clearance(
    const ControllerOccupancyGrid *grid,
    double px,
    double pz,
    double pheading) {
  if (!grid || !controller_occupancy_grid_is_ready(grid)) return 2.50;
  double clear = 2.50;
  const double c = cos(pheading);
  const double s = sin(pheading);

  // Smooth EDT clearance over 3 inscribed circles (radius 0.20 m)
  static const double kCircleLx[3] = {-0.14, 0.0, 0.14};
  for (int i = 0; i < 3; ++i) {
    const double cx = px + c * kCircleLx[i];
    const double cz = pz + s * kCircleLx[i];
    const double circle_clear = smooth_grid_distance(grid, cx, cz) - ROBOT_HALF_WIDTH_M;
    if (circle_clear < clear) clear = circle_clear;
  }

  // Also check 4 exact rectangular corners (0.60 x 0.40 m) against wall collision
  static const double kCornerLx[4] = {
      ROBOT_HALF_LENGTH_M, ROBOT_HALF_LENGTH_M, -ROBOT_HALF_LENGTH_M, -ROBOT_HALF_LENGTH_M};
  static const double kCornerLy[4] = {
      ROBOT_HALF_WIDTH_M, -ROBOT_HALF_WIDTH_M, ROBOT_HALF_WIDTH_M, -ROBOT_HALF_WIDTH_M};
  for (int k = 0; k < 4; ++k) {
    const double wx = px + c * kCornerLx[k] - s * kCornerLy[k];
    const double wz = pz + s * kCornerLx[k] + c * kCornerLy[k];
    const double corner_d = smooth_grid_distance(grid, wx, wz);
    if (corner_d < clear) clear = corner_d;
  }
  return clear;
}

double zones_pose_clearance(
    const ZoneData *zones,
    int room_zone_index,
    double px,
    double pz,
    double pheading,
    double zone_clearance_m) {
  if (!zones || zones->count <= 0) return 2.50;
  const double c = cos(pheading);
  const double s = sin(pheading);
  static const double kSampleX[5] = {0.0, ROBOT_HALF_LENGTH_M, ROBOT_HALF_LENGTH_M,
                                     -ROBOT_HALF_LENGTH_M, -ROBOT_HALF_LENGTH_M};
  static const double kSampleY[5] = {0.0, ROBOT_HALF_WIDTH_M, -ROBOT_HALF_WIDTH_M,
                                     ROBOT_HALF_WIDTH_M, -ROBOT_HALF_WIDTH_M};

  double min_clear = 2.50;
  for (int k = 0; k < 5; ++k) {
    const double wx = px + c * kSampleX[k] - s * kSampleY[k];
    const double wz = pz + s * kSampleX[k] + c * kSampleY[k];
    const double check_rad = (k == 0) ? zone_clearance_m : 0.04;
    if (room_zone_index >= 0 && room_zone_index < zones->count) {
      const LimitZone *room = &zones->zones[room_zone_index];
      if (!controller_zone_geometry_point_in(wx, wz, room) ||
          controller_zone_geometry_point_near_boundary(wx, wz, room, check_rad * 0.72)) {
        return -0.20;
      }
    }
    for (int zi = 0; zi < zones->count; ++zi) {
      if (zi == room_zone_index) continue;
      if (controller_zone_geometry_point_near(wx, wz, &zones->zones[zi], check_rad)) {
        return -0.20;
      }
    }
  }
  return min_clear;
}
}  // namespace

ControllerDwaConfig controller_dwa_default_config(void) {
  return ControllerDwaConfig{
      0.016,
      0.90,
      9,
      2.5,
      6.5,
      0.14,
      0.02,
      ZONE_CLEARANCE,
      LIDAR_MAX_TRACE_RANGE,
      36,
      24,
      WHEEL_RADIUS,
      WHEEL_BASE_LONGITUDINAL + WHEEL_BASE_LATERAL,
      MAX_WHEEL_SPEED_RAD_S,
  };
}

void controller_dwa_state_reset(ControllerDwaState *state) {
  if (!state) return;
  std::memset(state, 0, sizeof(*state));
}

void controller_dwa_planner_step(
    ControllerDwaState *state,
    const ControllerDwaInput *input,
    const ControllerDwaConfig *config,
    ControllerDwaOutput *output) {
  if (!input || !output) return;
  std::memset(output, 0, sizeof(*output));

  ControllerDwaState local_state = {};
  ControllerDwaState *st = state ? state : &local_state;
  const ControllerDwaConfig cfg = config ? *config : controller_dwa_default_config();

  // Explicit motion progress tracking (replaces global static jam counter)
  if (st->has_last_pose && st->reverse_steps_remaining <= 0) {
    const double moved = hypot(input->x - st->last_pose_x, input->z - st->last_pose_z);
    const double turned = fabs(wrap_angle(input->heading - st->last_pose_heading));
    const int commanding =
        fabs(st->last_linear_speed) > 0.03 || fabs(st->last_angular_speed) > 0.12;
    if (commanding && moved < 0.0018 && turned < 0.004) {
      ++st->no_progress_steps;
    } else if (moved > 0.004 || turned > 0.012) {
      st->no_progress_steps = 0;
    }
  }
  st->last_pose_x = input->x;
  st->last_pose_z = input->z;
  st->last_pose_heading = input->heading;
  st->has_last_pose = 1;

  if (st->commit_hold_steps > 0) --st->commit_hold_steps;
  if (st->reverse_steps_remaining > 0) --st->reverse_steps_remaining;

  const double wheel_radius = cfg.wheel_radius > 1e-6 ? cfg.wheel_radius : WHEEL_RADIUS;
  const double wheel_coupling =
      cfg.wheel_coupling > 1e-6
          ? cfg.wheel_coupling
          : (WHEEL_BASE_LONGITUDINAL + WHEEL_BASE_LATERAL);
  const double max_wheel_rad_s =
      cfg.max_wheel_speed_rad_s > 1e-6
          ? cfg.max_wheel_speed_rad_s
          : MAX_WHEEL_SPEED_RAD_S;
  const double v_wheel_cap = max_wheel_rad_s * wheel_radius;
  const double w_wheel_cap = v_wheel_cap / wheel_coupling;

  auto wheel_speed_for = [&](double v, double w) -> double {
    return (fabs(v) + wheel_coupling * fabs(w)) / wheel_radius;
  };
  auto is_wheel_feasible = [&](double v, double w) -> bool {
    return wheel_speed_for(v, w) <= max_wheel_rad_s;
  };

  const double max_v = fmin(fmax(0.05, input->max_linear_speed), v_wheel_cap);
  const double max_w = fmin(fmax(0.30, input->max_angular_speed), w_wheel_cap);

  const double goal_dx = input->target_x - input->x;
  const double goal_dz = input->target_z - input->z;
  const double d_target = hypot(goal_dx, goal_dz);
  const double goal_ux = d_target > 1e-6 ? (goal_dx / d_target) : cos(input->heading);
  const double goal_uz = d_target > 1e-6 ? (goal_dz / d_target) : sin(input->heading);

  const double sub_dx = input->subgoal_x - input->x;
  const double sub_dz = input->subgoal_z - input->z;
  const double d_subgoal = hypot(sub_dx, sub_dz);
  const double heading_err_subgoal =
      d_subgoal > 1e-4 ? wrap_angle(atan2(sub_dz, sub_dx) - input->heading) : 0.0;

  // Convert current LiDAR scan into world obstacle points, masking hits strictly behind target.
  std::vector<WorldPoint> lidar_pts;
  int lidar_obstacle_before_target = 0;
  if (input->lidar_ranges && input->lidar_resolution > 1 && input->lidar_fov > 1e-6) {
    const double ox = input->x + cos(input->heading) * input->lidar_local_x -
                      sin(input->heading) * input->lidar_local_y;
    const double oz = input->z + sin(input->heading) * input->lidar_local_x +
                      cos(input->heading) * input->lidar_local_y;
    const int step_beam = input->lidar_resolution > 240 ? 2 : 1;
    lidar_pts.reserve((size_t)(input->lidar_resolution / step_beam + 1));

    for (int i = 0; i < input->lidar_resolution; i += step_beam) {
      const double r = (double)input->lidar_ranges[i];
      if (!controller_math_is_finite(r) || r < 0.03 || r >= cfg.lidar_max_range_m - 0.03) {
        continue;
      }
      const double alpha = (double)i / (double)(input->lidar_resolution - 1);
      const double beam = -0.5 * input->lidar_fov + alpha * input->lidar_fov;
      const double w_ang = input->heading - beam;
      const double px = ox + cos(w_ang) * r;
      const double pz = oz + sin(w_ang) * r;

      const double along_goal = (px - input->x) * goal_ux + (pz - input->z) * goal_uz;
      const double lat_goal = fabs(-(px - input->x) * goal_uz + (pz - input->z) * goal_ux);

      // Ignore obstacles strictly behind the goal along the direct approach ray
      if (input->is_final_waypoint && d_target > 0.02 && along_goal > d_target + 0.02) {
        continue;
      }
      if (input->ignore_obstacle_radius > 0.0 &&
          hypot(px - input->ignore_obstacle_x, pz - input->ignore_obstacle_z) <=
              input->ignore_obstacle_radius) {
        continue;
      }
      if (along_goal > -0.10 && along_goal <= d_target + 0.02 &&
          lat_goal <= ROBOT_HALF_WIDTH_M + 0.08) {
        lidar_obstacle_before_target = 1;
      }
      lidar_pts.push_back(WorldPoint{px, pz});
    }
  }

  // Determine whether the straight corridor to target is free of obstacles before target
  int corridor_clear_to_target =
      !input->detour_active &&
      !lidar_obstacle_before_target &&
      hypot(input->subgoal_x - input->target_x, input->subgoal_z - input->target_z) < 0.08;
  if (corridor_clear_to_target && input->grid && controller_occupancy_grid_is_ready(input->grid)) {
    const double check_len = fmax(0.0, d_target - 0.02);
    const int seg_steps = std::max(1, (int)ceil(check_len / 0.06));
    for (int s = 0; s <= seg_steps; ++s) {
      const double dist_along = (seg_steps > 0) ? (check_len * (double)s / (double)seg_steps) : 0.0;
      const double sx = input->x + goal_ux * dist_along;
      const double sz = input->z + goal_uz * dist_along;
      if (input->ignore_obstacle_radius > 0.0 &&
          hypot(sx - input->ignore_obstacle_x, sz - input->ignore_obstacle_z) <=
              input->ignore_obstacle_radius + ROBOT_HALF_WIDTH_M) {
        continue;
      }
      if (controller_occupancy_grid_distance_at(input->grid, sx, sz) < ROBOT_HALF_WIDTH_M + 0.01) {
        corridor_clear_to_target = 0;
        break;
      }
    }
  }
  output->target_corridor_clear_ahead = corridor_clear_to_target;

  // Update avoidance bypass side hysteresis state (invariant to chassis heading during detour)
  const double detour_cross = goal_dx * sub_dz - goal_dz * sub_dx;
  const double bypass_side =
      (input->detour_active && fabs(detour_cross) > 1e-4)
          ? (detour_cross >= 0.0 ? 1.0 : -1.0)
          : (heading_err_subgoal >= 0.0 ? 1.0 : -1.0);

  if (corridor_clear_to_target && fabs(heading_err_subgoal) < 0.65) {
    st->avoidance_active = 0;
    st->committed_turn_sign = 0.0;
    st->commit_hold_steps = 0;
  } else if (input->detour_active || lidar_obstacle_before_target) {
    st->avoidance_active = 1;
    if (fabs(st->committed_turn_sign) < 0.5) {
      st->committed_turn_sign = bypass_side;
      st->commit_hold_steps = cfg.commit_hold_steps;
    } else if (input->detour_active && fabs(detour_cross) > 0.15 &&
               bypass_side != st->committed_turn_sign && st->commit_hold_steps <= 0) {
      // Allow deliberate Theta* bypass-side switch only if the whole geometric route switched sides
      st->committed_turn_sign = bypass_side;
      st->commit_hold_steps = cfg.commit_hold_steps;
    }
  }

  // Goal deceleration speed limit for clean approach without overshoot
  double v_goal_cap = max_v;
  if (input->is_final_waypoint) {
    v_goal_cap = clamp_value(sqrt(2.0 * 0.60 * fmax(d_target, 0.01)), 0.06, max_v);
  }
  const double dv_step = cfg.max_linear_accel * fmax(cfg.control_dt_s, 0.016);
  const double dw_step = cfg.max_angular_accel * fmax(cfg.control_dt_s, 0.016);

  // Build candidate linear and angular velocity sets within dynamic window
  std::vector<double> v_samples;
  v_samples.push_back(0.0);
  const double v_win_lo = clamp_value(st->last_linear_speed - dv_step * 2.0, 0.0, v_goal_cap);
  const double v_win_hi = clamp_value(
      fmax(st->last_linear_speed + dv_step * 3.0, fmin(0.18, v_goal_cap)),
      0.0,
      v_goal_cap);
  const int v_count = 6;
  for (int i = 0; i <= v_count; ++i) {
    const double v = v_win_lo + (v_win_hi - v_win_lo) * ((double)i / (double)v_count);
    if (v > 0.01) v_samples.push_back(v);
  }
  v_samples.push_back(v_goal_cap);

  std::vector<double> w_samples;
  w_samples.push_back(0.0);
  const double target_w = clamp_value(2.8 * heading_err_subgoal, -max_w, max_w);
  w_samples.push_back(target_w);
  const double w_win_lo = clamp_value(
      fmin(st->last_angular_speed - dw_step * 3.0, -0.6 * max_w), -max_w, max_w);
  const double w_win_hi = clamp_value(
      fmax(st->last_angular_speed + dw_step * 3.0, 0.6 * max_w), -max_w, max_w);
  const int w_count = 16;
  for (int i = 0; i <= w_count; ++i) {
    w_samples.push_back(w_win_lo + (w_win_hi - w_win_lo) * ((double)i / (double)w_count));
  }
  w_samples.push_back(-max_w);
  w_samples.push_back(max_w);

  const double d_mline_now = dist_point_to_segment(
      input->x,
      input->z,
      input->segment_start_x,
      input->segment_start_z,
      input->target_x,
      input->target_z);

  double initial_edt = 2.50;
  if (input->grid && controller_occupancy_grid_is_ready(input->grid)) {
    initial_edt = (corridor_clear_to_target && input->is_final_waypoint)
                      ? controller_occupancy_grid_pose_clearance(
                            input->grid, input->x, input->z, input->heading, 0.0)
                      : rect_grid_clearance(input->grid, input->x, input->z, input->heading);
  }
  double initial_lidar = 2.50;
  for (const WorldPoint &pt : lidar_pts) {
    const double d_pt = rect_footprint_sdf(
        input->x, input->z, input->heading, pt.x, pt.z, ROBOT_HALF_LENGTH_M, ROBOT_HALF_WIDTH_M);
    if (d_pt < initial_lidar) initial_lidar = d_pt;
  }
  const double initial_zone = zones_pose_clearance(
      input->zones, input->room_zone_index, input->x, input->z, input->heading, cfg.zone_clearance_m);
  const double initial_clear = fmin(initial_edt, fmin(initial_lidar, initial_zone));
  const int pinching_rescue = initial_clear < cfg.footprint_margin_m;

  auto evaluate_candidate = [&](double v, double w, double *out_score, double *out_min_clear) -> int {
    double px = input->x;
    double pz = input->z;
    double ph = input->heading;
    double min_clear = 2.50;
    double end_clear = initial_clear;
    const double dt_sim = cfg.horizon_s / (double)std::max(1, cfg.rollout_steps);
    const int N = std::max(1, cfg.rollout_steps);
    double traveled_along_goal = 0.0;
    double closest_subgoal_dist = hypot(input->subgoal_x - px, input->subgoal_z - pz);
    double best_subgoal_heading_err = fabs(heading_err_subgoal);
    const double step_floor =
        pinching_rescue ? (initial_clear - 0.045) : cfg.footprint_margin_m;
    if (pinching_rescue && fabs(v) < 0.01 && fabs(w) < 0.05) {
      return 0;
    }

    for (int k = 1; k <= N; ++k) {
      px += v * cos(ph) * dt_sim;
      pz += v * sin(ph) * dt_sim;
      ph = wrap_angle(ph + w * dt_sim);

      const double d_sub_step = hypot(input->subgoal_x - px, input->subgoal_z - pz);
      if (d_sub_step < closest_subgoal_dist) {
        closest_subgoal_dist = d_sub_step;
        if (d_sub_step > 0.04) {
          best_subgoal_heading_err =
              fabs(wrap_angle(atan2(input->subgoal_z - pz, input->subgoal_x - px) - ph));
        } else {
          best_subgoal_heading_err = 0.0;
        }
      }

      traveled_along_goal = (px - input->x) * goal_ux + (pz - input->z) * goal_uz;
      // Clip rollout at target distance so obstacles BEHIND target do not cause detours
      if (input->is_final_waypoint && d_target > 0.02 &&
          traveled_along_goal > d_target + 0.01 && v >= 0.0) {
        break;
      }

      double c_edt = 2.50;
      if (input->grid && controller_occupancy_grid_is_ready(input->grid)) {
        if (corridor_clear_to_target && input->is_final_waypoint) {
          // Only forbid actual body overlap up to goal when path to goal is clear
          c_edt = controller_occupancy_grid_pose_clearance(input->grid, px, pz, ph, 0.0);
        } else {
          c_edt = rect_grid_clearance(input->grid, px, pz, ph);
        }
      }

      double c_lidar = 2.50;
      for (const WorldPoint &pt : lidar_pts) {
        const double d_pt = rect_footprint_sdf(
            px, pz, ph, pt.x, pt.z, ROBOT_HALF_LENGTH_M, ROBOT_HALF_WIDTH_M);
        if (d_pt < c_lidar) c_lidar = d_pt;
      }

      const double c_zone = zones_pose_clearance(
          input->zones, input->room_zone_index, px, pz, ph, cfg.zone_clearance_m);

      // Ignore EDT obstacles beyond goal when direct corridor to goal is clear
      double step_clear = fmin(c_lidar, c_zone);
      if (!(corridor_clear_to_target && input->is_final_waypoint &&
            traveled_along_goal >= fmax(0.0, d_target - 0.16))) {
        step_clear = fmin(step_clear, c_edt);
      }

      if (step_clear < step_floor) {
        return 0;
      }
      end_clear = step_clear;
      if (step_clear < min_clear) min_clear = step_clear;
    }

    if (pinching_rescue && end_clear < cfg.footprint_margin_m &&
        end_clear < initial_clear + 0.005) {
      return 0;
    }

    // Score trajectory using progress to subgoal without 180-deg overshoot flip
    const double d_sub_end = hypot(input->subgoal_x - px, input->subgoal_z - pz);
    const double end_err =
        d_sub_end > 0.08
            ? fmin(
                  fabs(wrap_angle(atan2(input->subgoal_z - pz, input->subgoal_x - px) - ph)),
                  best_subgoal_heading_err)
            : best_subgoal_heading_err;
    const double heading_score = 1.0 - clamp_value(end_err / PI, 0.0, 1.0);
    const double progress_score =
        d_subgoal > 1e-4
            ? clamp_value((d_subgoal - closest_subgoal_dist) / fmax(v_goal_cap * cfg.horizon_s, 0.05), 0.0, 1.0)
            : 0.0;

    const double vel_score =
        (v >= 0.0)
            ? clamp_value(v / fmax(v_goal_cap, 0.05), 0.0, 1.0)
            : -0.60;

    // Neutralize clearance score when corridor to goal is clear so wall behind goal cannot pull sideways.
    // Otherwise combine hull clearance with forward-ray clearance so unmapped LiDAR walls at ~0.5-1.1m steer early.
    double forward_ray_clear = 1.15;
    if (!corridor_clear_to_target) {
      const double ray_max = fmin(1.15, input->is_final_waypoint ? fmax(d_target, 0.35) : 1.15);
      forward_ray_clear = ray_max;
      const double ux_end = cos(ph);
      const double uz_end = sin(ph);
      for (const WorldPoint &pt : lidar_pts) {
        const double rx_pt = pt.x - px;
        const double rz_pt = pt.z - pz;
        const double along = rx_pt * ux_end + rz_pt * uz_end;
        const double lat = fabs(-rx_pt * uz_end + rz_pt * ux_end);
        if (along > ROBOT_HALF_LENGTH_M - 0.05 && along < ray_max &&
            lat <= ROBOT_HALF_WIDTH_M + 0.06) {
          const double nose_gap = fmax(0.0, along - ROBOT_HALF_LENGTH_M);
          if (nose_gap < forward_ray_clear) forward_ray_clear = nose_gap;
        }
      }
      if (input->grid && controller_occupancy_grid_is_ready(input->grid)) {
        for (double s = ROBOT_HALF_LENGTH_M + 0.06; s <= ray_max; s += 0.12) {
          const double gx_pt = px + ux_end * s;
          const double gz_pt = pz + uz_end * s;
          const double dg = smooth_grid_distance(input->grid, gx_pt, gz_pt);
          if (dg < ROBOT_HALF_WIDTH_M + 0.04) {
            const double nose_gap = fmax(0.0, s - ROBOT_HALF_LENGTH_M);
            if (nose_gap < forward_ray_clear) forward_ray_clear = nose_gap;
            break;
          }
        }
      }
    }
    const double clear_score =
        corridor_clear_to_target
            ? 0.50
            : (0.45 * clamp_value(min_clear / 0.45, 0.0, 1.0) +
               0.55 * clamp_value(forward_ray_clear / 1.15, 0.0, 1.0));

    // M-line return attraction when detouring or cross-track off route
    const double d_mline_end = dist_point_to_segment(
        px, pz, input->segment_start_x, input->segment_start_z, input->target_x, input->target_z);
    const double mline_gain =
        (d_mline_now > 0.06 && !input->detour_active)
            ? clamp_value((d_mline_now - d_mline_end) / 0.25, -0.5, 1.0)
            : 0.0;

    // Avoidance bypass-side hysteresis bonus (when choosing local turn without detour subgoal or aligning bypass)
    double hyst_score = 0.0;
    if (st->avoidance_active && fabs(st->committed_turn_sign) > 0.5 && !input->detour_active) {
      if (w * st->committed_turn_sign >= -0.05) {
        hyst_score = 0.25;
      } else if (fabs(w) > 0.20) {
        hyst_score = -0.35;
      }
    }

    const double smooth_pen =
        0.04 * fabs(v - st->last_linear_speed) +
        0.03 * fabs(w - st->last_angular_speed) / fmax(max_w, 1.0);

    // For large initial heading error (> 1.35 rad), allow in-place spin when forward arcs can't turn fast enough
    const double spin_bonus =
        (fabs(heading_err_subgoal) > 1.35 && fabs(v) < 0.01 &&
         w * heading_err_subgoal > 0.0)
            ? 0.42
            : 0.0;

    const double rescue_bonus =
        pinching_rescue
            ? 2.40 * clamp_value((end_clear - initial_clear) / 0.15, -1.0, 1.5)
            : 0.0;

    *out_score =
        1.30 * heading_score +
        0.70 * progress_score +
        0.35 * vel_score +
        (corridor_clear_to_target && !pinching_rescue ? 0.0 : 0.85 * clear_score) +
        0.35 * mline_gain +
        hyst_score +
        spin_bonus +
        rescue_bonus -
        smooth_pen;
    *out_min_clear = min_clear;
    return 1;
  };

  int found = 0;
  double best_score = -1e18;
  double best_v = 0.0;
  double best_w = 0.0;
  double best_clear = 0.0;

  if (st->no_progress_steps >= cfg.dead_end_jam_steps && st->reverse_steps_remaining <= 0) {
    st->reverse_steps_remaining = 16;
    st->no_progress_steps = 0;
  }

  if (st->reverse_steps_remaining <= 0) {
    auto try_candidate = [&](double v, double w) {
      if (!is_wheel_feasible(v, w)) return;
      double score = 0.0;
      double clr = 0.0;
      if (!evaluate_candidate(v, w, &score, &clr)) return;
      if (!found || score > best_score) {
        found = 1;
        best_score = score;
        best_v = v;
        best_w = w;
        best_clear = clr;
      }
    };

    for (double v : v_samples) {
      for (double w : w_samples) {
        if (is_wheel_feasible(v, w)) {
          try_candidate(v, w);
        } else {
          const double ws = wheel_speed_for(v, w);
          if (ws > max_wheel_rad_s && ws > 1e-9) {
            const double scale = (ws / max_wheel_rad_s) * (1.0 + 1e-12);
            try_candidate(v / scale, w / scale);
          }
          const double v_for_w =
              fmax(0.0, v_wheel_cap * (1.0 - 1e-12) - wheel_coupling * fabs(w));
          if (v > 0.0 && v_for_w > 0.01 && v_for_w <= v_goal_cap) {
            try_candidate(v_for_w, w);
          }
        }
      }
    }
  }

  // Dead-end / blocked forward+spin recovery: evaluate safe collision-checked reverse arcs
  if (!found || st->reverse_steps_remaining > 0) {
    const double rev_speeds[2] = {-fmin(cfg.reverse_speed_mps, max_v), -0.08};
    const double rev_omegas[5] = {0.0, 0.75, -0.75, 1.25, -1.25};
    double rev_best_score = -1e18;
    int rev_found = 0;
    double rev_v = 0.0;
    double rev_w = 0.0;
    double rev_clr = 0.0;

    for (double rv : rev_speeds) {
      for (double rw : rev_omegas) {
        if (!is_wheel_feasible(rv, rw)) continue;
        double px = input->x;
        double pz = input->z;
        double ph = input->heading;
        double min_clr = 2.50;
        double end_clr = initial_clear;
        int safe = 1;
        const double rev_floor =
            pinching_rescue ? (initial_clear - 0.045) : cfg.footprint_margin_m;
        for (int k = 1; k <= 6; ++k) {
          px += rv * cos(ph) * 0.10;
          pz += rv * sin(ph) * 0.10;
          ph = wrap_angle(ph + rw * 0.10);
          double c_edt = rect_grid_clearance(input->grid, px, pz, ph);
          double c_lidar = 2.50;
          for (const WorldPoint &pt : lidar_pts) {
            const double d_pt = rect_footprint_sdf(
                px, pz, ph, pt.x, pt.z, ROBOT_HALF_LENGTH_M, ROBOT_HALF_WIDTH_M);
            if (d_pt < c_lidar) c_lidar = d_pt;
          }
          double c_zone = zones_pose_clearance(
              input->zones, input->room_zone_index, px, pz, ph, cfg.zone_clearance_m);
          double step_clr = fmin(c_edt, fmin(c_lidar, c_zone));
          if (step_clr < rev_floor) {
            safe = 0;
            break;
          }
          end_clr = step_clr;
          if (step_clr < min_clr) min_clr = step_clr;
        }
        if (pinching_rescue && end_clr < cfg.footprint_margin_m &&
            end_clr < initial_clear + 0.002) {
          safe = 0;
        }
        if (!safe) continue;
        double hyst = (fabs(st->committed_turn_sign) > 0.5 && rw * st->committed_turn_sign >= 0.0)
                          ? 0.20
                          : 0.0;
        double sc = (pinching_rescue ? end_clr * 2.0 : min_clr) + hyst +
                    0.15 * (heading_err_subgoal * rw > 0.0 ? 1.0 : 0.0);
        if (!rev_found || sc > rev_best_score) {
          rev_found = 1;
          rev_best_score = sc;
          rev_v = rv;
          rev_w = rw;
          rev_clr = min_clr;
        }
      }
    }

    if (rev_found && (!found || st->reverse_steps_remaining > 0)) {
      found = 1;
      best_v = rev_v;
      best_w = rev_w;
      best_clear = rev_clr;
      output->using_reverse = 1;
    }
  }

  if (!found) {
    output->linear_speed = 0.0;
    output->angular_speed = 0.0;
    output->min_clearance_m = 0.0;
    output->dead_end_blocked = 1;
    st->last_linear_speed = 0.0;
    st->last_angular_speed = 0.0;
    return;
  }

  output->linear_speed = best_v;
  output->angular_speed = best_w;
  output->min_clearance_m = best_clear;
  output->using_pure_rotation = (fabs(best_v) < 0.01 && fabs(best_w) > 0.05) ? 1 : 0;

  st->last_linear_speed = best_v;
  st->last_angular_speed = best_w;
}
