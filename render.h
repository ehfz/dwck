/* SPDX-License-Identifier: ISC */

#ifndef DWCK_RENDER_H
#define DWCK_RENDER_H

#include "dwck_types.h"
#include "physics.h"

#include <cairo.h>
#include <stddef.h>
#include <stdint.h>

struct DwckRenderTheme {
	int corner_radius;
	int border_width;
	int separator_width;
	uint32_t bg_color;
	uint32_t border_color;
	uint32_t active_border_color;
	uint32_t separator_color;
	uint32_t tooltip_bg_color;
	uint32_t tooltip_border_color;
	uint32_t tooltip_text_color;
	uint32_t menu_bg_color;
	uint32_t menu_hover_bg_color;
	uint32_t menu_border_color;
	uint32_t menu_text_color;
	enum IndicatorStyle indicator_style;
	uint32_t indicator_color;
	uint32_t active_indicator_color;
	uint32_t urgent_indicator_color;
	int indicator_size;
	int indicator_offset;
	const char *font_family;
	double tooltip_font_size;
	int enable_hover_tooltip;
};

struct DwckRenderItem {
	const char *label;
	cairo_surface_t *icon_surface;
	uint32_t window_count;
	int is_active;
	int is_urgent;
	int is_minimized;
	struct DwckItemGeometry geom;
};

enum DwckMenuAction {
	DWCK_MENU_NEW_WINDOW      = 0,
	DWCK_MENU_FOCUS_MINIMIZE  = 1,
	DWCK_MENU_CLOSE_WINDOW    = 2
};

struct DwckPopupMenuRow {
	const char *label;
	enum DwckMenuAction action;
	int enabled;
};

struct DwckPopupMenuState {
	int open;
	double anchor_center_x;
	double anchor_top_y;
	size_t row_count;
	struct DwckPopupMenuRow rows[3];
	int hovered_row;
	struct DwckBox out_box;
};

void dwck_render_frame(
	cairo_t *cr,
	int surface_width,
	int surface_height,
	const struct DwckRenderTheme *theme,
	const struct DwckRenderItem *items,
	size_t item_count,
	const struct DwckLayoutResult *layout,
	struct DwckPopupMenuState *menu
);

int dwck_popup_menu_hit_row(
	const struct DwckPopupMenuState *menu,
	double cursor_x,
	double cursor_y
);

#endif /* DWCK_RENDER_H */
