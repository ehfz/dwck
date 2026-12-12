/* SPDX-License-Identifier: ISC */

#include "dwck_types.h"
#include "theme.h"
#include "config.h"
#include "desktop.h"
#include "icon.h"
#include "physics.h"
#include "render.h"

#include <cairo.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>

#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define DWCK_BTN_LEFT  0x110U
#define DWCK_BTN_RIGHT 0x111U
#define DWCK_MAX_ITEMS 64U
#define DWCK_MAX_WIN_PER_ITEM 16U

static int g_sig_pipe[2] = { -1, -1 };

struct DwckShmBuffer {
	struct wl_buffer *wl_buf;
	void *data;
	size_t size;
	int width;
	int height;
	int stride;
	int busy;
};

struct DwckToplevel {
	struct DwckState *app;
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char *app_id;
	char *title;
	int pending_activated;
	int pending_minimized;
	int pending_maximized;
	int pending_fullscreen;
	int is_activated;
	int is_minimized;
	int is_maximized;
	int is_fullscreen;
	int local_minimized;
	int on_dock_output;
	int initial_done;
	struct DwckToplevel *next;
};

struct DwckBounceEntry {
	char app_id[128];
	uint64_t start_ms;
	int active;
	int is_launch;
};

enum DwckItemKind {
	DWCK_ITEM_PINNED    = 0,
	DWCK_ITEM_UNPINNED  = 1,
	DWCK_ITEM_MINIMIZED = 2,
	DWCK_ITEM_APP_GRID  = 3
};

struct DwckDockItem {
	enum DwckItemKind kind;
	enum DwckSection section;
	char app_id[128];
	char label[128];
	char icon_name[256];
	const char *const *pinned_cmd;
	const char *desktop_exec;
	struct DwckToplevel *windows[DWCK_MAX_WIN_PER_ITEM];
	uint32_t window_count;
	int is_active;
	int is_urgent;
	int is_minimized;
	double bounce_y;
};

struct DwckState {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_cursor_theme *cursor_theme;
	struct wl_cursor *cursor;
	struct wl_surface *cursor_surface;
	struct wl_output *output;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct zwlr_foreign_toplevel_manager_v1 *toplevel_mgr;

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wl_callback *frame_cb;

	struct DwckShmBuffer buffers[2];

	int output_width;
	int surface_width;
	int surface_height;
	int configured;
	int running;
	int needs_redraw;

	/* Pointer state */
	int pointer_inside;
	double pointer_x;
	double pointer_y;
	uint32_t last_button_serial;

	/* Animation & visibility state */
	double hover_blend;
	double target_hover_blend;
	double slide_progress;        /* 0.0 = shown, 1.0 = slid down hidden */
	double target_slide_progress;
	uint64_t last_tick_ms;
	uint64_t hide_deadline_ms;
	int manual_hidden;            /* toggled by SIGUSR1 */
	int force_reveal;             /* SIGUSR1 reveal override in auto/smart hide */

	/* Cached input region bounds to avoid redundant Wayland requests */
	struct DwckBox last_input_dock;
	struct DwckBox last_input_menu;
	int last_input_hotzone;
	int last_exclusive_zone;

	/* Cycle index for multi-window click cycling */
	uint32_t cycle_cursor;

	/* Subsystems */
	struct DwckDesktopDB desktop_db;
	struct DwckIconCache icon_cache;
	struct DwckToplevel *toplevels;
	struct DwckBounceEntry bounces[16];

	/* Current assembled items & layout */
	struct DwckDockItem items[DWCK_MAX_ITEMS];
	struct DwckRenderItem render_items[DWCK_MAX_ITEMS];
	size_t item_count;
	struct DwckLayoutResult layout;

	/* Right-click context menu */
	struct DwckPopupMenuState menu;
	int menu_target_item;
};

static uint64_t
now_ms(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
		return 0ULL;
	}
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static char *
dup_cstr(const char *s)
{
	size_t n;
	char *p;

	if (!s) {
		return NULL;
	}
	n = strlen(s);
	p = malloc(n + 1U);
	if (p) {
		memcpy(p, s, n + 1U);
	}
	return p;
}

static void
copy_str_bounded(char *dst, size_t cap, const char *src)
{
	size_t n;
	if (cap == 0U) {
		return;
	}
	if (!src) {
		dst[0] = '\0';
		return;
	}
	n = strlen(src);
	if (n >= cap) {
		n = cap - 1U;
	}
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static int
str_case_eq(const char *a, const char *b)
{
	if (!a || !b) {
		return 0;
	}
	while (*a && *b) {
		int ca = tolower((unsigned char)*a);
		int cb = tolower((unsigned char)*b);
		if (ca != cb) {
			return 0;
		}
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static int
app_id_matches(const char *configured_id, const char *window_id)
{
	const char *c_tail;
	const char *w_tail;

	if (!configured_id || !window_id || !*configured_id || !*window_id) {
		return 0;
	}
	if (str_case_eq(configured_id, window_id)) {
		return 1;
	}
	c_tail = strrchr(configured_id, '.');
	c_tail = c_tail ? (c_tail + 1) : configured_id;
	w_tail = strrchr(window_id, '.');
	w_tail = w_tail ? (w_tail + 1) : window_id;
	return str_case_eq(c_tail, w_tail);
}

static void
sig_handler(int signo)
{
	int saved_errno = errno;
	char ch = (signo == SIGUSR1) ? 'U' : 'Q';
	if (g_sig_pipe[1] >= 0) {
		ssize_t ignored = write(g_sig_pipe[1], &ch, 1U);
		(void)ignored;
	}
	errno = saved_errno;
}

static void
spawn_argv(const char *const *argv)
{
	pid_t pid;

	if (!argv || !argv[0]) {
		return;
	}
	pid = fork();
	if (pid < 0) {
		perror("dwck: fork");
		return;
	}
	if (pid == 0) {
		char *args[32];
		size_t i;
		(void)setsid();
		for (i = 0U; i < 31U && argv[i] != NULL; i++) {
			args[i] = dup_cstr(argv[i]);
			if (!args[i]) {
				fprintf(stderr, "dwck: unable to allocate launch arguments\n");
				_exit(127);
			}
		}
		args[i] = NULL;
		execvp(args[0], args);
		perror("dwck: execvp");
		_exit(127);
	}
}

static int
parse_desktop_exec(
	const char *command,
	char *storage,
	size_t storage_size,
	char **argv,
	size_t argv_capacity)
{
	size_t length;
	size_t argc = 0U;
	char *src;
	char *dst;

	if (!command || !storage || !argv || argv_capacity < 2U) {
		return -1;
	}
	length = strlen(command);
	if (length >= storage_size) {
		return -1;
	}
	memcpy(storage, command, length + 1U);
	src = storage;
	dst = storage;

	while (*src != '\0') {
		int quoted = 0;

		while (*src != '\0' && isspace((unsigned char)*src)) {
			src++;
		}
		if (*src == '\0') {
			break;
		}
		if (argc + 1U >= argv_capacity) {
			return -1;
		}
		argv[argc++] = dst;
		while (*src != '\0') {
			if (*src == '"') {
				quoted = !quoted;
				src++;
			} else if (*src == '\\' && src[1] != '\0') {
				src++;
				*dst++ = *src++;
			} else if (!quoted && isspace((unsigned char)*src)) {
				src++;
				break;
			} else {
				*dst++ = *src++;
			}
		}
		if (quoted) {
			return -1;
		}
		*dst++ = '\0';
	}
	if (argc == 0U) {
		return -1;
	}
	argv[argc] = NULL;
	return (int)argc;
}

static void
spawn_desktop_exec(const char *command)
{
	char storage[1024];
	char *argv[32];
	pid_t pid;

	if (parse_desktop_exec(command, storage, sizeof(storage), argv, 32U) < 0) {
		fprintf(stderr, "dwck: invalid desktop Exec entry\n");
		return;
	}
	pid = fork();
	if (pid < 0) {
		perror("dwck: fork");
		return;
	}
	if (pid == 0) {
		(void)setsid();
		execvp(argv[0], argv);
		perror("dwck: execvp");
		_exit(127);
	}
}

static void
start_bounce(struct DwckState *app, const char *app_id, int is_launch)
{
	size_t i;
	size_t free_slot = 0U;
	uint64_t oldest = UINT64_MAX;
	uint64_t t = now_ms();

	if (!app_id || !*app_id) {
		return;
	}
	if (is_launch && !enable_launch_bounce) {
		return;
	}
	if (!is_launch && !enable_urgent_bounce) {
		return;
	}

	for (i = 0U; i < 16U; i++) {
		if (app->bounces[i].active && app_id_matches(app->bounces[i].app_id, app_id)) {
			app->bounces[i].start_ms = t;
			app->bounces[i].is_launch = is_launch;
			app->needs_redraw = 1;
			return;
		}
		if (!app->bounces[i].active) {
			free_slot = i;
			oldest = 0ULL;
		} else if (app->bounces[i].start_ms < oldest) {
			oldest = app->bounces[i].start_ms;
			free_slot = i;
		}
	}

	copy_str_bounded(app->bounces[free_slot].app_id, sizeof(app->bounces[free_slot].app_id), app_id);
	app->bounces[free_slot].start_ms = t;
	app->bounces[free_slot].active = 1;
	app->bounces[free_slot].is_launch = is_launch;
	app->needs_redraw = 1;
}

static void
stop_launch_bounce_for(struct DwckState *app, const char *app_id)
{
	size_t i;
	if (!app_id || !*app_id) {
		return;
	}
	for (i = 0U; i < 16U; i++) {
		if (app->bounces[i].active &&
		    app->bounces[i].is_launch &&
		    app_id_matches(app->bounces[i].app_id, app_id)) {
			app->bounces[i].active = 0;
			app->needs_redraw = 1;
		}
	}
}

static double
eval_item_bounce(struct DwckState *app, const char *app_id, uint64_t t_now, int *out_any_active)
{
	size_t i;
	double min_y = 0.0;

	if (!app_id || !*app_id) {
		return 0.0;
	}
	for (i = 0U; i < 16U; i++) {
		uint64_t elapsed;
		double y;
		if (!app->bounces[i].active || !app_id_matches(app->bounces[i].app_id, app_id)) {
			continue;
		}
		elapsed = t_now >= app->bounces[i].start_ms ? (t_now - app->bounces[i].start_ms) : 0ULL;
		if (elapsed >= (uint64_t)bounce_duration_ms) {
			app->bounces[i].active = 0;
			continue;
		}
		*out_any_active = 1;
		y = dwck_bounce_offset_y(elapsed, bounce_duration_ms, bounce_height_px);
		if (y < min_y) {
			min_y = y;
		}
	}
	return min_y;
}

static int
has_overlapping_window(const struct DwckState *app)
{
	const struct DwckToplevel *tl;
	for (tl = app->toplevels; tl != NULL; tl = tl->next) {
		if (!tl->initial_done) {
			continue;
		}
		if (tl->is_minimized || tl->local_minimized) {
			continue;
		}
		if (app->output && !tl->on_dock_output && !tl->is_activated) {
			continue;
		}
		/* On tiling dwl, any mapped unminimized active/tiled/fullscreen window occupies output */
		if (tl->is_fullscreen || tl->is_maximized || tl->is_activated || tl->on_dock_output) {
			return 1;
		}
	}
	return 0;
}

static void
update_visibility_targets(struct DwckState *app, uint64_t t_now)
{
	int want_hide = 0;

	if (app->manual_hidden) {
		app->target_slide_progress = 1.0;
		app->hide_deadline_ms = 0ULL;
		return;
	}

	if (app->pointer_inside || app->menu.open || app->force_reveal) {
		app->target_slide_progress = 0.0;
		app->hide_deadline_ms = 0ULL;
		return;
	}

	if (visibility_mode == DOCK_AUTO_HIDE) {
		want_hide = 1;
	} else if (visibility_mode == DOCK_SMART_HIDE) {
		want_hide = has_overlapping_window(app);
	} else {
		want_hide = 0;
	}

	if (!want_hide) {
		app->target_slide_progress = 0.0;
		app->hide_deadline_ms = 0ULL;
		return;
	}

	if (app->target_slide_progress < 1.0) {
		if (app->hide_deadline_ms == 0ULL) {
			app->hide_deadline_ms = t_now + (uint64_t)hide_delay_ms;
		} else if (t_now >= app->hide_deadline_ms) {
			app->target_slide_progress = 1.0;
			app->hide_deadline_ms = 0ULL;
			app->needs_redraw = 1;
		}
	}
}

/* --- shm buffer management --- */

static void
buffer_release(void *data, struct wl_buffer *wl_buffer)
{
	struct DwckShmBuffer *buf = data;
	(void)wl_buffer;
	buf->busy = 0;
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_release
};

static void
destroy_shm_buffer(struct DwckShmBuffer *buf)
{
	if (buf->wl_buf) {
		wl_buffer_destroy(buf->wl_buf);
		buf->wl_buf = NULL;
	}
	if (buf->data && buf->data != MAP_FAILED && buf->size > 0U) {
		munmap(buf->data, buf->size);
	}
	buf->data = NULL;
	buf->size = 0U;
	buf->width = 0;
	buf->height = 0;
	buf->stride = 0;
	buf->busy = 0;
}

static int
ensure_shm_buffer(struct DwckState *app, struct DwckShmBuffer *buf, int width, int height)
{
	static unsigned int shm_seq = 0U;
	char shm_name[64];
	int fd;
	int stride;
	size_t size;
	void *map;
	struct wl_shm_pool *pool;

	if (buf->wl_buf && buf->width == width && buf->height == height) {
		return 0;
	}
	destroy_shm_buffer(buf);

	stride = width * 4;
	size = (size_t)stride * (size_t)height;

	shm_seq++;
	snprintf(shm_name, sizeof(shm_name), "/dwck-%ld-%u", (long)getpid(), shm_seq);
	fd = shm_open(shm_name, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		return -1;
	}
	shm_unlink(shm_name);

	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}

	map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) {
		close(fd);
		return -1;
	}

	pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
	close(fd);
	if (!pool) {
		munmap(map, size);
		return -1;
	}

	buf->wl_buf = wl_shm_pool_create_buffer(
		pool,
		0,
		width,
		height,
		stride,
		WL_SHM_FORMAT_ARGB8888
	);
	wl_shm_pool_destroy(pool);
	if (!buf->wl_buf) {
		munmap(map, size);
		return -1;
	}

	wl_buffer_add_listener(buf->wl_buf, &buffer_listener, buf);
	buf->data = map;
	buf->size = size;
	buf->width = width;
	buf->height = height;
	buf->stride = stride;
	buf->busy = 0;
	return 0;
}

static struct DwckShmBuffer *
acquire_shm_buffer(struct DwckState *app, int width, int height)
{
	size_t i;
	for (i = 0U; i < 2U; i++) {
		if (!app->buffers[i].busy) {
			if (ensure_shm_buffer(app, &app->buffers[i], width, height) == 0) {
				return &app->buffers[i];
			}
		}
	}
	return NULL;
}

/* --- Assemble dock items & render --- */

static void
rebuild_dock_items(struct DwckState *app, uint64_t t_now, int *out_any_bounce)
{
	size_t pinned_count = sizeof(pinned_apps) / sizeof(pinned_apps[0]);
	size_t count = 0U;
	size_t i;
	struct DwckToplevel *tl;
	int icon_render_px = (int)ceil((double)base_icon_size * magnification_max_scale * 1.5);

	if (icon_render_px < 64) {
		icon_render_px = 64;
	}

	/* 1. Left Section: Pinned Applications */
	for (i = 0U; i < pinned_count && count < DWCK_MAX_ITEMS; i++) {
		struct DwckDockItem *it = &app->items[count];
		const struct DwckDesktopEntry *de;
		memset(it, 0, sizeof(*it));
		it->kind = DWCK_ITEM_PINNED;
		it->section = DWCK_SECTION_PINNED;
		copy_str_bounded(it->app_id, sizeof(it->app_id), pinned_apps[i].app_id);
		copy_str_bounded(it->label, sizeof(it->label), pinned_apps[i].label);
		copy_str_bounded(it->icon_name, sizeof(it->icon_name), pinned_apps[i].icon_name);
		it->pinned_cmd = pinned_apps[i].cmd;

		de = dwck_desktop_db_lookup(&app->desktop_db, it->app_id);
		if (de) {
			if (!it->icon_name[0] && de->icon) {
				copy_str_bounded(it->icon_name, sizeof(it->icon_name), de->icon);
			}
			it->desktop_exec = de->exec_cmd;
		}

		for (tl = app->toplevels; tl != NULL; tl = tl->next) {
			if (!tl->initial_done || !tl->app_id) {
				continue;
			}
			if (show_minimized_windows && (tl->is_minimized || tl->local_minimized)) {
				continue;
			}
			if (app_id_matches(it->app_id, tl->app_id)) {
				if (it->window_count < DWCK_MAX_WIN_PER_ITEM) {
					it->windows[it->window_count] = tl;
				}
				it->window_count++;
				if (tl->is_activated) {
					it->is_active = 1;
				}
			}
		}

		it->bounce_y = eval_item_bounce(app, it->app_id, t_now, out_any_bounce);
		count++;
	}

	/* 2. Middle Section: Dynamic Running Unpinned Apps */
	for (tl = app->toplevels; tl != NULL && count < DWCK_MAX_ITEMS; tl = tl->next) {
		int matched_pinned = 0;
		int grouped = 0;
		const struct DwckDesktopEntry *de;
		struct DwckDockItem *it;
		const char *aid;

		if (!tl->initial_done) {
			continue;
		}
		if (show_minimized_windows && (tl->is_minimized || tl->local_minimized)) {
			continue;
		}
		aid = (tl->app_id && *tl->app_id) ? tl->app_id : "wayland-app";

		for (i = 0U; i < pinned_count; i++) {
			if (app_id_matches(pinned_apps[i].app_id, aid)) {
				matched_pinned = 1;
				break;
			}
		}
		if (matched_pinned) {
			continue;
		}

		for (i = pinned_count; i < count; i++) {
			if (app->items[i].kind == DWCK_ITEM_UNPINNED &&
			    app_id_matches(app->items[i].app_id, aid)) {
				if (app->items[i].window_count < DWCK_MAX_WIN_PER_ITEM) {
					app->items[i].windows[app->items[i].window_count] = tl;
				}
				app->items[i].window_count++;
				if (tl->is_activated) {
					app->items[i].is_active = 1;
				}
				grouped = 1;
				break;
			}
		}
		if (grouped) {
			continue;
		}

		it = &app->items[count];
		memset(it, 0, sizeof(*it));
		it->kind = DWCK_ITEM_UNPINNED;
		it->section = DWCK_SECTION_RUNNING;
		copy_str_bounded(it->app_id, sizeof(it->app_id), aid);

		de = dwck_desktop_db_lookup(&app->desktop_db, aid);
		if (de) {
			copy_str_bounded(it->label, sizeof(it->label), de->name ? de->name : aid);
			copy_str_bounded(it->icon_name, sizeof(it->icon_name), de->icon ? de->icon : aid);
			it->desktop_exec = de->exec_cmd;
		} else {
			copy_str_bounded(
				it->label,
				sizeof(it->label),
				(tl->title && *tl->title) ? tl->title : aid
			);
			copy_str_bounded(it->icon_name, sizeof(it->icon_name), aid);
		}

		it->windows[0] = tl;
		it->window_count = 1U;
		it->is_active = tl->is_activated;
		it->bounce_y = eval_item_bounce(app, it->app_id, t_now, out_any_bounce);
		count++;
	}

	/* 3. Right Utility Section: Minimized Windows + App Grid Trigger */
	if (show_minimized_windows) {
		for (tl = app->toplevels; tl != NULL && count < DWCK_MAX_ITEMS; tl = tl->next) {
			struct DwckDockItem *it;
			const struct DwckDesktopEntry *de;
			const char *aid;

			if (!tl->initial_done || !(tl->is_minimized || tl->local_minimized)) {
				continue;
			}
			aid = (tl->app_id && *tl->app_id) ? tl->app_id : "minimized";
			it = &app->items[count];
			memset(it, 0, sizeof(*it));
			it->kind = DWCK_ITEM_MINIMIZED;
			it->section = DWCK_SECTION_UTILITY;
			copy_str_bounded(it->app_id, sizeof(it->app_id), aid);
			de = dwck_desktop_db_lookup(&app->desktop_db, aid);
			copy_str_bounded(
				it->label,
				sizeof(it->label),
				(tl->title && *tl->title) ? tl->title : (de && de->name ? de->name : aid)
			);
			copy_str_bounded(
				it->icon_name,
				sizeof(it->icon_name),
				(de && de->icon) ? de->icon : aid
			);
			it->windows[0] = tl;
			it->window_count = 1U;
			it->is_minimized = 1;
			count++;
		}
	}

	if (show_app_grid_button && count < DWCK_MAX_ITEMS) {
		struct DwckDockItem *it = &app->items[count];
		memset(it, 0, sizeof(*it));
		it->kind = DWCK_ITEM_APP_GRID;
		it->section = DWCK_SECTION_UTILITY;
		copy_str_bounded(it->app_id, sizeof(it->app_id), "dwck-app-grid");
		copy_str_bounded(it->label, sizeof(it->label), app_grid_label);
		copy_str_bounded(it->icon_name, sizeof(it->icon_name), "view-grid");
		it->pinned_cmd = app_grid_cmd;
		it->bounce_y = eval_item_bounce(app, it->app_id, t_now, out_any_bounce);
		count++;
	}

	app->item_count = count;

	for (i = 0U; i < count; i++) {
		struct DwckRenderItem *ri = &app->render_items[i];
		memset(ri, 0, sizeof(*ri));
		ri->label = app->items[i].label;
		ri->icon_surface = dwck_icon_resolve(
			&app->icon_cache,
			app->items[i].icon_name,
			app->items[i].label,
			icon_themes,
			icon_render_px
		);
		ri->window_count = app->items[i].window_count;
		ri->is_active = app->items[i].is_active;
		ri->is_urgent = app->items[i].is_urgent;
		ri->is_minimized = app->items[i].is_minimized;
		ri->geom.section = app->items[i].section;
		ri->geom.bounce_offset_y = app->items[i].bounce_y;
	}
}

static int
boxes_equal(const struct DwckBox *a, const struct DwckBox *b)
{
	return a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h;
}

static void
update_input_and_exclusive_zone(struct DwckState *app)
{
	struct wl_region *reg;
	int hidden_mode = (app->slide_progress >= 0.98);
	int hotzone = (!app->manual_hidden && hidden_mode) ? 1 : 0;
	struct DwckBox dock_b = hidden_mode ? (struct DwckBox){ 0, 0, 0, 0 } : app->layout.dock_box;
	struct DwckBox menu_b = (app->menu.open && !hidden_mode) ? app->menu.out_box : (struct DwckBox){ 0, 0, 0, 0 };
	int want_excl = (reserve_exclusive_zone && !hidden_mode && visibility_mode == DOCK_ALWAYS_VISIBLE)
		? (base_icon_size + 2 * dock_padding_y + bottom_margin)
		: 0;

	if (want_excl != app->last_exclusive_zone && app->layer_surface) {
		zwlr_layer_surface_v1_set_exclusive_zone(app->layer_surface, want_excl);
		app->last_exclusive_zone = want_excl;
	}

	if (boxes_equal(&dock_b, &app->last_input_dock) &&
	    boxes_equal(&menu_b, &app->last_input_menu) &&
	    hotzone == app->last_input_hotzone) {
		return;
	}

	reg = wl_compositor_create_region(app->compositor);
	if (hotzone) {
		int hz_h = hotzone_height_px > 1 ? hotzone_height_px : 2;
		int hz_w = app->layout.dock_box.w > 120 ? app->layout.dock_box.w : 320;
		int hz_x = (app->surface_width - hz_w) / 2;
		wl_region_add(reg, hz_x, app->surface_height - hz_h, hz_w, hz_h);
	} else if (!app->manual_hidden && dock_b.w > 0 && dock_b.h > 0) {
		/* Include upward magnification headroom on hovered dock strip */
		int extra_top = (int)ceil((double)base_icon_size * (magnification_max_scale - 1.0)) + 6;
		int ry = dock_b.y - (app->pointer_inside ? extra_top : 0);
		int rh = dock_b.h + (app->pointer_inside ? extra_top : 0);
		if (ry < 0) {
			rh += ry;
			ry = 0;
		}
		wl_region_add(reg, dock_b.x, ry, dock_b.w, rh);
		if (menu_b.w > 0 && menu_b.h > 0) {
			wl_region_add(reg, menu_b.x, menu_b.y, menu_b.w, menu_b.h);
		}
	}

	wl_surface_set_input_region(app->surface, reg);
	wl_region_destroy(reg);

	app->last_input_dock = dock_b;
	app->last_input_menu = menu_b;
	app->last_input_hotzone = hotzone;
}

static void frame_handle_done(void *data, struct wl_callback *cb, uint32_t cb_time);

static const struct wl_callback_listener frame_listener = {
	.done = frame_handle_done
};

static int
is_animating(const struct DwckState *app, int any_bounce)
{
	if (any_bounce) {
		return 1;
	}
	if (fabs(app->hover_blend - app->target_hover_blend) > 0.002) {
		return 1;
	}
	if (fabs(app->slide_progress - app->target_slide_progress) > 0.002) {
		return 1;
	}
	return 0;
}

static void
render_and_commit(struct DwckState *app)
{
	uint64_t t_now;
	double dt_sec;
	int any_bounce = 0;
	struct DwckShmBuffer *buf;
	struct DwckItemGeometry geoms[DWCK_MAX_ITEMS];
	struct DwckLayoutParams lp;
	struct DwckRenderTheme rt;
	cairo_surface_t *csurf;
	cairo_t *cr;
	size_t i;

	if (!app->configured || !app->surface || !app->shm) {
		return;
	}

	t_now = now_ms();
	dt_sec = (app->last_tick_ms > 0ULL && t_now > app->last_tick_ms)
		? ((double)(t_now - app->last_tick_ms) / 1000.0)
		: (1.0 / 60.0);
	if (dt_sec > 0.1) {
		dt_sec = 0.1;
	}
	app->last_tick_ms = t_now;

	update_visibility_targets(app, t_now);

	app->hover_blend = dwck_step_towards(app->hover_blend, app->target_hover_blend, dt_sec, 22.0);
	{
		double slide_speed = show_slide_duration_ms > 0U
			? (1000.0 / (double)show_slide_duration_ms) * 4.2
			: 24.0;
		app->slide_progress = dwck_step_towards(
			app->slide_progress,
			app->target_slide_progress,
			dt_sec,
			slide_speed
		);
	}

	rebuild_dock_items(app, t_now, &any_bounce);

	for (i = 0U; i < app->item_count; i++) {
		geoms[i] = app->render_items[i].geom;
	}

	memset(&lp, 0, sizeof(lp));
	lp.surface_width = app->surface_width;
	lp.surface_height = app->surface_height;
	lp.base_icon_size = base_icon_size;
	lp.icon_spacing = icon_spacing;
	lp.dock_padding_x = dock_padding_x;
	lp.dock_padding_y = dock_padding_y;
	lp.bottom_margin = bottom_margin;
	lp.separator_width = separator_width;
	lp.separator_margin_x = separator_margin_x;
	lp.enable_magnification = enable_magnification && !app->menu.open;
	lp.magnification_max_scale = magnification_max_scale;
	lp.magnification_sigma_px = magnification_sigma_px;
	lp.hover_blend = app->menu.open ? 0.0 : app->hover_blend;
	lp.cursor_x = app->pointer_x;
	lp.slide_progress = dwck_cubic_ease_out(app->slide_progress);

	dwck_compute_layout(&lp, geoms, app->item_count, &app->layout);
	for (i = 0U; i < app->item_count; i++) {
		app->render_items[i].geom = geoms[i];
	}

	buf = acquire_shm_buffer(app, app->surface_width, app->surface_height);
	if (!buf) {
		return;
	}

	memset(&rt, 0, sizeof(rt));
	rt.corner_radius = corner_radius;
	rt.border_width = border_width;
	rt.separator_width = separator_width;
	rt.bg_color = bg_color;
	rt.border_color = border_color;
	rt.active_border_color = active_border_color;
	rt.separator_color = separator_color;
	rt.tooltip_bg_color = tooltip_bg_color;
	rt.tooltip_border_color = tooltip_border_color;
	rt.tooltip_text_color = tooltip_text_color;
	rt.menu_bg_color = menu_bg_color;
	rt.menu_hover_bg_color = menu_hover_bg_color;
	rt.menu_border_color = menu_border_color;
	rt.menu_text_color = menu_text_color;
	rt.indicator_style = indicator_style;
	rt.indicator_color = indicator_color;
	rt.active_indicator_color = active_indicator_color;
	rt.urgent_indicator_color = urgent_indicator_color;
	rt.indicator_size = indicator_size;
	rt.indicator_offset = indicator_offset;
	rt.font_family = font_family;
	rt.tooltip_font_size = tooltip_font_size;
	rt.enable_hover_tooltip = enable_hover_tooltip;

	csurf = cairo_image_surface_create_for_data(
		(unsigned char *)buf->data,
		CAIRO_FORMAT_ARGB32,
		buf->width,
		buf->height,
		buf->stride
	);
	cr = cairo_create(csurf);

	dwck_render_frame(
		cr,
		buf->width,
		buf->height,
		&rt,
		app->render_items,
		app->item_count,
		&app->layout,
		&app->menu
	);

	cairo_surface_flush(csurf);
	cairo_destroy(cr);
	cairo_surface_destroy(csurf);

	update_input_and_exclusive_zone(app);

	/* Strictly request wl_surface_frame ONLY while animating (0% idle CPU when settled) */
	if (is_animating(app, any_bounce) && !app->frame_cb) {
		app->frame_cb = wl_surface_frame(app->surface);
		wl_callback_add_listener(app->frame_cb, &frame_listener, app);
	}

	buf->busy = 1;
	wl_surface_attach(app->surface, buf->wl_buf, 0, 0);
	wl_surface_damage_buffer(app->surface, 0, 0, buf->width, buf->height);
	wl_surface_commit(app->surface);
	app->needs_redraw = 0;
}

static void
frame_handle_done(void *data, struct wl_callback *cb, uint32_t cb_time)
{
	struct DwckState *app = data;
	(void)cb_time;
	if (cb) {
		wl_callback_destroy(cb);
	}
	app->frame_cb = NULL;
	render_and_commit(app);
}

/* --- Item launch & click actions --- */

static void
launch_item_instance(struct DwckState *app, const struct DwckDockItem *it)
{
	if (it->pinned_cmd && it->pinned_cmd[0]) {
		spawn_argv(it->pinned_cmd);
		if (it->kind != DWCK_ITEM_APP_GRID) {
			start_bounce(app, it->app_id, 1);
		}
	} else if (it->desktop_exec && *it->desktop_exec) {
		spawn_desktop_exec(it->desktop_exec);
		start_bounce(app, it->app_id, 1);
	}
}

static void
activate_toplevel(struct DwckState *app, struct DwckToplevel *tl)
{
	if (!tl || !tl->handle) {
		return;
	}
	if (tl->is_minimized || tl->local_minimized) {
		tl->local_minimized = 0;
		zwlr_foreign_toplevel_handle_v1_unset_minimized(tl->handle);
	}
	if (app->seat) {
		zwlr_foreign_toplevel_handle_v1_activate(tl->handle, app->seat);
	}
}

static void
minimize_toplevel(struct DwckToplevel *tl)
{
	if (!tl || !tl->handle) {
		return;
	}
	tl->local_minimized = 1;
	zwlr_foreign_toplevel_handle_v1_set_minimized(tl->handle);
}

static void
handle_left_click_item(struct DwckState *app, size_t idx)
{
	struct DwckDockItem *it;

	if (idx >= app->item_count) {
		return;
	}
	it = &app->items[idx];

	if (it->kind == DWCK_ITEM_APP_GRID) {
		launch_item_instance(app, it);
		return;
	}

	if (it->kind == DWCK_ITEM_MINIMIZED && it->window_count > 0U) {
		activate_toplevel(app, it->windows[0]);
		app->needs_redraw = 1;
		return;
	}

	if (it->window_count == 0U) {
		launch_item_instance(app, it);
		return;
	}

	switch (multi_window_click_action) {
	case CLICK_NEW_INSTANCE:
		launch_item_instance(app, it);
		break;
	case CLICK_MINIMIZE_TOGGLE: {
		struct DwckToplevel *tl = it->windows[0];
		if (tl->is_activated && !(tl->is_minimized || tl->local_minimized)) {
			minimize_toplevel(tl);
		} else {
			activate_toplevel(app, tl);
		}
		app->needs_redraw = 1;
		break;
	}
	case CLICK_CYCLE_WINDOWS:
	default: {
		uint32_t cap = it->window_count < DWCK_MAX_WIN_PER_ITEM ? it->window_count : DWCK_MAX_WIN_PER_ITEM;
		uint32_t pick = 0U;
		uint32_t w;
		int found_active = -1;
		for (w = 0U; w < cap; w++) {
			if (it->windows[w]->is_activated) {
				found_active = (int)w;
				break;
			}
		}
		if (found_active >= 0 && cap > 1U) {
			pick = ((uint32_t)found_active + 1U) % cap;
		} else if (cap > 1U) {
			app->cycle_cursor = (app->cycle_cursor + 1U) % cap;
			pick = app->cycle_cursor;
		}
		activate_toplevel(app, it->windows[pick]);
		app->needs_redraw = 1;
		break;
	}
	}
}

static void
open_context_menu_for_item(struct DwckState *app, size_t idx)
{
	const struct DwckDockItem *it;
	const struct DwckRenderItem *ri;
	size_t r = 0U;

	if (!enable_right_click_menu || idx >= app->item_count) {
		return;
	}
	it = &app->items[idx];
	ri = &app->render_items[idx];

	if (it->kind == DWCK_ITEM_APP_GRID) {
		return;
	}

	memset(&app->menu, 0, sizeof(app->menu));
	app->menu.open = 1;
	app->menu.hovered_row = -1;
	app->menu.anchor_center_x = ri->geom.draw_x + 0.5 * ri->geom.draw_size;
	app->menu.anchor_top_y = (double)app->layout.dock_box.y;
	app->menu_target_item = (int)idx;

	app->menu.rows[r].label = "New Window";
	app->menu.rows[r].action = DWCK_MENU_NEW_WINDOW;
	app->menu.rows[r].enabled = ((it->pinned_cmd && it->pinned_cmd[0]) || (it->desktop_exec && *it->desktop_exec)) ? 1 : 0;
	r++;

	app->menu.rows[r].label = it->is_minimized
		? "Restore Window"
		: (it->is_active ? "Minimize Window" : "Focus Window");
	app->menu.rows[r].action = DWCK_MENU_FOCUS_MINIMIZE;
	app->menu.rows[r].enabled = it->window_count > 0U ? 1 : 0;
	r++;

	app->menu.rows[r].label = "Close Window";
	app->menu.rows[r].action = DWCK_MENU_CLOSE_WINDOW;
	app->menu.rows[r].enabled = it->window_count > 0U ? 1 : 0;
	r++;

	app->menu.row_count = r;
	app->needs_redraw = 1;
}

static void
execute_context_menu_row(struct DwckState *app, int row_idx)
{
	struct DwckDockItem *it;
	enum DwckMenuAction act;

	if (row_idx < 0 || (size_t)row_idx >= app->menu.row_count) {
		return;
	}
	if (app->menu_target_item < 0 || (size_t)app->menu_target_item >= app->item_count) {
		return;
	}
	it = &app->items[(size_t)app->menu_target_item];
	act = app->menu.rows[(size_t)row_idx].action;

	switch (act) {
	case DWCK_MENU_NEW_WINDOW:
		launch_item_instance(app, it);
		break;
	case DWCK_MENU_FOCUS_MINIMIZE:
		if (it->window_count > 0U) {
			struct DwckToplevel *tl = it->windows[0];
			if (it->is_minimized || !tl->is_activated) {
				activate_toplevel(app, tl);
			} else {
				minimize_toplevel(tl);
			}
		}
		break;
	case DWCK_MENU_CLOSE_WINDOW:
		if (it->window_count > 0U && it->windows[0]->handle) {
			zwlr_foreign_toplevel_handle_v1_close(it->windows[0]->handle);
		}
		break;
	}
}

static int
hit_test_item_at(const struct DwckState *app, double x, double y)
{
	size_t i;
	for (i = 0U; i < app->item_count; i++) {
		const struct DwckItemGeometry *g = &app->render_items[i].geom;
		double half_gap = 0.5 * (double)icon_spacing;
		if (x >= (g->draw_x - half_gap) &&
		    x <= (g->draw_x + g->draw_size + half_gap) &&
		    y >= (g->draw_y - 8.0) &&
		    y <= ((double)(app->layout.dock_box.y + app->layout.dock_box.h))) {
			return (int)i;
		}
	}
	return -1;
}

/* --- Wayland pointer listeners --- */

static void
pointer_handle_enter(
	void *data,
	struct wl_pointer *wl_pointer,
	uint32_t serial,
	struct wl_surface *surface,
	wl_fixed_t sx,
	wl_fixed_t sy)
{
	struct DwckState *app = data;
	struct wl_cursor_image *image;
	struct wl_buffer *buffer;

	if (surface != app->surface) {
		return;
	}
	if (app->cursor && app->cursor_surface && app->cursor->image_count > 0U) {
		image = app->cursor->images[0];
		buffer = wl_cursor_image_get_buffer(image);
		if (buffer) {
			wl_pointer_set_cursor(
				wl_pointer,
				serial,
				app->cursor_surface,
				(int32_t)image->hotspot_x,
				(int32_t)image->hotspot_y
			);
			wl_surface_attach(app->cursor_surface, buffer, 0, 0);
			wl_surface_damage(
				app->cursor_surface,
				0,
				0,
				(int32_t)image->width,
				(int32_t)image->height
			);
			wl_surface_commit(app->cursor_surface);
		}
	}
	app->pointer_inside = 1;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	app->target_hover_blend = enable_magnification ? 1.0 : 0.1;
	if (!app->manual_hidden) {
		app->target_slide_progress = 0.0;
		app->hide_deadline_ms = 0ULL;
	}
	app->needs_redraw = 1;
}

static void
pointer_handle_leave(
	void *data,
	struct wl_pointer *wl_pointer,
	uint32_t serial,
	struct wl_surface *surface)
{
	struct DwckState *app = data;
	(void)wl_pointer;
	(void)serial;
	if (surface != app->surface) {
		return;
	}
	app->pointer_inside = 0;
	app->force_reveal = 0;
	app->target_hover_blend = 0.0;
	if (app->menu.open) {
		app->menu.hovered_row = -1;
	}
	app->needs_redraw = 1;
}

static void
pointer_handle_motion(
	void *data,
	struct wl_pointer *wl_pointer,
	uint32_t time_ms,
	wl_fixed_t sx,
	wl_fixed_t sy)
{
	struct DwckState *app = data;
	(void)wl_pointer;
	(void)time_ms;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	if (app->menu.open) {
		int hr = dwck_popup_menu_hit_row(&app->menu, app->pointer_x, app->pointer_y);
		if (hr != app->menu.hovered_row) {
			app->menu.hovered_row = hr;
			app->needs_redraw = 1;
		}
		return;
	}
	app->needs_redraw = 1;
}

static void
pointer_handle_button(
	void *data,
	struct wl_pointer *wl_pointer,
	uint32_t serial,
	uint32_t time_ms,
	uint32_t button,
	uint32_t state)
{
	struct DwckState *app = data;
	int hit_idx;
	(void)wl_pointer;
	(void)time_ms;

	if (state != WL_POINTER_BUTTON_STATE_PRESSED) {
		return;
	}
	app->last_button_serial = serial;

	if (app->menu.open) {
		int row = dwck_popup_menu_hit_row(&app->menu, app->pointer_x, app->pointer_y);
		if (button == DWCK_BTN_LEFT && row >= 0) {
			execute_context_menu_row(app, row);
		}
		app->menu.open = 0;
		app->needs_redraw = 1;
		return;
	}

	hit_idx = hit_test_item_at(app, app->pointer_x, app->pointer_y);
	if (hit_idx < 0) {
		return;
	}

	if (button == DWCK_BTN_LEFT) {
		handle_left_click_item(app, (size_t)hit_idx);
	} else if (button == DWCK_BTN_RIGHT) {
		open_context_menu_for_item(app, (size_t)hit_idx);
	}
}

static void
pointer_handle_axis(
	void *data,
	struct wl_pointer *wl_pointer,
	uint32_t time_ms,
	uint32_t axis,
	wl_fixed_t value)
{
	(void)data;
	(void)wl_pointer;
	(void)time_ms;
	(void)axis;
	(void)value;
}

static void
pointer_handle_frame(void *data, struct wl_pointer *wl_pointer)
{
	(void)data;
	(void)wl_pointer;
}

static void
pointer_handle_axis_source(void *data, struct wl_pointer *wl_pointer, uint32_t source)
{
	(void)data;
	(void)wl_pointer;
	(void)source;
}

static void
pointer_handle_axis_stop(void *data, struct wl_pointer *wl_pointer, uint32_t time_ms, uint32_t axis)
{
	(void)data;
	(void)wl_pointer;
	(void)time_ms;
	(void)axis;
}

static void
pointer_handle_axis_discrete(void *data, struct wl_pointer *wl_pointer, uint32_t axis, int32_t discrete)
{
	(void)data;
	(void)wl_pointer;
	(void)axis;
	(void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_handle_enter,
	.leave = pointer_handle_leave,
	.motion = pointer_handle_motion,
	.button = pointer_handle_button,
	.axis = pointer_handle_axis,
	.frame = pointer_handle_frame,
	.axis_source = pointer_handle_axis_source,
	.axis_stop = pointer_handle_axis_stop,
	.axis_discrete = pointer_handle_axis_discrete
};

/* --- Seat & Output listeners --- */

static void
seat_handle_capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
	struct DwckState *app = data;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(app->pointer, &pointer_listener, app);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
		wl_pointer_destroy(app->pointer);
		app->pointer = NULL;
	}
}

static void
seat_handle_name(void *data, struct wl_seat *seat, const char *name)
{
	(void)data;
	(void)seat;
	(void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_handle_capabilities,
	.name = seat_handle_name
};

static void
output_handle_geometry(
	void *data,
	struct wl_output *wl_output,
	int32_t x,
	int32_t y,
	int32_t phys_w,
	int32_t phys_h,
	int32_t subpixel,
	const char *make,
	const char *model,
	int32_t transform)
{
	(void)data;
	(void)wl_output;
	(void)x;
	(void)y;
	(void)phys_w;
	(void)phys_h;
	(void)subpixel;
	(void)make;
	(void)model;
	(void)transform;
}

static void
output_handle_mode(
	void *data,
	struct wl_output *wl_output,
	uint32_t flags,
	int32_t width,
	int32_t height,
	int32_t refresh)
{
	struct DwckState *app = data;
	(void)wl_output;
	(void)height;
	(void)refresh;
	if ((flags & WL_OUTPUT_MODE_CURRENT) && width > 0) {
		app->output_width = width;
	}
}

static void
output_handle_done(void *data, struct wl_output *wl_output)
{
	(void)data;
	(void)wl_output;
}

static void
output_handle_scale(void *data, struct wl_output *wl_output, int32_t factor)
{
	(void)data;
	(void)wl_output;
	(void)factor;
}

static const struct wl_output_listener output_listener = {
	.geometry = output_handle_geometry,
	.mode = output_handle_mode,
	.done = output_handle_done,
	.scale = output_handle_scale
};

/* --- Foreign toplevel listeners --- */

static void
toplevel_destroy(struct DwckToplevel *tl)
{
	if (!tl) {
		return;
	}
	if (tl->handle) {
		zwlr_foreign_toplevel_handle_v1_destroy(tl->handle);
		tl->handle = NULL;
	}
	free(tl->app_id);
	free(tl->title);
	free(tl);
}

static void
tl_handle_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title)
{
	struct DwckToplevel *tl = data;
	(void)h;
	free(tl->title);
	tl->title = dup_cstr(title);
}

static void
tl_handle_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *app_id)
{
	struct DwckToplevel *tl = data;
	(void)h;
	free(tl->app_id);
	tl->app_id = dup_cstr(app_id);
}

static void
tl_handle_output_enter(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *output)
{
	struct DwckToplevel *tl = data;
	(void)h;
	if (!tl->app->output || output == tl->app->output) {
		tl->on_dock_output = 1;
	}
}

static void
tl_handle_output_leave(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *output)
{
	struct DwckToplevel *tl = data;
	(void)h;
	if (output == tl->app->output) {
		tl->on_dock_output = 0;
	}
}

static void
tl_handle_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *state)
{
	struct DwckToplevel *tl = data;
	uint32_t *entry;
	size_t count = state->size / sizeof(uint32_t);
	size_t i;
	(void)h;

	tl->pending_activated = 0;
	tl->pending_minimized = 0;
	tl->pending_maximized = 0;
	tl->pending_fullscreen = 0;

	entry = state->data;
	for (i = 0U; i < count; i++) {
		switch (entry[i]) {
		case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED:
			tl->pending_activated = 1;
			break;
		case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED:
			tl->pending_minimized = 1;
			break;
		case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED:
			tl->pending_maximized = 1;
			break;
		case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN:
			tl->pending_fullscreen = 1;
			break;
		default:
			break;
		}
	}
}

static void
tl_handle_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h)
{
	struct DwckToplevel *tl = data;
	struct DwckState *app = tl->app;
	(void)h;

	tl->is_activated = tl->pending_activated;
	tl->is_minimized = tl->pending_minimized;
	tl->is_maximized = tl->pending_maximized;
	tl->is_fullscreen = tl->pending_fullscreen;
	if (tl->is_activated) {
		tl->local_minimized = 0;
	}

	if (!tl->initial_done) {
		tl->initial_done = 1;
		/* Stop launch bounce early once the launched window maps */
		if (tl->app_id) {
			stop_launch_bounce_for(app, tl->app_id);
			if (!tl->is_activated && enable_urgent_bounce) {
				start_bounce(app, tl->app_id, 0);
			}
		}
	}
	app->needs_redraw = 1;
}

static void
tl_handle_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h)
{
	struct DwckToplevel *tl = data;
	struct DwckState *app = tl->app;
	struct DwckToplevel **pp;
	(void)h;

	for (pp = &app->toplevels; *pp != NULL; pp = &(*pp)->next) {
		if (*pp == tl) {
			*pp = tl->next;
			break;
		}
	}
	toplevel_destroy(tl);
	if (app->menu.open) {
		app->menu.open = 0;
	}
	app->needs_redraw = 1;
}

static void
tl_handle_parent(
	void *data,
	struct zwlr_foreign_toplevel_handle_v1 *h,
	struct zwlr_foreign_toplevel_handle_v1 *parent)
{
	(void)data;
	(void)h;
	(void)parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener toplevel_handle_listener = {
	.title = tl_handle_title,
	.app_id = tl_handle_app_id,
	.output_enter = tl_handle_output_enter,
	.output_leave = tl_handle_output_leave,
	.state = tl_handle_state,
	.done = tl_handle_done,
	.closed = tl_handle_closed,
	.parent = tl_handle_parent
};

static void
toplevel_mgr_handle_toplevel(
	void *data,
	struct zwlr_foreign_toplevel_manager_v1 *mgr,
	struct zwlr_foreign_toplevel_handle_v1 *handle)
{
	struct DwckState *app = data;
	struct DwckToplevel *tl = calloc(1U, sizeof(*tl));
	(void)mgr;
	if (!tl) {
		return;
	}
	tl->app = app;
	tl->handle = handle;
	tl->on_dock_output = 1;
	tl->next = app->toplevels;
	app->toplevels = tl;
	zwlr_foreign_toplevel_handle_v1_add_listener(handle, &toplevel_handle_listener, tl);
}

static void
toplevel_mgr_handle_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *mgr)
{
	(void)data;
	(void)mgr;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener toplevel_mgr_listener = {
	.toplevel = toplevel_mgr_handle_toplevel,
	.finished = toplevel_mgr_handle_finished
};

/* --- Layer Surface listeners --- */

static void
layer_surface_handle_configure(
	void *data,
	struct zwlr_layer_surface_v1 *surface,
	uint32_t serial,
	uint32_t width,
	uint32_t height)
{
	struct DwckState *app = data;
	if (width > 0U) {
		app->surface_width = (int)width;
	}
	if (height > 0U) {
		app->surface_height = (int)height;
	}
	zwlr_layer_surface_v1_ack_configure(surface, serial);
	app->configured = 1;
	app->needs_redraw = 1;
	render_and_commit(app);
}

static void
layer_surface_handle_closed(void *data, struct zwlr_layer_surface_v1 *surface)
{
	struct DwckState *app = data;
	(void)surface;
	app->running = 0;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_handle_configure,
	.closed = layer_surface_handle_closed
};

/* --- Registry listeners --- */

static void
registry_handle_global(
	void *data,
	struct wl_registry *registry,
	uint32_t name,
	const char *interface,
	uint32_t version)
{
	struct DwckState *app = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		uint32_t v = version < 4U ? version : 4U;
		app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, v);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1U);
	} else if (strcmp(interface, wl_seat_interface.name) == 0 && !app->seat) {
		uint32_t v = version < 5U ? version : 5U;
		app->seat = wl_registry_bind(registry, name, &wl_seat_interface, v);
		wl_seat_add_listener(app->seat, &seat_listener, app);
	} else if (strcmp(interface, wl_output_interface.name) == 0 && !app->output) {
		uint32_t v = version < 2U ? version : 2U;
		app->output = wl_registry_bind(registry, name, &wl_output_interface, v);
		wl_output_add_listener(app->output, &output_listener, app);
	} else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
		uint32_t v = version < 2U ? version : 2U;
		app->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, v);
	} else if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
		uint32_t v = version < 3U ? version : 3U;
		app->toplevel_mgr = wl_registry_bind(
			registry,
			name,
			&zwlr_foreign_toplevel_manager_v1_interface,
			v
		);
		zwlr_foreign_toplevel_manager_v1_add_listener(app->toplevel_mgr, &toplevel_mgr_listener, app);
	}
}

static void
registry_handle_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_handle_global,
	.global_remove = registry_handle_global_remove
};

/* --- Initialization, Event Loop & Teardown --- */

static int
setup_signals(void)
{
	struct sigaction sa;
	struct sigaction sa_chld;
	int flags;

	if (pipe(g_sig_pipe) != 0) {
		return -1;
	}
	flags = fcntl(g_sig_pipe[0], F_GETFL, 0);
	if (flags >= 0) {
		(void)fcntl(g_sig_pipe[0], F_SETFL, flags | O_NONBLOCK);
	}
	flags = fcntl(g_sig_pipe[1], F_GETFL, 0);
	if (flags >= 0) {
		(void)fcntl(g_sig_pipe[1], F_SETFL, flags | O_NONBLOCK);
	}

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = sig_handler;
	sa.sa_flags = SA_RESTART;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGUSR1, &sa, NULL) != 0 ||
	    sigaction(SIGINT, &sa, NULL) != 0 ||
	    sigaction(SIGTERM, &sa, NULL) != 0) {
		return -1;
	}

	memset(&sa_chld, 0, sizeof(sa_chld));
	sa_chld.sa_handler = SIG_DFL;
	sa_chld.sa_flags = SA_NOCLDWAIT;
	sigemptyset(&sa_chld.sa_mask);
	(void)sigaction(SIGCHLD, &sa_chld, NULL);

	return 0;
}

static void
handle_signal_bytes(struct DwckState *app)
{
	char buf[16];
	ssize_t n;

	while ((n = read(g_sig_pipe[0], buf, sizeof(buf))) > 0) {
		ssize_t i;
		for (i = 0; i < n; i++) {
			if (buf[i] == 'Q') {
				app->running = 0;
			} else if (buf[i] == 'U') {
				/* SIGUSR1 toggles dock visibility cleanly */
				if (app->target_slide_progress > 0.5 || app->manual_hidden) {
					app->manual_hidden = 0;
					app->force_reveal = 1;
					app->target_slide_progress = 0.0;
					app->hide_deadline_ms = 0ULL;
				} else {
					app->manual_hidden = 1;
					app->force_reveal = 0;
					app->menu.open = 0;
					app->target_slide_progress = 1.0;
				}
				app->needs_redraw = 1;
			}
		}
	}
}

static int
compute_poll_timeout_ms(const struct DwckState *app)
{
	uint64_t t_now;

	if (app->hide_deadline_ms == 0ULL) {
		return -1;
	}
	t_now = now_ms();
	if (t_now >= app->hide_deadline_ms) {
		return 0;
	}
	if ((app->hide_deadline_ms - t_now) > 60000ULL) {
		return 60000;
	}
	return (int)(app->hide_deadline_ms - t_now);
}

static void
cleanup_app(struct DwckState *app)
{
	size_t i;

	if (app->frame_cb) {
		wl_callback_destroy(app->frame_cb);
		app->frame_cb = NULL;
	}
	for (i = 0U; i < 2U; i++) {
		destroy_shm_buffer(&app->buffers[i]);
	}
	while (app->toplevels) {
		struct DwckToplevel *next = app->toplevels->next;
		toplevel_destroy(app->toplevels);
		app->toplevels = next;
	}
	if (app->toplevel_mgr) {
		zwlr_foreign_toplevel_manager_v1_stop(app->toplevel_mgr);
		zwlr_foreign_toplevel_manager_v1_destroy(app->toplevel_mgr);
		app->toplevel_mgr = NULL;
	}
	if (app->layer_surface) {
		zwlr_layer_surface_v1_destroy(app->layer_surface);
		app->layer_surface = NULL;
	}
	if (app->surface) {
		wl_surface_destroy(app->surface);
		app->surface = NULL;
	}
	if (app->layer_shell) {
		zwlr_layer_shell_v1_destroy(app->layer_shell);
		app->layer_shell = NULL;
	}
	if (app->pointer) {
		wl_pointer_destroy(app->pointer);
		app->pointer = NULL;
	}
	if (app->cursor_surface) {
		wl_surface_destroy(app->cursor_surface);
		app->cursor_surface = NULL;
	}
	if (app->cursor_theme) {
		wl_cursor_theme_destroy(app->cursor_theme);
		app->cursor_theme = NULL;
		app->cursor = NULL;
	}
	if (app->seat) {
		wl_seat_destroy(app->seat);
		app->seat = NULL;
	}
	if (app->output) {
		wl_output_destroy(app->output);
		app->output = NULL;
	}
	if (app->shm) {
		wl_shm_destroy(app->shm);
		app->shm = NULL;
	}
	if (app->compositor) {
		wl_compositor_destroy(app->compositor);
		app->compositor = NULL;
	}
	if (app->registry) {
		wl_registry_destroy(app->registry);
		app->registry = NULL;
	}
	if (app->display) {
		wl_display_disconnect(app->display);
		app->display = NULL;
	}
	dwck_icon_cache_clear(&app->icon_cache);
	dwck_desktop_db_free(&app->desktop_db);
	cairo_debug_reset_static_data();
	FcFini();

	if (g_sig_pipe[0] >= 0) {
		close(g_sig_pipe[0]);
		g_sig_pipe[0] = -1;
	}
	if (g_sig_pipe[1] >= 0) {
		close(g_sig_pipe[1]);
		g_sig_pipe[1] = -1;
	}
}

int
main(int argc, char **argv)
{
	struct DwckState app;
	int headroom_height;

	if (argc > 1 && (strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "--version") == 0)) {
		puts("dwck 0.1.0 (ISC)");
		return 0;
	}

	memset(&app, 0, sizeof(app));
	app.last_input_hotzone = -1;
	app.last_exclusive_zone = -1;
	app.menu_target_item = -1;
	app.running = 1;

	if (visibility_mode == DOCK_AUTO_HIDE) {
		app.slide_progress = 1.0;
		app.target_slide_progress = 1.0;
	}

	if (setup_signals() != 0) {
		fprintf(stderr, "dwck: failed to initialize POSIX signal pipe\n");
		return 1;
	}

	dwck_desktop_db_init(&app.desktop_db);
	dwck_desktop_db_load_defaults(&app.desktop_db);
	dwck_icon_cache_init(&app.icon_cache);

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "dwck: unable to connect to Wayland display\n");
		cleanup_app(&app);
		return 1;
	}

	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, &app);
	wl_display_roundtrip(app.display);
	/* Second roundtrip receives initial output modes, seat caps, and existing toplevels */
	wl_display_roundtrip(app.display);

	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "dwck: compositor missing wl_compositor, wl_shm, or wlr-layer-shell\n");
		cleanup_app(&app);
		return 1;
	}

	app.cursor_theme = wl_cursor_theme_load(NULL, 24, app.shm);
	if (app.cursor_theme) {
		app.cursor = wl_cursor_theme_get_cursor(app.cursor_theme, "left_ptr");
		if (app.cursor) {
			app.cursor_surface = wl_compositor_create_surface(app.compositor);
		}
	}
	if (!app.cursor_theme || !app.cursor || !app.cursor_surface) {
		fprintf(stderr, "dwck: unable to load the system left_ptr cursor\n");
	}

	app.surface_width = app.output_width > 320 ? app.output_width : 1280;
	headroom_height = bottom_margin + 2 * dock_padding_y
		+ (int)ceil((double)base_icon_size * magnification_max_scale)
		+ (int)ceil(bounce_height_px) + 124;
	app.surface_height = headroom_height;

	app.surface = wl_compositor_create_surface(app.compositor);
	app.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		app.layer_shell,
		app.surface,
		app.output,
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		"dwck"
	);

	zwlr_layer_surface_v1_set_size(
		app.layer_surface,
		(uint32_t)app.surface_width,
		(uint32_t)app.surface_height
	);
	zwlr_layer_surface_v1_set_anchor(app.layer_surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
	zwlr_layer_surface_v1_set_exclusive_zone(app.layer_surface, 0);
	zwlr_layer_surface_v1_set_keyboard_interactivity(
		app.layer_surface,
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE
	);
	zwlr_layer_surface_v1_add_listener(app.layer_surface, &layer_surface_listener, &app);

	wl_surface_commit(app.surface);
	wl_display_roundtrip(app.display);

	while (app.running) {
		struct pollfd pfds[2];
		int timeout_ms;
		int poll_rc;

		while (wl_display_prepare_read(app.display) != 0) {
			if (wl_display_dispatch_pending(app.display) < 0) {
				app.running = 0;
				break;
			}
		}
		if (!app.running) {
			break;
		}

		if (app.needs_redraw && !app.frame_cb) {
			render_and_commit(&app);
		}

		if (wl_display_flush(app.display) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(app.display);
			break;
		}

		pfds[0].fd = wl_display_get_fd(app.display);
		pfds[0].events = POLLIN;
		pfds[0].revents = 0;

		pfds[1].fd = g_sig_pipe[0];
		pfds[1].events = POLLIN;
		pfds[1].revents = 0;

		timeout_ms = compute_poll_timeout_ms(&app);
		poll_rc = poll(pfds, 2U, timeout_ms);

		if (poll_rc < 0) {
			wl_display_cancel_read(app.display);
			if (errno == EINTR) {
				handle_signal_bytes(&app);
				continue;
			}
			break;
		}

		if (pfds[0].revents & (POLLIN | POLLERR | POLLHUP)) {
			if (wl_display_read_events(app.display) < 0) {
				break;
			}
			if (wl_display_dispatch_pending(app.display) < 0) {
				break;
			}
		} else {
			wl_display_cancel_read(app.display);
		}

		if (pfds[1].revents & POLLIN) {
			handle_signal_bytes(&app);
		}

		/* Check if pending auto/smart-hide timer expired */
		if (app.hide_deadline_ms > 0ULL && now_ms() >= app.hide_deadline_ms) {
			update_visibility_targets(&app, now_ms());
		}

		if (app.needs_redraw && !app.frame_cb) {
			render_and_commit(&app);
		}
	}

	cleanup_app(&app);
	return 0;
}
