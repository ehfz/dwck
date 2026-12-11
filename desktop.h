/* SPDX-License-Identifier: ISC */

#ifndef DWCK_DESKTOP_H
#define DWCK_DESKTOP_H

#include <stddef.h>

struct DwckDesktopEntry {
	char *desktop_id;     /* basename without .desktop */
	char *wm_class;       /* StartupWMClass if present */
	char *name;           /* Display Name */
	char *icon;           /* Icon name or path */
	char *exec_cmd;       /* Cleaned command line without %u/%F field codes */
};

struct DwckDesktopDB {
	struct DwckDesktopEntry *entries;
	size_t count;
	size_t capacity;
};

void dwck_desktop_db_init(struct DwckDesktopDB *db);
void dwck_desktop_db_load_dir(struct DwckDesktopDB *db, const char *dir_path);
void dwck_desktop_db_load_defaults(struct DwckDesktopDB *db);
const struct DwckDesktopEntry *dwck_desktop_db_lookup(
	const struct DwckDesktopDB *db,
	const char *app_id
);
void dwck_desktop_db_free(struct DwckDesktopDB *db);

#endif /* DWCK_DESKTOP_H */
