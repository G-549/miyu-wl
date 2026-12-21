/* Headless check of the keymap engine: no Wayland, no Waydroid. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "keymap.h"

struct log {
	int downs, moves, ups;
	int last_slot;
};

static int w(void *c) { (void)c; return 1920; }
static int h(void *c) { (void)c; return 1080; }
static const char *app(void *c) { return c; }
static bool down(void *c, int s, double x, double y, uint32_t t) {
	(void)c; (void)x; (void)y; (void)t; (void)s; return true;
}
static void move(void *c, int s, double x, double y, uint32_t t) {
	(void)c; (void)s; (void)x; (void)y; (void)t;
}
static void up(void *c, int s, uint32_t t) { (void)c; (void)s; (void)t; }
static uint32_t tms(void *c) { (void)c; return 1000; }
static void wake(void *c) { (void)c; }

static struct km_ops ops = {
	.ctx = NULL, .width = w, .height = h, .focused_app = app,
	.touch_down = down, .touch_move = move, .touch_up = up,
	.time_ms = tms, .wake = wake,
};

static struct km *load(const char *dir, const char *focused) {
	ops.ctx = (void *)focused;
	return km_load(dir, NULL, &ops);
}

int main(int argc, char **argv) {
	const char *dir = argc > 1 ? argv[1] : "keymaps";
	struct km *km;

	km = load(dir, "com.netease.tom");
	assert(km != NULL);
	assert(km_dump(km) > 0);

	/* KEY_W belongs to the joystick's binding (evdev 17), so it is eaten. */
	assert(km_key(km, 17, true, 1000));
	assert(km_key(km, 17, false, 1050));
	/* KEY_F5 is unbound: it must be forwarded. */
	assert(!km_key(km, 63, true, 1100));

	/* An unknown app falls back to the default profile, where KEY_G is 34. */
	km_destroy(km);
	km = load(dir, "com.example.nothing");
	assert(km != NULL);
	assert(km_key(km, 34, true, 1200));
	assert(km_key(km, 34, false, 1260));
	assert(!km_key(km, 17, true, 1300));

	km_destroy(km);

	/* MuMu import: a single <pkg>-<scheme>.json file with five controls. */
	km = load(argc > 2 ? argv[2] : "tests/fixtures", "com.netease.tom");
	assert(km != NULL);
	struct km_item items[16];
	int n = km_items(km, "com.netease.tom", items, 16);
	assert(n == 5);
	int seen_tap = 0, seen_bunch = 0, seen_look = 0, seen_macro = 0;
	for (int i = 0; i < n; i++) {
		if (strcmp(items[i].type, "tap") == 0 && strcmp(items[i].key, "L") == 0)
			seen_tap++;
		if (strcmp(items[i].type, "bunch") == 0 && strcmp(items[i].key, "D") == 0)
			seen_bunch++;
		if (strcmp(items[i].type, "look") == 0 && strcmp(items[i].key, "1") == 0)
			seen_look++;
		if (strcmp(items[i].type, "macro") == 0)
			seen_macro++;
	}
	assert(seen_tap == 1 && seen_bunch == 1 && seen_look == 1 && seen_macro == 2);
	/* a key that belongs to a binding is eaten, an unrelated one passes */
	assert(km_key(km, 38, true, 100) && km_key(km, 38, false, 120));
	assert(!km_key(km, 60, true, 130));
	km_destroy(km);

	printf("keymap tests passed\n");
	return 0;
}
