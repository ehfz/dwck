/* SPDX-License-Identifier: ISC */

#ifndef DWCK_TYPES_H
#define DWCK_TYPES_H

#include <stdint.h>

enum IndicatorStyle {
	INDICATOR_NONE = 0,
	INDICATOR_DOT  = 1,
	INDICATOR_PILL = 2,
	INDICATOR_LINE = 3
};

enum DockVisibilityMode {
	DOCK_ALWAYS_VISIBLE = 0,
	DOCK_AUTO_HIDE      = 1,
	DOCK_SMART_HIDE     = 2
};

enum MultiWindowClickAction {
	CLICK_CYCLE_WINDOWS   = 0,
	CLICK_NEW_INSTANCE    = 1,
	CLICK_MINIMIZE_TOGGLE = 2
};

struct PinnedApp {
	const char *app_id;
	const char *label;
	const char *const *cmd;
	const char *icon_name;
};

#endif /* DWCK_TYPES_H */
