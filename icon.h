/* SPDX-License-Identifier: ISC */

#ifndef DWCK_ICON_H
#define DWCK_ICON_H

#include <cairo.h>
#include <stddef.h>

struct DwckIconCacheEntry {
	char *key;
	int target_px;
	cairo_surface_t *surface;
};

struct DwckIconCache {
	struct DwckIconCacheEntry *entries;
	size_t count;
	size_t capacity;
};

void dwck_icon_cache_init(struct DwckIconCache *cache);
void dwck_icon_cache_clear(struct DwckIconCache *cache);

/* Direct loaders exposed for deterministic unit testing */
cairo_surface_t *dwck_icon_load_svg_file(const char *path, int target_px);
cairo_surface_t *dwck_icon_load_png_file(const char *path);
cairo_surface_t *dwck_icon_generate_app_grid(int target_px);
cairo_surface_t *dwck_icon_generate_fallback(const char *label, int target_px);

/* Full FreeDesktop icon theme + cache resolver */
cairo_surface_t *dwck_icon_resolve(
	struct DwckIconCache *cache,
	const char *icon_name,
	const char *fallback_label,
	const char *const *themes,
	int target_px
);

#endif /* DWCK_ICON_H */
