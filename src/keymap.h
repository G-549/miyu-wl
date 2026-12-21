#ifndef MIYU_WL_KEYMAP_H
#define MIYU_WL_KEYMAP_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

struct km;

/* Pseudo key codes for mouse wheel bindings. */
#define KM_WHEEL_UP   0x10001u
#define KM_WHEEL_DOWN 0x10002u

/* Callbacks into the compositor. Coordinates are virtual-screen pixels. */
struct km_ops {
	void *ctx;
	int (*width)(void *ctx);
	int (*height)(void *ctx);
	const char *(*focused_app)(void *ctx);
	bool (*touch_down)(void *ctx, int slot, double vx, double vy, uint32_t time);
	void (*touch_move)(void *ctx, int slot, double vx, double vy, uint32_t time);
	void (*touch_up)(void *ctx, int slot, uint32_t time);
	/* Raw key/mouse injection for macro steps (e.g. a nested key press). */
	void (*raw_key)(void *ctx, uint32_t evdev, bool pressed);
	void (*raw_button)(void *ctx, uint32_t button, bool pressed);
	uint32_t (*time_ms)(void *ctx);
	void (*wake)(void *ctx);
};

/* One binding as shown in the on-screen HUD or an editor. */
struct km_item {
	char type[16];
	char key[24];
	double x, y;
	double x2, y2;
	bool active;
};

/* Load profiles from dir. scheme selects files under <dir>/<app>/<scheme>.json;
 * when NULL, "default.json" is preferred inside each app directory. Root
 * *.json files are always loaded. Returns NULL when no profile is found. */
struct km *km_load(const char *dir, const char *scheme, const struct km_ops *ops);
void km_destroy(struct km *km);
/* Re-read the profile directory, releasing any active touches. */
void km_reload(struct km *km);
/* Emit the bindings of the profile active for app (NULL = current focus). */
int km_items(struct km *km, const char *app, struct km_item *out, int max);

/* evdev keycode or BTN_*, or KM_WHEEL_UP/DOWN. Returns true when the binding
 * ate the key; false means the compositor forwards it to Android. */
bool km_key(struct km *km, uint32_t evdev_code, bool pressed, uint32_t time);

/* Pointer delta in virtual pixels. True when an active look control took it. */
bool km_pointer_motion(struct km *km, double dvx, double dvy, uint32_t time);
bool km_look_active(struct km *km);

/* Advance timed controls. True while something is still running. */
bool km_tick(struct km *km);

/* Print loaded profiles. Returns the binding count. */
int km_dump(struct km *km);

/* Copy a MuMu keymap file (or a directory of them) into <keymap_dir>/imported.
 * Returns the number of files copied, or a negative value on error. */
int km_import(const char *keymap_dir, const char *source);
/* List schemes present in keymap_dir as "app<TAB>scheme<TAB>source" lines.
 * Returns the number of lines written. */
int km_list_schemes(const char *keymap_dir, char *out, size_t out_size);

#endif
