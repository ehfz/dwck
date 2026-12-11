/* SPDX-License-Identifier: ISC */

#include "desktop.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *
dwck_strdup(const char *s)
{
	size_t len;
	char *copy;

	if (!s) {
		return NULL;
	}
	len = strlen(s);
	copy = malloc(len + 1U);
	if (!copy) {
		return NULL;
	}
	memcpy(copy, s, len + 1U);
	return copy;
}

static int
ascii_strcasecmp(const char *a, const char *b)
{
	unsigned char ca;
	unsigned char cb;

	if (!a || !b) {
		return a == b ? 0 : (a ? 1 : -1);
	}
	while (*a && *b) {
		ca = (unsigned char)tolower((unsigned char)*a);
		cb = (unsigned char)tolower((unsigned char)*b);
		if (ca != cb) {
			return (int)ca - (int)cb;
		}
		a++;
		b++;
	}
	ca = (unsigned char)tolower((unsigned char)*a);
	cb = (unsigned char)tolower((unsigned char)*b);
	return (int)ca - (int)cb;
}

static char *
clean_exec_field_codes(const char *raw)
{
	size_t len = strlen(raw);
	char *out = malloc(len + 1U);
	size_t r = 0U;
	size_t w = 0U;

	if (!out) {
		return NULL;
	}
	while (r < len) {
		if (raw[r] == '%' && (r + 1U) < len) {
			char code = raw[r + 1U];
			if (code == '%') {
				out[w++] = '%';
			}
			r += 2U;
			continue;
		}
		out[w++] = raw[r++];
	}
	while (w > 0U && isspace((unsigned char)out[w - 1U])) {
		w--;
	}
	out[w] = '\0';
	return out;
}

static void
trim_newline(char *s)
{
	size_t n = strlen(s);
	while (n > 0U && (s[n - 1U] == '\n' || s[n - 1U] == '\r' || isspace((unsigned char)s[n - 1U]))) {
		s[n - 1U] = '\0';
		n--;
	}
}

static void
parse_desktop_file(struct DwckDesktopDB *db, const char *full_path, const char *file_name)
{
	FILE *fp;
	char line[1024];
	int in_desktop_entry = 0;
	int no_display = 0;
	int is_app = 0;
	char *name = NULL;
	char *icon = NULL;
	char *exec_cmd = NULL;
	char *wm_class = NULL;
	char *desktop_id = NULL;
	size_t fname_len = strlen(file_name);

	if (fname_len <= 8U || strcmp(file_name + fname_len - 8U, ".desktop") != 0) {
		return;
	}

	fp = fopen(full_path, "r");
	if (!fp) {
		return;
	}

	while (fgets(line, (int)sizeof(line), fp) != NULL) {
		char *p = line;
		while (*p && isspace((unsigned char)*p)) {
			p++;
		}
		if (*p == '\0' || *p == '#') {
			continue;
		}
		trim_newline(p);
		if (*p == '[') {
			in_desktop_entry = (strcmp(p, "[Desktop Entry]") == 0);
			continue;
		}
		if (!in_desktop_entry) {
			continue;
		}

		if (strncmp(p, "Type=", 5U) == 0) {
			if (strcmp(p + 5, "Application") == 0) {
				is_app = 1;
			}
		} else if (strncmp(p, "NoDisplay=", 10U) == 0) {
			if (ascii_strcasecmp(p + 10, "true") == 0) {
				no_display = 1;
			}
		} else if (!name && strncmp(p, "Name=", 5U) == 0) {
			name = dwck_strdup(p + 5);
		} else if (!icon && strncmp(p, "Icon=", 5U) == 0) {
			icon = dwck_strdup(p + 5);
		} else if (!exec_cmd && strncmp(p, "Exec=", 5U) == 0) {
			exec_cmd = clean_exec_field_codes(p + 5);
		} else if (!wm_class && strncmp(p, "StartupWMClass=", 15U) == 0) {
			wm_class = dwck_strdup(p + 15);
		}
	}
	fclose(fp);

	if (!is_app || no_display || !name) {
		free(name);
		free(icon);
		free(exec_cmd);
		free(wm_class);
		return;
	}

	desktop_id = malloc((fname_len - 8U) + 1U);
	if (!desktop_id) {
		free(name);
		free(icon);
		free(exec_cmd);
		free(wm_class);
		return;
	}
	memcpy(desktop_id, file_name, fname_len - 8U);
	desktop_id[fname_len - 8U] = '\0';

	if (db->count == db->capacity) {
		size_t new_cap = db->capacity == 0U ? 64U : db->capacity * 2U;
		struct DwckDesktopEntry *grown = realloc(
			db->entries,
			new_cap * sizeof(struct DwckDesktopEntry)
		);
		if (!grown) {
			free(desktop_id);
			free(name);
			free(icon);
			free(exec_cmd);
			free(wm_class);
			return;
		}
		db->entries = grown;
		db->capacity = new_cap;
	}

	db->entries[db->count].desktop_id = desktop_id;
	db->entries[db->count].wm_class = wm_class;
	db->entries[db->count].name = name;
	db->entries[db->count].icon = icon;
	db->entries[db->count].exec_cmd = exec_cmd;
	db->count++;
}

void
dwck_desktop_db_init(struct DwckDesktopDB *db)
{
	db->entries = NULL;
	db->count = 0U;
	db->capacity = 0U;
}

void
dwck_desktop_db_load_dir(struct DwckDesktopDB *db, const char *dir_path)
{
	DIR *dir;
	struct dirent *ent;
	char full_path[1024];

	if (!dir_path || !*dir_path) {
		return;
	}
	dir = opendir(dir_path);
	if (!dir) {
		return;
	}
	while ((ent = readdir(dir)) != NULL) {
		int n;
		if (ent->d_name[0] == '.') {
			continue;
		}
		n = snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, ent->d_name);
		if (n <= 0 || (size_t)n >= sizeof(full_path)) {
			continue;
		}
		parse_desktop_file(db, full_path, ent->d_name);
	}
	closedir(dir);
}

void
dwck_desktop_db_load_defaults(struct DwckDesktopDB *db)
{
	const char *home = getenv("HOME");
	const char *xdg_data = getenv("XDG_DATA_HOME");
	char user_apps[1024];

	if (xdg_data && *xdg_data) {
		int n = snprintf(user_apps, sizeof(user_apps), "%s/applications", xdg_data);
		if (n > 0 && (size_t)n < sizeof(user_apps)) {
			dwck_desktop_db_load_dir(db, user_apps);
		}
	} else if (home && *home) {
		int n = snprintf(user_apps, sizeof(user_apps), "%s/.local/share/applications", home);
		if (n > 0 && (size_t)n < sizeof(user_apps)) {
			dwck_desktop_db_load_dir(db, user_apps);
		}
	}
	dwck_desktop_db_load_dir(db, "/usr/local/share/applications");
	dwck_desktop_db_load_dir(db, "/usr/share/applications");
}

const struct DwckDesktopEntry *
dwck_desktop_db_lookup(const struct DwckDesktopDB *db, const char *app_id)
{
	size_t i;
	const char *app_tail;

	if (!db || !app_id || !*app_id) {
		return NULL;
	}

	/* Pass 1: Exact case-insensitive desktop_id or StartupWMClass match */
	for (i = 0U; i < db->count; i++) {
		const struct DwckDesktopEntry *e = &db->entries[i];
		if (ascii_strcasecmp(e->desktop_id, app_id) == 0) {
			return e;
		}
		if (e->wm_class && ascii_strcasecmp(e->wm_class, app_id) == 0) {
			return e;
		}
	}

	/* Pass 2: Reverse-DNS suffix match (e.g. org.gnome.Nautilus <-> nautilus) */
	app_tail = strrchr(app_id, '.');
	app_tail = app_tail ? (app_tail + 1) : app_id;

	for (i = 0U; i < db->count; i++) {
		const struct DwckDesktopEntry *e = &db->entries[i];
		const char *desk_tail = strrchr(e->desktop_id, '.');
		desk_tail = desk_tail ? (desk_tail + 1) : e->desktop_id;
		if (ascii_strcasecmp(desk_tail, app_tail) == 0) {
			return e;
		}
		if (e->icon && ascii_strcasecmp(e->icon, app_id) == 0) {
			return e;
		}
	}

	return NULL;
}

void
dwck_desktop_db_free(struct DwckDesktopDB *db)
{
	size_t i;

	if (!db) {
		return;
	}
	for (i = 0U; i < db->count; i++) {
		free(db->entries[i].desktop_id);
		free(db->entries[i].wm_class);
		free(db->entries[i].name);
		free(db->entries[i].icon);
		free(db->entries[i].exec_cmd);
	}
	free(db->entries);
	db->entries = NULL;
	db->count = 0U;
	db->capacity = 0U;
}
