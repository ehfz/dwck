/* SPDX-License-Identifier: ISC */

#include "physics.h"

#include <math.h>

#define DWCK_PI 3.14159265358979323846

double
dwck_gaussian_scale(double dist_px, double max_scale, double sigma_px, double blend)
{
	double clamped_blend;
	double exponent;
	double g;

	if (max_scale <= 1.0 || sigma_px <= 0.0 || blend <= 0.0) {
		return 1.0;
	}
	clamped_blend = blend > 1.0 ? 1.0 : blend;
	exponent = -(dist_px * dist_px) / (2.0 * sigma_px * sigma_px);
	g = exp(exponent);
	return 1.0 + clamped_blend * (max_scale - 1.0) * g;
}

double
dwck_bounce_offset_y(uint64_t elapsed_ms, uint32_t duration_ms, double amplitude_px)
{
	double t;
	double lambda;
	double omega;
	double y;

	if (duration_ms == 0U || amplitude_px <= 0.0 || elapsed_ms >= (uint64_t)duration_ms) {
		return 0.0;
	}
	t = (double)elapsed_ms / (double)duration_ms;
	/* Damped spring/sine wave: 2 crisp hops decaying smoothly to 0 at t = 1 */
	lambda = 3.2;
	omega = 2.0 * DWCK_PI;
	y = -amplitude_px * exp(-lambda * t) * fabs(sin(omega * t));
	return y;
}

double
dwck_cubic_ease_out(double t)
{
	double inv;

	if (t <= 0.0) {
		return 0.0;
	}
	if (t >= 1.0) {
		return 1.0;
	}
	inv = 1.0 - t;
	return 1.0 - (inv * inv * inv);
}

double
dwck_step_towards(double current, double target, double dt_sec, double speed)
{
	double alpha;
	double next;

	if (dt_sec <= 0.0) {
		return current;
	}
	alpha = 1.0 - exp(-speed * dt_sec);
	next = current + (target - current) * alpha;
	if (fabs(target - next) < 0.002) {
		return target;
	}
	return next;
}

static int
needs_sep_before(const struct DwckItemGeometry *items, size_t idx)
{
	if (idx == 0U) {
		return 0;
	}
	return items[idx].section != items[idx - 1U].section;
}

void
dwck_compute_layout(
	const struct DwckLayoutParams *params,
	struct DwckItemGeometry *items,
	size_t item_count,
	struct DwckLayoutResult *out_result)
{
	double base_sz = (double)params->base_icon_size;
	double spacing = (double)params->icon_spacing;
	double pad_x = (double)params->dock_padding_x;
	double pad_y = (double)params->dock_padding_y;
	double sep_total = (double)(params->separator_width + 2 * params->separator_margin_x);
	double rest_content_w = 0.0;
	double mag_content_w = 0.0;
	double rest_start_x;
	double cursor_offset;
	double dock_w;
	double dock_h;
	double dock_x;
	double dock_y;
	double slide_px;
	double cur_x;
	double baseline_bottom_y;
	double best_dist = 1e18;
	int hovered = -1;
	size_t i;
	size_t sep_idx = 0U;

	out_result->separator_count = 0U;
	out_result->hovered_index = -1;

	if (item_count == 0U) {
		out_result->dock_box.x = params->surface_width / 2;
		out_result->dock_box.y = params->surface_height - params->bottom_margin;
		out_result->dock_box.w = 0;
		out_result->dock_box.h = 0;
		return;
	}

	/* Pass 1: Compute resting unmagnified centers anchored around surface center */
	for (i = 0U; i < item_count; i++) {
		if (i > 0U) {
			rest_content_w += needs_sep_before(items, i) ? sep_total : spacing;
		}
		rest_content_w += base_sz;
	}

	rest_start_x = 0.5 * ((double)params->surface_width - rest_content_w);
	cur_x = rest_start_x;
	for (i = 0U; i < item_count; i++) {
		if (i > 0U) {
			cur_x += needs_sep_before(items, i) ? sep_total : spacing;
		}
		items[i].rest_center_x = cur_x + 0.5 * base_sz;
		cur_x += base_sz;
	}

	/* Pass 2: Evaluate Gaussian magnification scale & total expanded width */
	for (i = 0U; i < item_count; i++) {
		double dist = params->cursor_x - items[i].rest_center_x;
		double sc = 1.0;
		if (params->enable_magnification && params->hover_blend > 0.0) {
			sc = dwck_gaussian_scale(
				dist,
				params->magnification_max_scale,
				params->magnification_sigma_px,
				params->hover_blend
			);
		}
		items[i].scale = sc;
		items[i].draw_size = base_sz * sc;

		if (i > 0U) {
			mag_content_w += needs_sep_before(items, i) ? sep_total : spacing;
		}
		mag_content_w += items[i].draw_size;
	}

	dock_h = base_sz + 2.0 * pad_y;
	dock_w = mag_content_w + 2.0 * pad_x;

	/* Slide offset pushes dock cleanly below bottom edge when hidden */
	slide_px = params->slide_progress * (dock_h + (double)params->bottom_margin + 8.0);
	dock_x = 0.5 * ((double)params->surface_width - dock_w);
	dock_y = (double)params->surface_height - (double)params->bottom_margin - dock_h + slide_px;

	baseline_bottom_y = dock_y + dock_h - pad_y;
	cur_x = dock_x + pad_x;

	for (i = 0U; i < item_count; i++) {
		double center_x;
		double d_abs;

		if (i > 0U) {
			if (needs_sep_before(items, i)) {
				if (sep_idx < 2U) {
					double sx = cur_x + (double)params->separator_margin_x
						+ 0.5 * (double)params->separator_width;
					out_result->separators[sep_idx].x = sx;
					out_result->separators[sep_idx].y_top = dock_y + pad_y + 4.0;
					out_result->separators[sep_idx].y_bottom = dock_y + dock_h - pad_y - 4.0;
					sep_idx++;
				}
				cur_x += sep_total;
			} else {
				cur_x += spacing;
			}
		}

		items[i].draw_x = cur_x;
		/* Anchor icon bottom to dock shelf, displaced upward by bounce_offset_y */
		items[i].draw_y = baseline_bottom_y - items[i].draw_size + items[i].bounce_offset_y;

		center_x = cur_x + 0.5 * items[i].draw_size;
		d_abs = fabs(params->cursor_x - center_x);
		cursor_offset = 0.5 * (items[i].draw_size + spacing);
		if (params->hover_blend > 0.05 && d_abs <= cursor_offset && d_abs < best_dist) {
			best_dist = d_abs;
			hovered = (int)i;
		}

		cur_x += items[i].draw_size;
	}

	out_result->separator_count = sep_idx;
	out_result->hovered_index = hovered;
	out_result->dock_box.x = (int)floor(dock_x);
	out_result->dock_box.y = (int)floor(dock_y);
	out_result->dock_box.w = (int)ceil(dock_w);
	out_result->dock_box.h = (int)ceil(dock_h);
}
