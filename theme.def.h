/* SPDX-License-Identifier: ISC */

#ifndef DWCK_THEME_H
#define DWCK_THEME_H

#include "dwck_types.h"

/* Box & Corner Geometry (0 = sharp dwl-matched box; 16+ = macOS rounded box) */
static const int corner_radius      = 0;
static const int border_width       = 1;
static const int dock_padding_x     = 12;
static const int dock_padding_y     = 8;
static const int bottom_margin      = 6;
static const int base_icon_size     = 44;
static const int icon_spacing       = 10;
static const int separator_width    = 1;
static const int separator_margin_x = 6;

/* Tokyo Night+ 32-bit RGBA Palette (0xRRGGBBAA) */
static const uint32_t bg_color               = 0x1a1b26eeU;
static const uint32_t border_color           = 0x414868ffU;
static const uint32_t active_border_color    = 0x7aa2f7ffU;
static const uint32_t separator_color        = 0x565f89aaU;
static const uint32_t tooltip_bg_color       = 0x16161ef5U;
static const uint32_t tooltip_border_color   = 0x7aa2f7ffU;
static const uint32_t tooltip_text_color     = 0xc0caf5ffU;
static const uint32_t menu_bg_color          = 0x1a1b26f5U;
static const uint32_t menu_hover_bg_color    = 0x283457ffU;
static const uint32_t menu_border_color      = 0x414868ffU;
static const uint32_t menu_text_color        = 0xc0caf5ffU;

/* Running Indicator Variants */
static const enum IndicatorStyle indicator_style = INDICATOR_DOT;
static const uint32_t indicator_color            = 0x7dcfffffU;
static const uint32_t active_indicator_color     = 0x7aa2f7ffU;
static const uint32_t urgent_indicator_color     = 0xf7768effU;
static const int indicator_size                  = 4;
static const int indicator_offset                = 3;

/* Typography & Icon Theme Fallback Chain */
static const char *const font_family        = "JetBrainsMono";
static const double tooltip_font_size       = 11.0;
static const char *const icon_themes[] = {
	"Papirus-Dark",
	"Adwaita",
	"hicolor",
	(const char *)0
};

#endif /* DWCK_THEME_H */
