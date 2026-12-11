/* SPDX-License-Identifier: ISC */

#ifndef DWCK_PHYSICS_H
#define DWCK_PHYSICS_H

#include <stddef.h>
#include <stdint.h>

enum DwckSection {
	DWCK_SECTION_PINNED  = 0,
	DWCK_SECTION_RUNNING = 1,
	DWCK_SECTION_UTILITY = 2
};

struct DwckLayoutParams {
	int surface_width;
	int surface_height;
	int base_icon_size;
	int icon_spacing;
	int dock_padding_x;
	int dock_padding_y;
	int bottom_margin;
	int separator_width;
	int separator_margin_x;
	int enable_magnification;
	double magnification_max_scale;
	double magnification_sigma_px;
	double hover_blend;       /* 0.0 (idle) .. 1.0 (active hover) */
	double cursor_x;          /* surface-local cursor x */
	double slide_progress;    /* 0.0 (fully visible) .. 1.0 (fully slid off bottom) */
};

struct DwckItemGeometry {
	enum DwckSection section;
	double bounce_offset_y;   /* <= 0.0 upward displacement */
	double scale;             /* computed magnification scale >= 1.0 */
	double draw_x;
	double draw_y;
	double draw_size;
	double rest_center_x;
};

struct DwckBox {
	int x;
	int y;
	int w;
	int h;
};

struct DwckSeparatorPos {
	double x;
	double y_top;
	double y_bottom;
};

struct DwckLayoutResult {
	struct DwckBox dock_box;
	size_t separator_count;
	struct DwckSeparatorPos separators[2];
	int hovered_index; /* -1 if none */
};

double dwck_gaussian_scale(double dist_px, double max_scale, double sigma_px, double blend);
double dwck_bounce_offset_y(uint64_t elapsed_ms, uint32_t duration_ms, double amplitude_px);
double dwck_cubic_ease_out(double t);
double dwck_step_towards(double current, double target, double dt_sec, double speed);

void dwck_compute_layout(
	const struct DwckLayoutParams *params,
	struct DwckItemGeometry *items,
	size_t item_count,
	struct DwckLayoutResult *out_result
);

#endif /* DWCK_PHYSICS_H */
