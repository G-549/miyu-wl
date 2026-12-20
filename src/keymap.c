#define _GNU_SOURCE
#include "keymap.h"

#include <dirent.h>
#include <json-c/json.h>
#include <libevdev/libevdev.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define KM_MAX_SLOTS 9
#define KM_MAX_DIRS 8
#define KM_MAX_STEPS 16
#define KM_TOUCH_IDS 10

enum km_kind {
	KM_TAP,
	KM_SWIPE,
	KM_JOYSTICK,
	KM_LOOK,
	KM_MACRO,
};

enum km_step_type {
	STEP_TAP,
	STEP_WAIT,
	STEP_SWIPE,
};

struct km_step {
	enum km_step_type type;
	double x1, y1, x2, y2;
	int hold_ms;
	int ms;
};

struct km_dir {
	uint32_t evdev;
	double dx, dy;
	bool held;
};

struct km_binding;

struct km_action {
	bool used;
	int slot;
	struct km_binding *owner;
	int64_t start;      /* swipe start, or macro phase start */
	double fx, fy;      /* swipe from, fraction */
	double tx, ty;      /* swipe to, fraction */
	int dur;            /* swipe duration ms */
	/* macro */
	const struct km_step *steps;
	int nsteps;
	int step;
	int phase;
};

struct km_binding {
	enum km_kind kind;
	uint32_t evdev;

	double x, y;           /* fraction of the virtual screen */
	double x2, y2;         /* swipe end */
	int ms;                /* swipe duration */
	int hold_ms;           /* tap hold duration; 0 = until key release */
	double radius;         /* joystick: fraction of virtual height */
	double sens;           /* look sensitivity */
	double rx, ry, rw, rh; /* look region, fractions */
	bool toggle;           /* look: toggle on press */

	struct km_dir dirs[KM_MAX_DIRS];
	int ndirs;

	struct km_step steps[KM_MAX_STEPS];
	int nsteps;

	/* runtime */
	bool active;
	int slot;
	double jx, jy;      /* joystick: finger fraction; look: position fraction */
	int64_t tap_until;  /* timed tap release in ms, 0 = none */
};

struct km_profile {
	char *app;
	struct km_binding *b;
	int nb;
};

struct km {
	struct km_ops ops;
	char *dir;
	struct km_profile *profiles;
	int nprofiles;
	bool look_active;
	struct km_action actions[KM_MAX_SLOTS];
};

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double clamp01(double v) {
	if (v < 0) return 0;
	if (v > 1) return 1;
	return v;
}

static double jnum(struct json_object *o, const char *key, double def) {
	struct json_object *v = NULL;
	if (o == NULL || !json_object_object_get_ex(o, key, &v)) return def;
	return json_object_get_double(v);
}

static int jint(struct json_object *o, const char *key, int def) {
	struct json_object *v = NULL;
	if (o == NULL || !json_object_object_get_ex(o, key, &v)) return def;
	return json_object_get_int(v);
}

static bool jbool(struct json_object *o, const char *key, bool def) {
	struct json_object *v = NULL;
	if (o == NULL || !json_object_object_get_ex(o, key, &v)) return def;
	return json_object_get_boolean(v);
}

static bool jpoint(struct json_object *o, const char *key, double *x, double *y) {
	struct json_object *a = NULL;
	if (!json_object_object_get_ex(o, key, &a)) return false;
	if (!json_object_is_type(a, json_type_array) ||
			json_object_array_length(a) < 2) return false;
	*x = json_object_get_double(json_object_array_get_idx(a, 0));
	*y = json_object_get_double(json_object_array_get_idx(a, 1));
	return true;
}

static uint32_t key_code(struct json_object *o, const char *key) {
	struct json_object *v = NULL;
	const char *name;
	int c;
	if (!json_object_object_get_ex(o, key, &v)) return 0;
	if (!json_object_is_type(v, json_type_string)) return 0;
	name = json_object_get_string(v);
	c = libevdev_event_code_from_name(EV_KEY, name);
	return c < 0 ? 0 : (uint32_t)c;
}

static void parse_step(struct km_step *s, struct json_object *o) {
	struct json_object *t = NULL;
	const char *ts = "tap";
	memset(s, 0, sizeof(*s));
	if (json_object_object_get_ex(o, "type", &t))
		ts = json_object_get_string(t);
	if (strcmp(ts, "wait") == 0) {
		s->type = STEP_WAIT;
		s->ms = jint(o, "ms", 50);
		if (s->ms < 0) s->ms = 0;
	} else if (strcmp(ts, "swipe") == 0) {
		s->type = STEP_SWIPE;
		if (!jpoint(o, "from", &s->x1, &s->y1)) { s->x1 = 0.5; s->y1 = 0.5; }
		if (!jpoint(o, "to", &s->x2, &s->y2)) { s->x2 = 0.5; s->y2 = 0.3; }
		s->ms = jint(o, "ms", 120);
		if (s->ms <= 0) s->ms = 120;
	} else {
		s->type = STEP_TAP;
		s->x1 = jnum(o, "x", 0.5);
		s->y1 = jnum(o, "y", 0.5);
		s->hold_ms = jint(o, "hold", 60);
		if (s->hold_ms < 0) s->hold_ms = 0;
	}
}

static void parse_profile(struct km_profile *p, struct json_object *root,
		const char *fallback) {
	struct json_object *app = NULL;
	struct json_object *arr = NULL;
	int n;

	p->app = NULL;
	if (json_object_object_get_ex(root, "app", &app) &&
			json_object_is_type(app, json_type_string))
		p->app = strdup(json_object_get_string(app));
	if (p->app == NULL)
		p->app = strdup(fallback);

	if (!json_object_object_get_ex(root, "bindings", &arr) ||
			!json_object_is_type(arr, json_type_array))
		return;

	n = json_object_array_length(arr);
	p->b = calloc(n > 0 ? n : 1, sizeof(*p->b));
	if (p->b == NULL) return;

	for (int i = 0; i < n; i++) {
		struct json_object *o = json_object_array_get_idx(arr, i);
		struct km_binding b;
		struct json_object *t = NULL;
		const char *ts = "tap";

		memset(&b, 0, sizeof(b));
		if (json_object_object_get_ex(o, "type", &t))
			ts = json_object_get_string(t);
		b.sens = 1.0;
		b.rx = 0.5; b.ry = 0.1; b.rw = 0.45; b.rh = 0.7;
		b.slot = -1;

		if (strcmp(ts, "joystick") == 0) {
			struct json_object *keys = NULL;
			b.kind = KM_JOYSTICK;
			b.x = jnum(o, "x", 0.2);
			b.y = jnum(o, "y", 0.75);
			b.radius = jnum(o, "radius", 0.08);
			if (json_object_object_get_ex(o, "keys", &keys) &&
					json_object_is_type(keys, json_type_object)) {
				json_object_object_foreach(keys, k, v) {
					int code;
					if (b.ndirs >= KM_MAX_DIRS) break;
					if (!json_object_is_type(v, json_type_array) ||
							json_object_array_length(v) < 2)
						continue;
					code = libevdev_event_code_from_name(EV_KEY, k);
					if (code < 0) continue;
					b.dirs[b.ndirs].evdev = (uint32_t)code;
					b.dirs[b.ndirs].dx =
						json_object_get_double(json_object_array_get_idx(v, 0));
					b.dirs[b.ndirs].dy =
						json_object_get_double(json_object_array_get_idx(v, 1));
					b.ndirs++;
				}
			}
			if (b.ndirs == 0) continue;
		} else {
			struct json_object *reg = NULL;
			b.evdev = key_code(o, "key");
			if (b.evdev == 0) continue;

			if (strcmp(ts, "swipe") == 0) {
				b.kind = KM_SWIPE;
				if (!jpoint(o, "from", &b.x, &b.y)) { b.x = 0.5; b.y = 0.6; }
				if (!jpoint(o, "to", &b.x2, &b.y2)) { b.x2 = 0.5; b.y2 = 0.3; }
				b.ms = jint(o, "ms", 140);
				if (b.ms <= 0) b.ms = 140;
			} else if (strcmp(ts, "look") == 0) {
				b.kind = KM_LOOK;
				b.toggle = jbool(o, "toggle", false);
				b.sens = jnum(o, "sensitivity", 1.0);
				if (json_object_object_get_ex(o, "region", &reg) &&
						json_object_is_type(reg, json_type_array) &&
						json_object_array_length(reg) >= 4) {
					b.rx = json_object_get_double(json_object_array_get_idx(reg, 0));
					b.ry = json_object_get_double(json_object_array_get_idx(reg, 1));
					b.rw = json_object_get_double(json_object_array_get_idx(reg, 2));
					b.rh = json_object_get_double(json_object_array_get_idx(reg, 3));
				}
			} else if (strcmp(ts, "macro") == 0) {
				struct json_object *st = NULL;
				b.kind = KM_MACRO;
				if (json_object_object_get_ex(o, "steps", &st) &&
						json_object_is_type(st, json_type_array)) {
					int ns = json_object_array_length(st);
					for (int j = 0; j < ns && b.nsteps < KM_MAX_STEPS; j++)
						parse_step(&b.steps[b.nsteps++],
							json_object_array_get_idx(st, j));
				}
				if (b.nsteps == 0) continue;
			} else {
				b.kind = KM_TAP;
				b.x = jnum(o, "x", 0.5);
				b.y = jnum(o, "y", 0.5);
				b.hold_ms = jint(o, "hold", 0);
				if (b.hold_ms < 0) b.hold_ms = 0;
			}
		}
		p->b[p->nb++] = b;
	}
}

static bool ends_with_json(const char *name) {
	size_t n = strlen(name);
	return n > 5 && strcmp(name + n - 5, ".json") == 0;
}

struct km *km_load(const char *dir, const struct km_ops *ops) {
	struct km *km = calloc(1, sizeof(*km));
	DIR *d;
	struct dirent *de;

	if (km == NULL) return NULL;
	km->ops = *ops;
	km->dir = strdup(dir ? dir : "");
	if (km->dir == NULL) { km_destroy(km); return NULL; }

	d = opendir(km->dir);
	if (d == NULL) { km_destroy(km); return NULL; }

	while ((de = readdir(d)) != NULL) {
		size_t len;
		char *path;
		struct km_profile *grown;
		struct json_object *root;
		struct km_profile p;
		char fallback[256];

		if (!ends_with_json(de->d_name)) continue;
		len = strlen(km->dir) + strlen(de->d_name) + 2;
		path = malloc(len);
		if (path == NULL) break;
		snprintf(path, len, "%s/%s", km->dir, de->d_name);
		root = json_object_from_file(path);
		free(path);
		if (root == NULL) {
			fprintf(stderr, "keymap: cannot parse %s\n", de->d_name);
			continue;
		}
		snprintf(fallback, sizeof(fallback), "%s", de->d_name);
		len = strlen(fallback);
		if (len > 5) fallback[len - 5] = '\0';

		memset(&p, 0, sizeof(p));
		parse_profile(&p, root, fallback);
		json_object_put(root);
		if (p.nb == 0) {
			free(p.app);
			free(p.b);
			continue;
		}
		grown = realloc(km->profiles,
			(km->nprofiles + 1) * sizeof(*km->profiles));
		if (grown == NULL) {
			free(p.app);
			free(p.b);
			break;
		}
		km->profiles = grown;
		km->profiles[km->nprofiles++] = p;
	}
	closedir(d);
	if (km->nprofiles == 0) { km_destroy(km); return NULL; }
	return km;
}

void km_destroy(struct km *km) {
	if (km == NULL) return;
	for (int i = 0; i < km->nprofiles; i++) {
		free(km->profiles[i].app);
		free(km->profiles[i].b);
	}
	free(km->profiles);
	free(km->dir);
	free(km);
}

int km_dump(struct km *km) {
	int total = 0;
	if (km == NULL) {
		fprintf(stderr, "keymaps: none\n");
		return 0;
	}
	for (int i = 0; i < km->nprofiles; i++) {
		fprintf(stderr, "keymaps: %s (%d bindings)\n",
			km->profiles[i].app, km->profiles[i].nb);
		total += km->profiles[i].nb;
	}
	return total;
}

/* Exact app_id, then without a leading "waydroid.", then the default profile. */
static struct km_profile *find_profile(struct km *km, const char *app) {
	struct km_profile *def = NULL;
	const char *bare;

	if (km == NULL || km->nprofiles == 0) return NULL;
	if (app == NULL) app = "";
	bare = strncmp(app, "waydroid.", 9) == 0 ? app + 9 : app;
	for (int i = 0; i < km->nprofiles; i++) {
		struct km_profile *p = &km->profiles[i];
		if (app[0] && strcmp(p->app, app) == 0) return p;
		if (bare[0] && strcmp(p->app, bare) == 0) return p;
		if (strcmp(p->app, "default") == 0) def = p;
	}
	return def;
}

static bool slot_busy(struct km *km, int id) {
	for (int pi = 0; pi < km->nprofiles; pi++) {
		struct km_profile *p = &km->profiles[pi];
		for (int bi = 0; bi < p->nb; bi++) {
			if (p->b[bi].active && p->b[bi].slot == id) return true;
		}
	}
	for (int ai = 0; ai < KM_MAX_SLOTS; ai++) {
		if (km->actions[ai].used && km->actions[ai].slot == id) return true;
	}
	return false;
}

/* Touch ids 1..9; id 0 belongs to the left mouse button acting as a finger. */
static int slot_alloc(struct km *km) {
	for (int i = 1; i < KM_TOUCH_IDS; i++) {
		if (!slot_busy(km, i)) return i;
	}
	return -1;
}

static void touch_down(struct km *km, int slot, double fx, double fy, uint32_t time) {
	double vx = clamp01(fx) * km->ops.width(km->ops.ctx);
	double vy = clamp01(fy) * km->ops.height(km->ops.ctx);
	km->ops.touch_down(km->ops.ctx, slot, vx, vy, time);
}

static void touch_move(struct km *km, int slot, double fx, double fy, uint32_t time) {
	double vx = clamp01(fx) * km->ops.width(km->ops.ctx);
	double vy = clamp01(fy) * km->ops.height(km->ops.ctx);
	km->ops.touch_move(km->ops.ctx, slot, vx, vy, time);
}

static void touch_up(struct km *km, int slot, uint32_t time) {
	km->ops.touch_up(km->ops.ctx, slot, time);
}

static void look_update_active(struct km *km) {
	bool any = false;
	for (int pi = 0; pi < km->nprofiles; pi++) {
		struct km_profile *p = &km->profiles[pi];
		for (int bi = 0; bi < p->nb; bi++) {
			if (p->b[bi].kind == KM_LOOK && p->b[bi].active) any = true;
		}
	}
	km->look_active = any;
}

static void look_start(struct km *km, struct km_binding *b, uint32_t time) {
	int slot = slot_alloc(km);
	if (slot < 0) return;
	b->slot = slot;
	b->active = true;
	b->jx = b->rx + b->rw / 2;
	b->jy = b->ry + b->rh / 2;
	touch_down(km, slot, b->jx, b->jy, time);
	look_update_active(km);
}

static void look_stop(struct km *km, struct km_binding *b, uint32_t time) {
	if (!b->active) return;
	b->active = false;
	touch_up(km, b->slot, time);
	b->slot = -1;
	look_update_active(km);
}

static bool action_start(struct km *km, struct km_binding *b) {
	uint32_t time = km->ops.time_ms(km->ops.ctx);
	int slot = slot_alloc(km);
	if (slot < 0) return false;
	for (int i = 0; i < KM_MAX_SLOTS; i++) {
		struct km_action *a = &km->actions[i];
		if (a->used) continue;
		memset(a, 0, sizeof(*a));
		a->used = true;
		a->slot = slot;
		a->owner = b;
		a->start = now_ms();
		b->slot = slot;
		b->active = true;
		if (b->kind == KM_SWIPE) {
			a->fx = b->x; a->fy = b->y;
			a->tx = b->x2; a->ty = b->y2;
			a->dur = b->ms;
			touch_down(km, slot, a->fx, a->fy, time);
		} else {
			a->steps = b->steps;
			a->nsteps = b->nsteps;
		}
		if (km->ops.wake) km->ops.wake(km->ops.ctx);
		return true;
	}
	return false;
}

/* Advance a macro until it has to wait. True when it finished in this call. */
static bool macro_run(struct km *km, struct km_action *a, uint32_t time) {
	for (;;) {
		const struct km_step *s;
		int64_t elapsed;

		if (a->step >= a->nsteps) {
			touch_up(km, a->slot, time);
			return true;
		}
		s = &a->steps[a->step];
		elapsed = now_ms() - a->start;

		if (a->phase == 0) {
			a->start = now_ms();
			if (s->type == STEP_WAIT) {
				a->phase = 1;
				if (elapsed >= s->ms) {
					a->step++; a->phase = 0;
					continue;
				}
				return false;
			}
			if (s->type == STEP_TAP) {
				touch_down(km, a->slot, s->x1, s->y1, time);
			} else {
				a->fx = s->x1; a->fy = s->y1;
				a->tx = s->x2; a->ty = s->y2;
				a->dur = s->ms;
				touch_down(km, a->slot, s->x1, s->y1, time);
			}
			a->phase = 1;
			return false;
		}

		if (s->type == STEP_WAIT) {
			if (elapsed < s->ms) return false;
			a->step++; a->phase = 0;
			continue;
		}
		if (s->type == STEP_TAP) {
			if (elapsed < s->hold_ms) return false;
			touch_up(km, a->slot, time);
			a->step++; a->phase = 0;
			continue;
		}
		{
			double p = (double)elapsed / (double)a->dur;
			if (p >= 1.0) {
				touch_move(km, a->slot, a->tx, a->ty, time);
				touch_up(km, a->slot, time);
				a->step++; a->phase = 0;
				continue;
			}
			double e = p < 0.5 ? 2 * p * p : 1 - pow(-2 * p + 2, 2) / 2;
			touch_move(km, a->slot,
				a->fx + (a->tx - a->fx) * e,
				a->fy + (a->ty - a->fy) * e, time);
			return false;
		}
	}
}

static void joystick_apply(struct km *km, struct km_binding *b, uint32_t time) {
	double dx = 0, dy = 0, len, radius, h, w;

	for (int i = 0; i < b->ndirs; i++) {
		if (!b->dirs[i].held) continue;
		dx += b->dirs[i].dx;
		dy += b->dirs[i].dy;
	}
	len = sqrt(dx * dx + dy * dy);
	if (len > 0.0001) { dx /= len; dy /= len; }

	if (len <= 0.0001) {
		if (b->active) {
			b->active = false;
			touch_up(km, b->slot, time);
			b->slot = -1;
		}
		return;
	}
	if (!b->active) {
		int slot = slot_alloc(km);
		if (slot < 0) return;
		b->slot = slot;
		b->active = true;
		touch_down(km, slot, b->x, b->y, time);
	}
	h = (double)km->ops.height(km->ops.ctx);
	w = (double)km->ops.width(km->ops.ctx);
	radius = b->radius < 1.0 ? b->radius * h : b->radius;
	b->jx = clamp01(b->x + dx * radius / w);
	b->jy = clamp01(b->y + dy * radius / h);
	touch_move(km, b->slot, b->jx, b->jy, time);
}

/* Returns true when the key belongs to a binding (the caller drops it). */
bool km_key(struct km *km, uint32_t evdev_code, bool pressed, uint32_t time) {
	struct km_profile *p;
	if (km == NULL) return false;
	p = find_profile(km, km->ops.focused_app(km->ops.ctx));
	if (p == NULL) return false;

	for (int i = 0; i < p->nb; i++) {
		struct km_binding *b = &p->b[i];
		if (b->kind == KM_JOYSTICK) {
			bool hit = false;
			for (int d = 0; d < b->ndirs; d++) {
				if (b->dirs[d].evdev != evdev_code) continue;
				b->dirs[d].held = pressed;
				hit = true;
			}
			if (!hit) continue;
			joystick_apply(km, b, time);
			return true;
		}
		if (b->evdev != evdev_code) continue;

		switch (b->kind) {
		case KM_TAP:
			if (pressed) {
				int slot;
				if (b->active) return true;
				slot = slot_alloc(km);
				if (slot < 0) return true;
				b->slot = slot;
				b->active = true;
				b->tap_until = 0;
				touch_down(km, slot, b->x, b->y, time);
				if (b->hold_ms > 0) {
					b->tap_until = now_ms() + b->hold_ms;
					if (km->ops.wake) km->ops.wake(km->ops.ctx);
				}
			} else if (b->active && b->tap_until == 0) {
				b->active = false;
				touch_up(km, b->slot, time);
				b->slot = -1;
			}
			return true;

		case KM_SWIPE:
		case KM_MACRO:
			if (!pressed || b->active) return true;
			if (!action_start(km, b)) b->active = false;
			return true;

		case KM_LOOK:
			if (b->toggle) {
				if (!pressed) return true;
				if (b->active) look_stop(km, b, time);
				else look_start(km, b, time);
			} else if (pressed) {
				if (!b->active) look_start(km, b, time);
			} else {
				look_stop(km, b, time);
			}
			return true;

		default:
			return true;
		}
	}
	return false;
}

bool km_look_active(struct km *km) {
	return km != NULL && km->look_active;
}

bool km_pointer_motion(struct km *km, double dvx, double dvy, uint32_t time) {
	if (km == NULL || !km->look_active) return false;
	double w = (double)km->ops.width(km->ops.ctx);
	double h = (double)km->ops.height(km->ops.ctx);
	bool handled = false;
	if (w <= 0 || h <= 0) return false;

	for (int pi = 0; pi < km->nprofiles; pi++) {
		struct km_profile *p = &km->profiles[pi];
		for (int bi = 0; bi < p->nb; bi++) {
			struct km_binding *b = &p->b[bi];
			if (b->kind != KM_LOOK || !b->active) continue;
			handled = true;
			b->jx += dvx * b->sens / w;
			b->jy += dvy * b->sens / h;
			if (b->jx < b->rx) b->jx = b->rx;
			if (b->jx > b->rx + b->rw) b->jx = b->rx + b->rw;
			if (b->jy < b->ry) b->jy = b->ry;
			if (b->jy > b->ry + b->rh) b->jy = b->ry + b->rh;
			touch_move(km, b->slot, b->jx, b->jy, time);
		}
	}
	return handled;
}

bool km_tick(struct km *km) {
	bool busy = false;
	uint32_t time;
	int64_t now;

	if (km == NULL) return false;
	time = km->ops.time_ms(km->ops.ctx);
	now = now_ms();

	for (int pi = 0; pi < km->nprofiles; pi++) {
		struct km_profile *p = &km->profiles[pi];
		for (int bi = 0; bi < p->nb; bi++) {
			struct km_binding *b = &p->b[bi];
			if (b->kind == KM_TAP && b->active && b->tap_until != 0 &&
					now >= b->tap_until) {
				touch_up(km, b->slot, time);
				b->active = false;
				b->slot = -1;
				b->tap_until = 0;
			}
		}
	}

	for (int i = 0; i < KM_MAX_SLOTS; i++) {
		struct km_action *a = &km->actions[i];
		if (!a->used) continue;
		busy = true;
		if (a->owner != NULL && a->owner->kind == KM_SWIPE) {
			double p = (double)(now - a->start) / (double)a->dur;
			if (p >= 1.0) {
				touch_move(km, a->slot, a->tx, a->ty, time);
				touch_up(km, a->slot, time);
				a->owner->active = false;
				a->owner->slot = -1;
				a->used = false;
			} else {
				double e = p < 0.5 ? 2 * p * p : 1 - pow(-2 * p + 2, 2) / 2;
				touch_move(km, a->slot,
					a->fx + (a->tx - a->fx) * e,
					a->fy + (a->ty - a->fy) * e, time);
			}
		} else {
			if (macro_run(km, a, time)) {
				a->owner->active = false;
				a->owner->slot = -1;
				a->used = false;
			} else {
				busy = true;
			}
		}
	}

	for (int i = 0; i < KM_MAX_SLOTS; i++) {
		if (km->actions[i].used) { busy = true; break; }
	}
	return busy;
}
