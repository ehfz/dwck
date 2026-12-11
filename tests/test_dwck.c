/* SPDX-License-Identifier: ISC */

#define main dwck_program_main
#include "../dwck.c"
#undef main

#include <sys/stat.h>

static int failures;

#define CHECK(condition, message) \
	do { \
		if (!(condition)) { \
			fprintf(stderr, "FAIL: %s\n", message); \
			failures++; \
		} \
	} while (0)

static int
approximately(double a, double b, double epsilon)
{
	return fabs(a - b) <= epsilon;
}

static void
test_physics(void)
{
	double y;
	uint64_t t;
	struct DwckLayoutParams params;
	struct DwckItemGeometry items[3];
	struct DwckLayoutResult resting;
	struct DwckLayoutResult magnified;

	CHECK(approximately(dwck_gaussian_scale(0.0, 1.55, 72.0, 1.0), 1.55, 0.000001),
		"Gaussian scale reaches its configured maximum at the cursor");
	CHECK(approximately(dwck_gaussian_scale(5000.0, 1.55, 72.0, 1.0), 1.0, 0.000001),
		"Gaussian scale tends to one away from the cursor");
	CHECK(approximately(dwck_gaussian_scale(0.0, 1.55, 72.0, 2.0), 1.55, 0.000001),
		"Gaussian blend is clamped");

	for (t = 0ULL; t <= 900ULL; t += 15ULL) {
		y = dwck_bounce_offset_y(t, 900U, 18.0);
		CHECK(y <= 0.0 && y >= -18.0, "bounce offset remains within amplitude bounds");
	}
	CHECK(approximately(dwck_bounce_offset_y(900ULL, 900U, 18.0), 0.0, 0.000001),
		"bounce stops at its configured duration");
	CHECK(approximately(dwck_bounce_offset_y(1ULL, 0U, 18.0), 0.0, 0.000001),
		"zero-duration bounce is disabled");

	memset(&params, 0, sizeof(params));
	memset(items, 0, sizeof(items));
	params.surface_width = 800;
	params.surface_height = 320;
	params.base_icon_size = 44;
	params.icon_spacing = 10;
	params.dock_padding_x = 12;
	params.dock_padding_y = 8;
	params.bottom_margin = 6;
	params.separator_width = 1;
	params.separator_margin_x = 6;
	params.enable_magnification = 1;
	params.magnification_max_scale = 1.55;
	params.magnification_sigma_px = 72.0;
	items[0].section = DWCK_SECTION_PINNED;
	items[1].section = DWCK_SECTION_RUNNING;
	items[2].section = DWCK_SECTION_UTILITY;

	dwck_compute_layout(&params, items, 3U, &resting);
	params.hover_blend = 1.0;
	params.cursor_x = items[0].rest_center_x;
	dwck_compute_layout(&params, items, 3U, &magnified);
	CHECK(magnified.dock_box.w > resting.dock_box.w,
		"magnification expands the dock width");
	CHECK(items[0].draw_size > (double)params.base_icon_size,
		"hovered icon magnifies");
	CHECK(items[0].draw_x + items[0].draw_size <= items[1].draw_x,
		"magnification preserves non-overlapping icon order");
	CHECK(magnified.separator_count == 2U,
		"layout keeps both section separators");
}

static void
write_text_file(const char *path, const char *content)
{
	FILE *fp = fopen(path, "w");

	CHECK(fp != NULL, "temporary fixture file opens");
	if (!fp) {
		return;
	}
	CHECK(fputs(content, fp) >= 0, "temporary fixture content writes");
	CHECK(fclose(fp) == 0, "temporary fixture file closes");
}

static void
test_desktop_entries(void)
{
	char directory[] = "/tmp/dwck-test-XXXXXX";
	char app_path[512];
	char hidden_path[512];
	char storage[512];
	char *argv[8];
	char *created_dir;
	const struct DwckDesktopEntry *entry;
	struct DwckDesktopDB db;
	int argc;

	created_dir = mkdtemp(directory);
	CHECK(created_dir != NULL, "temporary desktop directory is created");
	if (!created_dir) {
		return;
	}
	(void)snprintf(app_path, sizeof(app_path), "%s/sample.desktop", directory);
	(void)snprintf(hidden_path, sizeof(hidden_path), "%s/hidden.desktop", directory);
	write_text_file(
		app_path,
		"[Desktop Entry]\n"
		"Type=Application\n"
		"Name=Sample App\n"
		"Exec=sample --title=\"Hello World\" %U --literal=%%\n"
		"Icon=sample-icon\n"
		"StartupWMClass=SampleClass\n"
	);
	write_text_file(
		hidden_path,
		"[Desktop Entry]\n"
		"Type=Application\n"
		"Name=Hidden App\n"
		"NoDisplay=true\n"
		"Exec=hidden\n"
	);

	dwck_desktop_db_init(&db);
	dwck_desktop_db_load_dir(&db, directory);
	CHECK(db.count == 1U, "hidden desktop entries are excluded");
	entry = dwck_desktop_db_lookup(&db, "SampleClass");
	CHECK(entry != NULL, "desktop entry matches StartupWMClass");
	if (entry) {
		CHECK(strcmp(entry->name, "Sample App") == 0, "desktop name is parsed");
		CHECK(strcmp(entry->icon, "sample-icon") == 0, "desktop icon is parsed");
		argc = parse_desktop_exec(entry->exec_cmd, storage, sizeof(storage), argv, 8U);
		CHECK(argc == 3, "desktop Exec field codes are removed before launching");
		if (argc == 3) {
			CHECK(strcmp(argv[0], "sample") == 0, "desktop executable is parsed");
			CHECK(strcmp(argv[1], "--title=Hello World") == 0,
				"desktop double-quoted arguments remain a single argument");
			CHECK(strcmp(argv[2], "--literal=%") == 0,
				"escaped percent field code becomes a literal percent");
		}
	}
	CHECK(parse_desktop_exec("sample \"unterminated", storage, sizeof(storage), argv, 8U) < 0,
		"malformed desktop Exec commands are rejected");
	argc = parse_desktop_exec("sample ';$(not-shell)'", storage, sizeof(storage), argv, 8U);
	CHECK(argc == 2,
		"shell metacharacters remain ordinary desktop Exec argument data");
	if (argc == 2) {
		CHECK(strstr(argv[1], "$(not-shell)") != NULL,
			"desktop Exec parser does not perform shell expansion");
	}

	dwck_desktop_db_free(&db);
	(void)unlink(app_path);
	(void)unlink(hidden_path);
	(void)rmdir(directory);
}

static void
test_icons(void)
{
	char directory[] = "/tmp/dwck-icon-test-XXXXXX";
	char svg_path[512];
	char png_path[512];
	const char *themes[] = { "dwck-test-no-such-theme", NULL };
	cairo_surface_t *source;
	cairo_surface_t *svg;
	cairo_surface_t *png;
	cairo_surface_t *uncached;
	cairo_surface_t *uncached_grid;
	cairo_surface_t *cached;
	cairo_surface_t *cached_again;
	struct DwckIconCache cache;
	char *created_dir;

	created_dir = mkdtemp(directory);
	CHECK(created_dir != NULL, "temporary icon directory is created");
	if (!created_dir) {
		return;
	}
	(void)snprintf(svg_path, sizeof(svg_path), "%s/icon.svg", directory);
	(void)snprintf(png_path, sizeof(png_path), "%s/icon.png", directory);
	write_text_file(
		svg_path,
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\">"
		"<rect width=\"24\" height=\"24\" fill=\"#7aa2f7\"/></svg>\n"
	);

	source = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 3, 2);
	CHECK(cairo_surface_status(source) == CAIRO_STATUS_SUCCESS, "PNG source surface is created");
	CHECK(cairo_surface_write_to_png(source, png_path) == CAIRO_STATUS_SUCCESS,
		"PNG fixture is written");
	cairo_surface_destroy(source);

	svg = dwck_icon_load_svg_file(svg_path, 24);
	CHECK(svg != NULL, "SVG icon loads");
	if (svg) {
		CHECK(cairo_image_surface_get_width(svg) == 24, "SVG renders at requested size");
		cairo_surface_destroy(svg);
	}
	png = dwck_icon_load_png_file(png_path);
	CHECK(png != NULL, "PNG icon loads");
	if (png) {
		CHECK(cairo_image_surface_get_width(png) == 3, "PNG width is preserved");
		CHECK(cairo_image_surface_get_height(png) == 2, "PNG height is preserved");
		cairo_surface_destroy(png);
	}

	uncached = dwck_icon_resolve(NULL, "dwck-no-such-icon", "Sample", themes, 24);
	CHECK(uncached != NULL, "icon resolution works without a cache");
	if (uncached) {
		cairo_surface_destroy(uncached);
	}
	uncached_grid = dwck_icon_resolve(NULL, "dwck-app-grid", "App Grid", themes, 24);
	CHECK(uncached_grid != NULL, "app-grid icon resolution works without a cache");
	if (uncached_grid) {
		cairo_surface_destroy(uncached_grid);
	}

	dwck_icon_cache_init(&cache);
	cached = dwck_icon_resolve(&cache, "dwck-no-such-icon", "Sample", themes, 24);
	cached_again = dwck_icon_resolve(&cache, "dwck-no-such-icon", "Sample", themes, 24);
	CHECK(cached != NULL && cached == cached_again,
		"icon resolver returns the cached Cairo surface");
	CHECK(cache.count == 1U, "icon resolver stores one cache entry");
	dwck_icon_cache_clear(&cache);

	(void)unlink(svg_path);
	(void)unlink(png_path);
	(void)rmdir(directory);
}

static void
test_toplevel_lifecycle(void)
{
	uint32_t states[] = {
		ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED,
		ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED
	};
	struct DwckState app;
	struct DwckToplevel *tl;
	struct wl_array state;

	memset(&app, 0, sizeof(app));
	tl = calloc(1U, sizeof(*tl));
	CHECK(tl != NULL, "toplevel test state allocates");
	if (!tl) {
		return;
	}
	tl->app = &app;
	app.toplevels = tl;
	tl_handle_title(tl, NULL, "Sample Window");
	tl_handle_app_id(tl, NULL, "sample.app");
	CHECK(tl->title && strcmp(tl->title, "Sample Window") == 0,
		"toplevel title event is stored");
	CHECK(tl->app_id && strcmp(tl->app_id, "sample.app") == 0,
		"toplevel app_id event is stored");

	wl_array_init(&state);
	{
		void *state_data = wl_array_add(&state, sizeof(states));
		CHECK(state_data != NULL, "toplevel state event allocates");
		if (!state_data) {
			wl_array_release(&state);
			tl_handle_closed(tl, NULL);
			return;
		}
		memcpy(state_data, states, sizeof(states));
	}
	tl_handle_state(tl, NULL, &state);
	tl_handle_done(tl, NULL);
	CHECK(tl->initial_done, "first toplevel done event completes initialization");
	CHECK(tl->is_activated && tl->is_maximized,
		"toplevel state event is applied on done");
	CHECK(app.needs_redraw, "toplevel lifecycle requests a redraw");
	wl_array_release(&state);

	tl_handle_closed(tl, NULL);
	CHECK(app.toplevels == NULL, "closed event removes the toplevel");
}

static void
test_signals_and_teardown(void)
{
	struct DwckState app;

	memset(&app, 0, sizeof(app));
	app.running = 1;
	CHECK(setup_signals() == 0, "signal pipe initializes");

	CHECK(raise(SIGUSR1) == 0, "SIGUSR1 is delivered");
	handle_signal_bytes(&app);
	CHECK(app.manual_hidden && app.target_slide_progress == 1.0,
		"SIGUSR1 hides the dock");
	CHECK(raise(SIGUSR1) == 0, "second SIGUSR1 is delivered");
	handle_signal_bytes(&app);
	CHECK(!app.manual_hidden && app.target_slide_progress == 0.0,
		"second SIGUSR1 reveals the dock");

	CHECK(raise(SIGINT) == 0, "SIGINT is delivered");
	handle_signal_bytes(&app);
	CHECK(!app.running, "SIGINT requests clean event-loop termination");
	app.running = 1;
	CHECK(raise(SIGTERM) == 0, "SIGTERM is delivered");
	handle_signal_bytes(&app);
	CHECK(!app.running, "SIGTERM requests clean event-loop termination");

	cleanup_app(&app);
	CHECK(g_sig_pipe[0] == -1 && g_sig_pipe[1] == -1,
		"teardown closes signal-pipe descriptors");
}

int
main(void)
{
	test_physics();
	test_desktop_entries();
	test_icons();
	test_toplevel_lifecycle();
	test_signals_and_teardown();
	if (failures != 0) {
		fprintf(stderr, "%d dwck test(s) failed\n", failures);
		return 1;
	}
	puts("dwck tests passed");
	return 0;
}
