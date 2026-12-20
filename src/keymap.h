#ifndef MIYU_WL_KEYMAP_H
#define MIYU_WL_KEYMAP_H

#include <stdbool.h>
#include <stdint.h>

struct km;

/* Callbacks into the compositor. Coordinates are virtual-screen pixels. */
struct km_ops {
	void *ctx;
	int (*width)(void *ctx);
	int (*height)(void *ctx);
	const char *(*focused_app)(void *ctx);
	bool (*touch_down)(void *ctx, int slot, double vx, double vy, uint32_t time);
	void (*touch_move)(void *ctx, int slot, double vx, double vy, uint32_t time);
	void (*touch_up)(void *ctx, int slot, uint32_t time);
	uint32_t (*time_ms)(void *ctx);
	void (*wake)(void *ctx);
};

/* Load every *.json profile from dir. NULL when none is found. */
struct km *km_load(const char *dir, const struct km_ops *ops);
void km_destroy(struct km *km);

/* evdev keycode, raw wlr_keyboard_key_event.keycode. Returns true when the
 * binding ate the key; false means the compositor forwards it to Android. */
bool km_key(struct km *km, uint32_t evdev_code, bool pressed, uint32_t time);

/* Pointer delta in virtual pixels. True when an active look control took it. */
bool km_pointer_motion(struct km *km, double dvx, double dvy, uint32_t time);
bool km_look_active(struct km *km);

/* Advance timed controls. True while something is still running. */
bool km_tick(struct km *km);

/* Print loaded profiles. Returns the binding count. */
int km_dump(struct km *km);

#endif
