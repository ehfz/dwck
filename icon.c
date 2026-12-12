/* SPDX-License-Identifier: ISC */

#include "icon.h"

#include <ctype.h>
#include <math.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef DWCK_HAVE_RSVG_HEADERS
#include <librsvg/rsvg.h>
#else
#include <dlfcn.h>

typedef struct _DwckRsvgHandle DwckRsvgHandle;
typedef struct _DwckGError {
	uint32_t domain;
	int code;
	char *message;
} DwckGError;

typedef struct {
	double x;
	double y;
	double width;
	double height;
} DwckRsvgRect;

typedef DwckRsvgHandle *(*fn_rsvg_new_from_file_t)(const char *filename, DwckGError **error);
typedef void (*fn_rsvg_set_dpi_t)(DwckRsvgHandle *handle, double dpi);
typedef int (*fn_rsvg_render_doc_t)(
	DwckRsvgHandle *handle,
	cairo_t *cr,
	const DwckRsvgRect *viewport,
	DwckGError **error
);
typedef void (*fn_g_object_unref_t)(void *obj);
typedef void (*fn_g_error_free_t)(DwckGError *err);

struct DwckRsvgBridge {
	int attempted;
	int ready;
	void *rsvg_lib;
	void *gobj_lib;
	void *glib_lib;
	fn_rsvg_new_from_file_t new_from_file;
	fn_rsvg_set_dpi_t set_dpi;
	fn_rsvg_render_doc_t render_doc;
	fn_g_object_unref_t object_unref;
	fn_g_error_free_t error_free;
};

static struct DwckRsvgBridge g_rsvg = { 0 };

static int
init_rsvg_bridge(void)
{
	void *sym;

	if (g_rsvg.attempted) {
		return g_rsvg.ready;
	}
	g_rsvg.attempted = 1;

	g_rsvg.rsvg_lib = dlopen("librsvg-2.so.2", RTLD_LAZY | RTLD_LOCAL);
	if (!g_rsvg.rsvg_lib) {
		g_rsvg.rsvg_lib = dlopen("librsvg-2.so", RTLD_LAZY | RTLD_LOCAL);
	}
	g_rsvg.gobj_lib = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
	g_rsvg.glib_lib = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);

	if (!g_rsvg.rsvg_lib || !g_rsvg.gobj_lib || !g_rsvg.glib_lib) {
		return 0;
	}

	sym = dlsym(g_rsvg.rsvg_lib, "rsvg_handle_new_from_file");
	memcpy(&g_rsvg.new_from_file, &sym, sizeof(g_rsvg.new_from_file));

	sym = dlsym(g_rsvg.rsvg_lib, "rsvg_handle_set_dpi");
	memcpy(&g_rsvg.set_dpi, &sym, sizeof(g_rsvg.set_dpi));

	sym = dlsym(g_rsvg.rsvg_lib, "rsvg_handle_render_document");
	memcpy(&g_rsvg.render_doc, &sym, sizeof(g_rsvg.render_doc));

	sym = dlsym(g_rsvg.gobj_lib, "g_object_unref");
	memcpy(&g_rsvg.object_unref, &sym, sizeof(g_rsvg.object_unref));

	sym = dlsym(g_rsvg.glib_lib, "g_error_free");
	memcpy(&g_rsvg.error_free, &sym, sizeof(g_rsvg.error_free));

	if (!g_rsvg.new_from_file || !g_rsvg.render_doc || !g_rsvg.object_unref) {
		return 0;
	}
	g_rsvg.ready = 1;
	return 1;
}
#endif /* DWCK_HAVE_RSVG_HEADERS */

static char *
icon_strdup(const char *s)
{
	size_t n = strlen(s);
	char *out = malloc(n + 1U);
	if (out) {
		memcpy(out, s, n + 1U);
	}
	return out;
}

void
dwck_icon_cache_init(struct DwckIconCache *cache)
{
	cache->entries = NULL;
	cache->count = 0U;
	cache->capacity = 0U;
}

void
dwck_icon_cache_clear(struct DwckIconCache *cache)
{
	size_t i;

	if (!cache) {
		return;
	}
	for (i = 0U; i < cache->count; i++) {
		free(cache->entries[i].key);
		if (cache->entries[i].surface) {
			cairo_surface_destroy(cache->entries[i].surface);
		}
	}
	free(cache->entries);
	cache->entries = NULL;
	cache->count = 0U;
	cache->capacity = 0U;
}

cairo_surface_t *
dwck_icon_load_svg_file(const char *path, int target_px)
{
	cairo_surface_t *surf;
	cairo_t *cr;
	int px = target_px > 16 ? target_px : 64;

	if (!path || access(path, R_OK) != 0) {
		return NULL;
	}

#ifdef DWCK_HAVE_RSVG_HEADERS
	{
		GError *err = NULL;
		RsvgHandle *handle = rsvg_handle_new_from_file(path, &err);
		RsvgRectangle vp;

		if (!handle) {
			if (err) {
				g_error_free(err);
			}
			return NULL;
		}
		surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
		cr = cairo_create(surf);
		rsvg_handle_set_dpi(handle, 96.0);
		vp.x = 0.0;
		vp.y = 0.0;
		vp.width = (double)px;
		vp.height = (double)px;
		if (!rsvg_handle_render_document(handle, cr, &vp, &err)) {
			if (err) {
				g_error_free(err);
			}
			cairo_destroy(cr);
			cairo_surface_destroy(surf);
			g_object_unref(handle);
			return NULL;
		}
		cairo_destroy(cr);
		g_object_unref(handle);
		return surf;
	}
#else
	{
		DwckGError *err = NULL;
		DwckRsvgHandle *handle;
		DwckRsvgRect vp;

		if (!init_rsvg_bridge()) {
			return NULL;
		}
		handle = g_rsvg.new_from_file(path, &err);
		if (!handle) {
			if (err && g_rsvg.error_free) {
				g_rsvg.error_free(err);
			}
			return NULL;
		}
		surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
		cr = cairo_create(surf);
		if (g_rsvg.set_dpi) {
			g_rsvg.set_dpi(handle, 96.0);
		}
		vp.x = 0.0;
		vp.y = 0.0;
		vp.width = (double)px;
		vp.height = (double)px;
		if (!g_rsvg.render_doc(handle, cr, &vp, &err)) {
			if (err && g_rsvg.error_free) {
				g_rsvg.error_free(err);
			}
			cairo_destroy(cr);
			cairo_surface_destroy(surf);
			g_rsvg.object_unref(handle);
			return NULL;
		}
		cairo_destroy(cr);
		g_rsvg.object_unref(handle);
		return surf;
	}
#endif
}

cairo_surface_t *
dwck_icon_load_png_file(const char *path)
{
	png_image img;
	uint8_t *rgba_buf;
	cairo_surface_t *surf;
	unsigned char *dst_data;
	int stride;
	uint32_t y;
	uint32_t x;

	if (!path || access(path, R_OK) != 0) {
		return NULL;
	}

	memset(&img, 0, sizeof(img));
	img.version = PNG_IMAGE_VERSION;

	if (!png_image_begin_read_from_file(&img, path)) {
		return NULL;
	}
	if (img.width == 0U || img.height == 0U || img.width > 2048U || img.height > 2048U) {
		png_image_free(&img);
		return NULL;
	}

	img.format = PNG_FORMAT_RGBA;
	rgba_buf = malloc((size_t)PNG_IMAGE_SIZE(img));
	if (!rgba_buf) {
		png_image_free(&img);
		return NULL;
	}

	if (!png_image_finish_read(&img, NULL, rgba_buf, 0, NULL)) {
		free(rgba_buf);
		png_image_free(&img);
		return NULL;
	}

	surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)img.width, (int)img.height);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		free(rgba_buf);
		return NULL;
	}

	cairo_surface_flush(surf);
	dst_data = cairo_image_surface_get_data(surf);
	stride = cairo_image_surface_get_stride(surf);

	/* Convert unpremultiplied sRGB RGBA into Cairo native-endian premultiplied ARGB32 */
	for (y = 0U; y < img.height; y++) {
		uint32_t *dst_row;
		unsigned char *row_ptr = dst_data + ((size_t)y * (size_t)stride);
		const uint8_t *src_row = rgba_buf + ((size_t)y * (size_t)img.width * 4U);

		memcpy(&dst_row, &row_ptr, sizeof(dst_row));
		for (x = 0U; x < img.width; x++) {
			uint32_t r = src_row[x * 4U + 0U];
			uint32_t g = src_row[x * 4U + 1U];
			uint32_t b = src_row[x * 4U + 2U];
			uint32_t a = src_row[x * 4U + 3U];
			uint32_t rp = (r * a + 127U) / 255U;
			uint32_t gp = (g * a + 127U) / 255U;
			uint32_t bp = (b * a + 127U) / 255U;
			dst_row[x] = (a << 24U) | (rp << 16U) | (gp << 8U) | bp;
		}
	}

	cairo_surface_mark_dirty(surf);
	free(rgba_buf);
	return surf;
}

cairo_surface_t *
dwck_icon_generate_app_grid(int target_px)
{
	int px = target_px > 16 ? target_px : 96;
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	cairo_t *cr = cairo_create(surf);
	double sz = (double)px;
	double pad = sz * 0.10;
	double box = sz - 2.0 * pad;
	double r = sz * 0.18;
	int row;
	int col;

	/* Tokyo Night+ dark glass tile */
	cairo_new_sub_path(cr);
	cairo_arc(cr, pad + box - r, pad + r, r, -1.57079632679, 0.0);
	cairo_arc(cr, pad + box - r, pad + box - r, r, 0.0, 1.57079632679);
	cairo_arc(cr, pad + r, pad + box - r, r, 1.57079632679, 3.14159265359);
	cairo_arc(cr, pad + r, pad + r, r, 3.14159265359, 4.71238898038);
	cairo_close_path(cr);
	cairo_set_source_rgba(cr, 0.157, 0.204, 0.341, 0.96);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.478, 0.635, 0.969, 0.90);
	cairo_set_line_width(cr, sz * 0.025);
	cairo_stroke(cr);

	/* 3x3 crisp app dots */
	for (row = 0; row < 3; row++) {
		for (col = 0; col < 3; col++) {
			double cx = sz * (0.31 + 0.19 * (double)col);
			double cy = sz * (0.31 + 0.19 * (double)row);
			double dot_r = sz * 0.055;
			cairo_arc(cr, cx, cy, dot_r, 0.0, 6.28318530718);
			if ((row + col) % 2 == 0) {
				cairo_set_source_rgba(cr, 0.486, 0.812, 1.0, 1.0);
			} else {
				cairo_set_source_rgba(cr, 0.753, 0.792, 0.961, 1.0);
			}
			cairo_fill(cr);
		}
	}

	cairo_destroy(cr);
	return surf;
}

cairo_surface_t *
dwck_icon_generate_fallback(const char *label, int target_px)
{
	int px = target_px > 16 ? target_px : 96;
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	cairo_t *cr = cairo_create(surf);
	double sz = (double)px;
	double pad = sz * 0.10;
	double box = sz - 2.0 * pad;
	double r = sz * 0.16;
	char glyph[2] = { '?', '\0' };
	cairo_text_extents_t ext;

	if (label) {
		const char *p = label;
		const char *dot = strrchr(label, '.');
		if (dot && dot[1] != '\0') {
			p = dot + 1;
		}
		while (*p && !isalnum((unsigned char)*p)) {
			p++;
		}
		if (*p) {
			glyph[0] = (char)toupper((unsigned char)*p);
		}
	}

	cairo_new_sub_path(cr);
	cairo_arc(cr, pad + box - r, pad + r, r, -1.57079632679, 0.0);
	cairo_arc(cr, pad + box - r, pad + box - r, r, 0.0, 1.57079632679);
	cairo_arc(cr, pad + r, pad + box - r, r, 1.57079632679, 3.14159265359);
	cairo_arc(cr, pad + r, pad + r, r, 3.14159265359, 4.71238898038);
	cairo_close_path(cr);

	cairo_set_source_rgba(cr, 0.141, 0.157, 0.231, 0.96);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.478, 0.635, 0.969, 0.85);
	cairo_set_line_width(cr, sz * 0.025);
	cairo_stroke(cr);

	cairo_select_font_face(cr, "JetBrainsMono", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, sz * 0.42);
	cairo_text_extents(cr, glyph, &ext);
	cairo_set_source_rgba(cr, 0.753, 0.792, 0.961, 1.0);
	cairo_move_to(
		cr,
		0.5 * sz - (ext.width * 0.5 + ext.x_bearing),
		0.5 * sz - (ext.height * 0.5 + ext.y_bearing)
	);
	cairo_show_text(cr, glyph);

	cairo_destroy(cr);
	return surf;
}

static cairo_surface_t *
try_load_path(const char *path, int target_px)
{
	size_t len;

	if (!path || access(path, R_OK) != 0) {
		return NULL;
	}
	len = strlen(path);
	if (len > 4U && strcmp(path + len - 4U, ".svg") == 0) {
		return dwck_icon_load_svg_file(path, target_px);
	}
	if (len > 4U && strcmp(path + len - 4U, ".png") == 0) {
		return dwck_icon_load_png_file(path);
	}
	return NULL;
}

static cairo_surface_t *
search_theme_dir(const char *base_dir, const char *theme, const char *icon_name, int target_px)
{
	static const char *const subdirs[] = {
		"scalable/apps",
		"scalable/actions",
		"64x64/apps",
		"64x64/actions",
		"128x128/apps",
		"128x128/actions",
		"96x96/apps",
		"96x96/actions",
		"48x48/apps",
		"48x48/actions",
		"256x256/apps",
		"256x256/actions",
		"24x24/actions",
		"22x22/actions",
		"16x16/actions",
		"symbolic/actions",
		"apps/scalable",
		"apps/64",
		"apps/128",
		"apps/48",
		"64x64/legacy",
		"48x48/legacy",
		"32x32/apps",
		NULL
	};
	char candidate[1024];
	size_t i;

	for (i = 0U; subdirs[i] != NULL; i++) {
		cairo_surface_t *s;
		int n = snprintf(candidate, sizeof(candidate), "%s/%s/%s/%s.svg",
			base_dir, theme, subdirs[i], icon_name);
		if (n > 0 && (size_t)n < sizeof(candidate)) {
			s = try_load_path(candidate, target_px);
			if (s) {
				return s;
			}
		}
		n = snprintf(candidate, sizeof(candidate), "%s/%s/%s/%s.png",
			base_dir, theme, subdirs[i], icon_name);
		if (n > 0 && (size_t)n < sizeof(candidate)) {
			s = try_load_path(candidate, target_px);
			if (s) {
				return s;
			}
		}
	}
	return NULL;
}

static cairo_surface_t *
search_theme_with_inherits(
	const char *const *roots,
	size_t root_count,
	const char *theme,
	const char *icon_name,
	int target_px)
{
	size_t r;
	cairo_surface_t *s;

	for (r = 0U; r < root_count; r++) {
		s = search_theme_dir(roots[r], theme, icon_name, target_px);
		if (s) {
			return s;
		}
	}

	/* Handle standard Fedora theme inheritance (Papirus-Dark -> Papirus, Adwaita -> AdwaitaLegacy) */
	if (strcmp(theme, "Papirus-Dark") == 0 || strcmp(theme, "Papirus-Light") == 0) {
		for (r = 0U; r < root_count; r++) {
			s = search_theme_dir(roots[r], "Papirus", icon_name, target_px);
			if (s) {
				return s;
			}
		}
	} else if (strcmp(theme, "Adwaita") == 0) {
		for (r = 0U; r < root_count; r++) {
			s = search_theme_dir(roots[r], "AdwaitaLegacy", icon_name, target_px);
			if (s) {
				return s;
			}
		}
	}
	return NULL;
}

static void
cache_put(struct DwckIconCache *cache, const char *key, int target_px, cairo_surface_t *surf)
{
	char *dup_key;

	if (!cache || !key || !surf) {
		return;
	}
	if (cache->count == cache->capacity) {
		size_t new_cap = cache->capacity == 0U ? 32U : cache->capacity * 2U;
		struct DwckIconCacheEntry *grown = realloc(
			cache->entries,
			new_cap * sizeof(struct DwckIconCacheEntry)
		);
		if (!grown) {
			return;
		}
		cache->entries = grown;
		cache->capacity = new_cap;
	}
	dup_key = icon_strdup(key);
	if (!dup_key) {
		return;
	}
	cache->entries[cache->count].key = dup_key;
	cache->entries[cache->count].target_px = target_px;
	cache->entries[cache->count].surface = cairo_surface_reference(surf);
	cache->count++;
}

static cairo_surface_t *
cache_and_return(
	struct DwckIconCache *cache,
	const char *key,
	int target_px,
	cairo_surface_t *surface)
{
	size_t old_count;

	if (!surface || !cache) {
		return surface;
	}
	old_count = cache->count;
	cache_put(cache, key, target_px, surface);
	if (cache->count == old_count + 1U) {
		cairo_surface_destroy(surface);
		return cache->entries[old_count].surface;
	}
	return surface;
}

cairo_surface_t *
dwck_icon_resolve(
	struct DwckIconCache *cache,
	const char *icon_name,
	const char *fallback_label,
	const char *const *themes,
	int target_px)
{
	const char *lookup_key = (icon_name && *icon_name) ? icon_name : (fallback_label ? fallback_label : "app");
	cairo_surface_t *surf = NULL;
	char user_icons_1[512];
	char user_icons_2[512];
	const char *roots[4];
	size_t root_count = 0U;
	const char *home = getenv("HOME");
	size_t i;

	if (cache) {
		for (i = 0U; i < cache->count; i++) {
			if (cache->entries[i].target_px == target_px &&
			    strcmp(cache->entries[i].key, lookup_key) == 0) {
				return cache->entries[i].surface;
			}
		}
	}

	if (strcmp(lookup_key, "dwck-app-grid") == 0) {
		surf = dwck_icon_generate_app_grid(target_px);
		return cache_and_return(cache, lookup_key, target_px, surf);
	}

	if (icon_name && strchr(icon_name, '/') != NULL) {
		surf = try_load_path(icon_name, target_px);
	}

	if (!surf && icon_name && *icon_name) {
		if (home && *home) {
			int n1 = snprintf(user_icons_1, sizeof(user_icons_1), "%s/.local/share/icons", home);
			int n2 = snprintf(user_icons_2, sizeof(user_icons_2), "%s/.icons", home);
			if (n1 > 0 && (size_t)n1 < sizeof(user_icons_1)) {
				roots[root_count++] = user_icons_1;
			}
			if (n2 > 0 && (size_t)n2 < sizeof(user_icons_2)) {
				roots[root_count++] = user_icons_2;
			}
		}
		roots[root_count++] = "/usr/local/share/icons";
		roots[root_count++] = "/usr/share/icons";

		if (themes) {
			for (i = 0U; themes[i] != NULL && !surf; i++) {
				surf = search_theme_with_inherits(roots, root_count, themes[i], icon_name, target_px);
			}
		}
		if (!surf) {
			surf = search_theme_with_inherits(roots, root_count, "hicolor", icon_name, target_px);
		}
		if (!surf) {
			char pixmap_path[512];
			int n = snprintf(pixmap_path, sizeof(pixmap_path), "/usr/share/pixmaps/%s.svg", icon_name);
			if (n > 0 && (size_t)n < sizeof(pixmap_path)) {
				surf = try_load_path(pixmap_path, target_px);
			}
			if (!surf) {
				n = snprintf(pixmap_path, sizeof(pixmap_path), "/usr/share/pixmaps/%s.png", icon_name);
				if (n > 0 && (size_t)n < sizeof(pixmap_path)) {
					surf = try_load_path(pixmap_path, target_px);
				}
			}
		}
	}

	if (!surf) {
		surf = dwck_icon_generate_fallback(fallback_label ? fallback_label : lookup_key, target_px);
	}

	return cache_and_return(cache, lookup_key, target_px, surf);
}
