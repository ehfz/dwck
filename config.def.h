/* SPDX-License-Identifier: ISC */

#ifndef DWCK_CONFIG_H
#define DWCK_CONFIG_H

#include "dwck_types.h"

/* Visibility & Layer Geometry */
static const enum DockVisibilityMode visibility_mode = DOCK_ALWAYS_VISIBLE;
static const int hotzone_height_px                   = 2;
static const uint32_t hide_delay_ms                  = 400U;
static const uint32_t show_slide_duration_ms         = 180U;
static const int reserve_exclusive_zone              = 0;

/* 60/120Hz Physics & Animations */
static const int enable_magnification       = 1;
static const double magnification_max_scale = 1.55;
static const double magnification_sigma_px  = 72.0;

static const int enable_launch_bounce       = 1;
static const int enable_urgent_bounce       = 1;
static const double bounce_height_px        = 18.0;
static const uint32_t bounce_duration_ms    = 900U;

static const int enable_hover_tooltip       = 1;

/* Pinned Application Commands */
static const char *const cmd_ghostty[]  = { "ghostty", (const char *)0 };
static const char *const cmd_ladybird[] = { "ladybird", (const char *)0 };
static const char *const cmd_chrome[]   = { "google-chrome", (const char *)0 };
static const char *const cmd_files[]    = { "rofi-hub", "files", (const char *)0 };
static const char *const cmd_calc[]     = { "rofi-hub", "calc", (const char *)0 };

/* Left Section: Pinned Applications */
static const struct PinnedApp pinned_apps[] = {
	/* app_id                   label          cmd           icon_name */
	{ "com.mitchellh.ghostty",  "Ghostty",     cmd_ghostty,  "com.mitchellh.ghostty" },
	{ "org.ladybird.Ladybird",  "Ladybird",    cmd_ladybird, "org.ladybird.Ladybird" },
	{ "google-chrome",          "Chrome",      cmd_chrome,   "google-chrome" },
	{ "rofi-files",             "Files",       cmd_files,    "system-file-manager" },
	{ "rofi-calc",              "Calculator",  cmd_calc,     "accessories-calculator" },
};

/* Right Section: App Grid Trigger & Minimized Windows */
static const int show_app_grid_button         = 1;
static const char *const app_grid_label       = "App Grid";
static const char *const app_grid_cmd[]       = { "rofi-hub", "appgrid", (const char *)0 };
static const int show_minimized_windows       = 1;

/* Mouse & Context Menu Interaction */
static const enum MultiWindowClickAction multi_window_click_action = CLICK_CYCLE_WINDOWS;
static const int enable_right_click_menu                           = 1;

#endif /* DWCK_CONFIG_H */
