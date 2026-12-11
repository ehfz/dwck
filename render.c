/* SPDX-License-Identifier: ISC */

#include "render.h"

#include <math.h>
#include <string.h>

#define DWCK_HALF_PI 1.57079632679489661923
#define DWCK_FULL_PI 3.14159265358979323846
#define DWCK_MENU_ROW_H 28
#define DWCK_MENU_PAD_Y 4

static void
set_rgba_u32(cairo_t *cr, uint32_t rgba)
{
	double r = (double)((rgba >> 24U) & 0xFFU) / 255.0;
	double g = (double)((rgba >> 16U) & 0xFFU) / 255.0;
	double b = (double)((rgba >> 8U) & 0xFFU) / 255.0;
	double a = (double)(rgba & 0xFFU) / 255.0;
	cairo_set_source_rgba(cr, r, g, b, a);
}

static void
path_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double radius)
{
	double max_r = 0.5 * (w < h ? w : h);
	double r = radius;

	if (r <= 0.0) {
		cairo_rectangle(cr, x, y, w, h);
		return;
	}
	if (r > max_r) {
		r = max_r;
	}
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -DWCK_HALF_PI, 0.0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0.0, DWCK_HALF_PI);
	cairo_arc(cr, x + r, y + h - r, r, DWCK_HALF_PI, DWCK_FULL_PI);
	cairo_arc(cr, x + r, y + r, r, DWCK_FULL_PI, 3.0 * DWCK_HALF_PI);
	cairo_close_path(cr);
}

static void
draw_indicator(
	cairo_t *cr,
	const struct DwckRenderTheme *theme,
	const struct DwckRenderItem *item,
	double dock_bottom_y)
{
	uint32_t col;
	double cx;
	double cy;
	double sz;

	if (theme->indicator_style == INDICATOR_NONE || item->window_count == 0U) {
		return;
	}

	if (item->is_urgent) {
		col = theme->urgent_indicator_color;
	} else if (item->is_active) {
		col = theme->active_indicator_color;
	} else {
		col = theme->indicator_color;
	}

	cx = item->geom.draw_x + 0.5 * item->geom.draw_size;
	cy = dock_bottom_y - (double)theme->indicator_offset - 0.5 * (double)theme->indicator_size;
	sz = (double)(theme->indicator_size > 1 ? theme->indicator_size : 4);

	set_rgba_u32(cr, col);

	switch (theme->indicator_style) {
	case INDICATOR_DOT:
		cairo_arc(cr, cx, cy, 0.5 * sz, 0.0, 2.0 * DWCK_FULL_PI);
		cairo_fill(cr);
		break;
	case INDICATOR_PILL: {
		double pw = item->window_count > 1U ? (sz * 3.4) : (sz * 2.4);
		double ph = sz;
		path_rounded_rect(cr, cx - 0.5 * pw, cy - 0.5 * ph, pw, ph, 0.5 * ph);
		cairo_fill(cr);
		break;
	}
	case INDICATOR_LINE: {
		double lw = item->geom.draw_size * 0.45;
		double lh = sz > 2.0 ? 2.0 : sz;
		cairo_rectangle(cr, cx - 0.5 * lw, dock_bottom_y - lh - 1.0, lw, lh);
		cairo_fill(cr);
		break;
	}
	case INDICATOR_NONE:
	default:
		break;
	}
}

static void
draw_tooltip(
	cairo_t *cr,
	int surface_width,
	const struct DwckRenderTheme *theme,
	const struct DwckRenderItem *item)
{
	cairo_text_extents_t ext;
	double pad_x = 10.0;
	double pad_y = 6.0;
	double box_w;
	double box_h;
	double box_x;
	double box_y;
	double rad = theme->corner_radius > 0 ? 6.0 : 0.0;

	if (!item->label || !*item->label) {
		return;
	}

	cairo_select_font_face(
		cr,
		theme->font_family ? theme->font_family : "JetBrainsMono",
		CAIRO_FONT_SLANT_NORMAL,
		CAIRO_FONT_WEIGHT_NORMAL
	);
	cairo_set_font_size(cr, theme->tooltip_font_size > 6.0 ? theme->tooltip_font_size : 11.0);
	cairo_text_extents(cr, item->label, &ext);

	box_w = ceil(ext.width + 2.0 * pad_x);
	box_h = ceil((theme->tooltip_font_size > 6.0 ? theme->tooltip_font_size : 11.0) + 2.0 * pad_y);
	box_x = floor(item->geom.draw_x + 0.5 * item->geom.draw_size - 0.5 * box_w);
	box_y = floor(item->geom.draw_y - box_h - 10.0);

	if (box_x < 4.0) {
		box_x = 4.0;
	}
	if (box_x + box_w > (double)surface_width - 4.0) {
		box_x = (double)surface_width - 4.0 - box_w;
	}
	if (box_y < 2.0) {
		box_y = 2.0;
	}

	path_rounded_rect(cr, box_x + 0.5, box_y + 0.5, box_w - 1.0, box_h - 1.0, rad);
	set_rgba_u32(cr, theme->tooltip_bg_color);
	cairo_fill_preserve(cr);
	set_rgba_u32(cr, theme->tooltip_border_color);
	cairo_set_line_width(cr, 1.0);
	cairo_stroke(cr);

	set_rgba_u32(cr, theme->tooltip_text_color);
	cairo_move_to(
		cr,
		box_x + 0.5 * (box_w - ext.width) - ext.x_bearing,
		box_y + 0.5 * (box_h - ext.height) - ext.y_bearing
	);
	cairo_show_text(cr, item->label);
}

static void
draw_popup_menu(
	cairo_t *cr,
	int surface_width,
	const struct DwckRenderTheme *theme,
	struct DwckPopupMenuState *menu)
{
	size_t i;
	double max_text_w = 110.0;
	double box_w;
	double box_h;
	double box_x;
	double box_y;
	double rad = theme->corner_radius > 0 ? 6.0 : 0.0;
	double font_sz = theme->tooltip_font_size > 6.0 ? theme->tooltip_font_size : 11.0;

	if (!menu || !menu->open || menu->row_count == 0U) {
		if (menu) {
			menu->out_box.x = 0;
			menu->out_box.y = 0;
			menu->out_box.w = 0;
			menu->out_box.h = 0;
		}
		return;
	}

	cairo_select_font_face(
		cr,
		theme->font_family ? theme->font_family : "JetBrainsMono",
		CAIRO_FONT_SLANT_NORMAL,
		CAIRO_FONT_WEIGHT_NORMAL
	);
	cairo_set_font_size(cr, font_sz);

	for (i = 0U; i < menu->row_count; i++) {
		cairo_text_extents_t ext;
		cairo_text_extents(cr, menu->rows[i].label, &ext);
		if (ext.width > max_text_w) {
			max_text_w = ext.width;
		}
	}

	box_w = ceil(max_text_w + 28.0);
	box_h = (double)((int)menu->row_count * DWCK_MENU_ROW_H + 2 * DWCK_MENU_PAD_Y);
	box_x = floor(menu->anchor_center_x - 0.5 * box_w);
	box_y = floor(menu->anchor_top_y - box_h - 8.0);

	if (box_x < 4.0) {
		box_x = 4.0;
	}
	if (box_x + box_w > (double)surface_width - 4.0) {
		box_x = (double)surface_width - 4.0 - box_w;
	}
	if (box_y < 2.0) {
		box_y = 2.0;
	}

	menu->out_box.x = (int)box_x;
	menu->out_box.y = (int)box_y;
	menu->out_box.w = (int)box_w;
	menu->out_box.h = (int)box_h;

	path_rounded_rect(cr, box_x + 0.5, box_y + 0.5, box_w - 1.0, box_h - 1.0, rad);
	set_rgba_u32(cr, theme->menu_bg_color);
	cairo_fill_preserve(cr);
	set_rgba_u32(cr, theme->menu_border_color);
	cairo_set_line_width(cr, 1.0);
	cairo_stroke(cr);

	for (i = 0U; i < menu->row_count; i++) {
		cairo_text_extents_t ext;
		double ry = box_y + (double)DWCK_MENU_PAD_Y + (double)((int)i * DWCK_MENU_ROW_H);

		if ((int)i == menu->hovered_row && menu->rows[i].enabled) {
			cairo_rectangle(cr, box_x + 2.0, ry, box_w - 4.0, (double)DWCK_MENU_ROW_H);
			set_rgba_u32(cr, theme->menu_hover_bg_color);
			cairo_fill(cr);
		}

		cairo_text_extents(cr, menu->rows[i].label, &ext);
		if (menu->rows[i].enabled) {
			set_rgba_u32(cr, theme->menu_text_color);
		} else {
			set_rgba_u32(cr, theme->separator_color);
		}
		cairo_move_to(
			cr,
			box_x + 14.0,
			ry + 0.5 * ((double)DWCK_MENU_ROW_H - ext.height) - ext.y_bearing
		);
		cairo_show_text(cr, menu->rows[i].label);
	}
}

int
dwck_popup_menu_hit_row(
	const struct DwckPopupMenuState *menu,
	double cursor_x,
	double cursor_y)
{
	int rel_y;
	int row;

	if (!menu || !menu->open || menu->out_box.w <= 0 || menu->out_box.h <= 0) {
		return -1;
	}
	if (cursor_x < (double)menu->out_box.x ||
	    cursor_x > (double)(menu->out_box.x + menu->out_box.w) ||
	    cursor_y < (double)menu->out_box.y ||
	    cursor_y > (double)(menu->out_box.y + menu->out_box.h)) {
		return -1;
	}
	rel_y = (int)floor(cursor_y) - menu->out_box.y - DWCK_MENU_PAD_Y;
	if (rel_y < 0) {
		return -1;
	}
	row = rel_y / DWCK_MENU_ROW_H;
	if (row < 0 || (size_t)row >= menu->row_count) {
		return -1;
	}
	return menu->rows[(size_t)row].enabled ? row : -1;
}

void
dwck_render_frame(
	cairo_t *cr,
	int surface_width,
	int surface_height,
	const struct DwckRenderTheme *theme,
	const struct DwckRenderItem *items,
	size_t item_count,
	const struct DwckLayoutResult *layout,
	struct DwckPopupMenuState *menu)
{
	size_t i;
	double dx = (double)layout->dock_box.x;
	double dy = (double)layout->dock_box.y;
	double dw = (double)layout->dock_box.w;
	double dh = (double)layout->dock_box.h;
	double bw = (double)theme->border_width;
	double inset = bw > 0.0 ? (0.5 * bw) : 0.0;

	/* Clear entire layer surface headroom to fully transparent ARGB */
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_rectangle(cr, 0.0, 0.0, (double)surface_width, (double)surface_height);
	cairo_fill(cr);
	cairo_restore(cr);

	if (item_count == 0U || dw <= 0.0 || dh <= 0.0) {
		return;
	}

	/* Dock glass container & hairline border */
	path_rounded_rect(
		cr,
		dx + inset,
		dy + inset,
		dw - 2.0 * inset,
		dh - 2.0 * inset,
		(double)theme->corner_radius
	);
	set_rgba_u32(cr, theme->bg_color);
	if (theme->border_width > 0) {
		cairo_fill_preserve(cr);
		set_rgba_u32(cr, layout->hovered_index >= 0 ? theme->active_border_color : theme->border_color);
		cairo_set_line_width(cr, bw);
		cairo_stroke(cr);
	} else {
		cairo_fill(cr);
	}

	/* Vertical section separators */
	if (theme->separator_width > 0) {
		set_rgba_u32(cr, theme->separator_color);
		cairo_set_line_width(cr, (double)theme->separator_width);
		for (i = 0U; i < layout->separator_count; i++) {
			cairo_move_to(cr, layout->separators[i].x, layout->separators[i].y_top);
			cairo_line_to(cr, layout->separators[i].x, layout->separators[i].y_bottom);
			cairo_stroke(cr);
		}
	}

	/* Icons & running indicators */
	for (i = 0U; i < item_count; i++) {
		const struct DwckRenderItem *it = &items[i];
		if (it->icon_surface) {
			int iw = cairo_image_surface_get_width(it->icon_surface);
			int ih = cairo_image_surface_get_height(it->icon_surface);
			if (iw > 0 && ih > 0) {
				double sx = it->geom.draw_size / (double)iw;
				double sy = it->geom.draw_size / (double)ih;
				cairo_save(cr);
				cairo_translate(cr, it->geom.draw_x, it->geom.draw_y);
				cairo_scale(cr, sx, sy);
				cairo_set_source_surface(cr, it->icon_surface, 0.0, 0.0);
				cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
				if (it->is_minimized) {
					cairo_paint_with_alpha(cr, 0.58);
				} else {
					cairo_paint(cr);
				}
				cairo_restore(cr);
			}
		}
		draw_indicator(cr, theme, it, dy + dh);
	}

	/* Right-click context menu OR hover tooltip */
	if (menu && menu->open) {
		draw_popup_menu(cr, surface_width, theme, menu);
	} else if (theme->enable_hover_tooltip &&
	           layout->hovered_index >= 0 &&
	           (size_t)layout->hovered_index < item_count) {
		draw_tooltip(cr, surface_width, theme, &items[(size_t)layout->hovered_index]);
	}
}
