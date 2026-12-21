#define _GNU_SOURCE
#include "keymap.h"

#include <ctype.h>
#include <errno.h>
#include <dirent.h>
#include <json-c/json.h>
#include <libevdev/libevdev.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define KM_MAX_SLOTS 9
#define KM_MAX_DIRS 8
#define KM_MAX_STEPS 32
#define KM_MAX_LOOPS 4
#define KM_MAX_RAW 4
#define KM_TOUCH_IDS 10

enum km_kind {
	KM_TAP,
	KM_CLICK = KM_TAP,
	KM_BUNCH,
	KM_SWIPE,
	KM_JOYSTICK,
	KM_LOOK,
	KM_MACRO,
};

enum km_step_type {
	STEP_TAP,    /* click_rel: touch down, hold, up */
	STEP_WAIT,   /* sleep */
	STEP_SWIPE,  /* curve_rel: drag through points */
	STEP_PRESS,  /* press_rel: hold a touch until matching release */
	STEP_RELEASE,/* release_rel */
	STEP_KEYDOWN,/* keyboard_press */
	STEP_KEYUP,  /* keyboard_release */
	STEP_BUTTONDOWN,
	STEP_BUTTONUP,
	STEP_LOOP,   /* start_loop / stop_loop; body is one step with nested loop */
	STEP_ENDLOOP,
};

struct km_step {
	enum km_step_type type;
	double x, y;
	double x2, y2;
	double pts[16][2];
	int npts;
	int ms;
	int count;      /* loop count; 0 = until release */
	bool until_release;
	uint32_t code;  /* key or button */
};

struct km_dir {
	uint32_t evdev;
	double dx, dy;
	bool held;
};

struct km_binding;

struct km_raw_touch {
	int slot;
	double x, y;
};

struct km_action {
	bool used;
	int slot;
	struct km_binding *owner;
	int64_t start;
	double fx, fy, tx, ty;
	int dur;
	int step;      /* current step index */
	int phase;
	int loop_depth;
	int loop_start[KM_MAX_LOOPS];
	int loop_iter[KM_MAX_LOOPS];
	bool loop_forever[KM_MAX_LOOPS];
	int loop_wait[KM_MAX_LOOPS];
	const struct km_step *steps;
	int nsteps;
	struct km_raw_touch held[KM_MAX_RAW];
	int nheld;
	uint32_t held_keys[KM_MAX_RAW];
	int nheld_keys;
	uint32_t held_buttons[KM_MAX_RAW];
	int nheld_buttons;
};

struct km_binding {
	enum km_kind kind;
	uint32_t evdev;
	char keyname[24];      /* human label for the HUD, e.g. "KEY_J" */

	double x, y;
	double x2, y2;
	int ms;
	int hold_ms;
	double radius;
	double sens, sens_x, sens_y;
	double rx, ry, rw, rh;
	bool toggle;

	/* bunch click */
	bool one_off;
	int clicks;       /* per second for hold-to-repeat, or total for one-off */
	int interval_ms;

	struct km_dir dirs[KM_MAX_DIRS];
	int ndirs;

	struct km_step steps[KM_MAX_STEPS];
	int nsteps;

	/* runtime */
	bool active;
	bool pressed;     /* physical key still held (for release_actions) */
	int slot;
	double jx, jy;
	int64_t tap_until;
	int bunch_next;   /* next click time for hold-to-repeat */
	int bunch_slot;
	int clicks_left;
	bool bunch_down;
	bool macro_is_on;
};

struct km_profile {
	char *app;
	char *scheme;
	struct km_binding *b;
	int nb;
	bool from_mumu;
};

struct km {
	struct km_ops ops;
	char *dir;
	char *scheme;
	struct km_profile *profiles;
	int nprofiles;
	bool look_active;
	struct km_action actions[KM_MAX_SLOTS];
	int auto_slot;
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

static const char *jstr(struct json_object *o, const char *key, const char *def) {
	struct json_object *v = NULL;
	if (o == NULL || !json_object_object_get_ex(o, key, &v)) return def;
	if (!json_object_is_type(v, json_type_string)) return def;
	return json_object_get_string(v);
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

/* "KEY_J", "BTN_LEFT", or a short name like "J". */
static uint32_t key_code(const char *name) {
	int c;
	if (name == NULL || name[0] == '\0') return 0;
	if (strcmp(name, "wheel_up") == 0 || strcmp(name, "wheel_up_mouse") == 0)
		return KM_WHEEL_UP;
	if (strcmp(name, "wheel_down") == 0 || strcmp(name, "wheel_down_mouse") == 0)
		return KM_WHEEL_DOWN;
	c = libevdev_event_code_from_name(EV_KEY, name);
	if (c >= 0) return (uint32_t)c;
	if (strlen(name) == 1) {
		char buf[16];
		snprintf(buf, sizeof(buf), "KEY_%c", toupper((unsigned char)name[0]));
		c = libevdev_event_code_from_name(EV_KEY, buf);
		if (c >= 0) return (uint32_t)c;
	}
	c = libevdev_event_code_from_name(EV_KEY, name);
	return c < 0 ? 0 : (uint32_t)c;
}

static void key_label(uint32_t code, char *buf, size_t n) {
	const char *name;
	if (code == KM_WHEEL_UP) { snprintf(buf, n, "WHEEL↑"); return; }
	if (code == KM_WHEEL_DOWN) { snprintf(buf, n, "WHEEL↓"); return; }
	if (code == 0) { buf[0] = '\0'; return; }
	name = libevdev_event_code_get_name(EV_KEY, code);
	if (name != NULL && strncmp(name, "KEY_", 4) == 0) {
		snprintf(buf, n, "%s", name + 4);
	} else if (name != NULL && strncmp(name, "BTN_", 4) == 0) {
		if (strcmp(name, "BTN_LEFT") == 0) snprintf(buf, n, "LMB");
		else if (strcmp(name, "BTN_RIGHT") == 0) snprintf(buf, n, "RMB");
		else if (strcmp(name, "BTN_MIDDLE") == 0) snprintf(buf, n, "MMB");
		else if (strcmp(name, "BTN_SIDE") == 0) snprintf(buf, n, "BACK");
		else if (strcmp(name, "BTN_FORWARD") == 0) snprintf(buf, n, "FWD");
		else snprintf(buf, n, "%s", name + 4);
	} else if (name != NULL) {
		snprintf(buf, n, "%s", name);
	} else {
		snprintf(buf, n, "%u", code);
	}
}

/* ---- generic binding parser (our schema) ---- */

static void parse_step(struct km_step *s, struct json_object *o) {
	struct json_object *t = NULL;
	const char *ts = "tap";
	memset(s, 0, sizeof(*s));
	if (json_object_object_get_ex(o, "type", &t))
		ts = json_object_get_string(t);
	if (strcmp(ts, "wait") == 0 || strcmp(ts, "sleep") == 0) {
		s->type = STEP_WAIT;
		s->ms = jint(o, "ms", 50);
	} else if (strcmp(ts, "swipe") == 0 || strcmp(ts, "curve") == 0) {
		s->type = STEP_SWIPE;
		if (!jpoint(o, "from", &s->x, &s->y)) { s->x = 0.5; s->y = 0.5; }
		if (!jpoint(o, "to", &s->x2, &s->y2)) { s->x2 = 0.5; s->y2 = 0.3; }
		s->ms = jint(o, "ms", 120);
		if (s->ms <= 0) s->ms = 120;
	} else if (strcmp(ts, "press") == 0) {
		s->type = STEP_PRESS;
		s->x = jnum(o, "x", 0.5);
		s->y = jnum(o, "y", 0.5);
	} else if (strcmp(ts, "release") == 0) {
		s->type = STEP_RELEASE;
		s->x = jnum(o, "x", 0.5);
		s->y = jnum(o, "y", 0.5);
	} else if (strcmp(ts, "key_press") == 0) {
		s->type = STEP_KEYDOWN;
		s->code = key_code(jstr(o, "key", ""));
	} else if (strcmp(ts, "key_release") == 0) {
		s->type = STEP_KEYUP;
		s->code = key_code(jstr(o, "key", ""));
	} else {
		s->type = STEP_TAP;
		s->x = jnum(o, "x", 0.5);
		s->y = jnum(o, "y", 0.5);
		s->ms = jint(o, "hold", 60);
		if (s->ms < 0) s->ms = 0;
	}
}

/* Parse a bindings[] array from obj into p. Returns number added. */
static void parse_schema_profile(struct km_profile *p, struct json_object *root,
		const char *app_fallback, const char *scheme_fallback) {
	struct json_object *app = NULL;
	struct json_object *arr = NULL;
	int n;

	p->app = NULL;
	p->scheme = NULL;
	if (json_object_object_get_ex(root, "app", &app) &&
			json_object_is_type(app, json_type_string))
		p->app = strdup(json_object_get_string(app));
	if (p->app == NULL)
		p->app = strdup(app_fallback);
	p->scheme = strdup(jstr(root, "scheme", scheme_fallback));

	if (!json_object_object_get_ex(root, "bindings", &arr) ||
			!json_object_is_type(arr, json_type_array))
		return;

	n = json_object_array_length(arr);
	p->b = calloc(n > 0 ? n : 1, sizeof(*p->b));
	if (p->b == NULL) return;

	for (int i = 0; i < n; i++) {
		struct json_object *o = json_object_array_get_idx(arr, i);
		struct km_binding b;
		const char *ts = jstr(o, "type", "tap");
		const char *keystr = jstr(o, "key", NULL);
		char label[24];

		memset(&b, 0, sizeof(b));
		b.sens = 1.0;
		b.rx = 0.5; b.ry = 0.1; b.rw = 0.45; b.rh = 0.7;
		b.slot = -1;
		b.bunch_next = -1;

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
					code = key_code(k);
					if (code == 0) continue;
					b.dirs[b.ndirs].evdev = (uint32_t)code;
					b.dirs[b.ndirs].dx =
						json_object_get_double(json_object_array_get_idx(v, 0));
					b.dirs[b.ndirs].dy =
						json_object_get_double(json_object_array_get_idx(v, 1));
					b.ndirs++;
				}
			}
			if (b.ndirs == 0) continue;
			snprintf(b.keyname, sizeof(b.keyname), "WASD");
		} else {
			int code;
			struct json_object *reg = NULL;
			code = 0;
			if (keystr != NULL) code = key_code(keystr);
			else if (strcmp(ts, "macro") == 0) {
				/* macro without key: first keyboard_press step */
				code = 0;
			}
			if (code == 0 && strcmp(ts, "macro") == 0) {
				struct json_object *st = NULL;
				if (json_object_object_get_ex(o, "steps", &st) &&
						json_object_is_type(st, json_type_array)) {
					int ns = json_object_array_length(st);
					for (int j = 0; j < ns; j++) {
						struct json_object *so = json_object_array_get_idx(st, j);
						const char *stype = jstr(so, "type", "tap");
						if (strcmp(stype, "loop") != 0 &&
								strcmp(stype, "key_press") != 0 &&
								strcmp(stype, "tap") != 0)
							continue;
						code = key_code(jstr(so, "key", ""));
						if (code != 0) break;
					}
				}
			}
			if (code == 0) continue;
			b.evdev = (uint32_t)code;
			key_label((uint32_t)code, label, sizeof(label));
			snprintf(b.keyname, sizeof(b.keyname), "%s", label);

			if (strcmp(ts, "swipe") == 0) {
				b.kind = KM_SWIPE;
				if (!jpoint(o, "from", &b.x, &b.y)) { b.x = 0.5; b.y = 0.6; }
				if (!jpoint(o, "to", &b.x2, &b.y2)) { b.x2 = 0.5; b.y2 = 0.3; }
				b.ms = jint(o, "ms", 140);
				if (b.ms <= 0) b.ms = 140;
			} else if (strcmp(ts, "look") == 0 || strcmp(ts, "observe") == 0) {
				b.kind = KM_LOOK;
				b.toggle = jbool(o, "toggle", false);
				b.sens = jnum(o, "sensitivity", 1.0);
				b.sens_x = jnum(o, "sensitivity_x", 30);
				b.sens_y = jnum(o, "sensitivity_y", 30);
				if (json_object_object_get_ex(o, "region", &reg) &&
						json_object_is_type(reg, json_type_array) &&
						json_object_array_length(reg) >= 4) {
					b.rx = json_object_get_double(json_object_array_get_idx(reg, 0));
					b.ry = json_object_get_double(json_object_array_get_idx(reg, 1));
					b.rw = json_object_get_double(json_object_array_get_idx(reg, 2));
					b.rh = json_object_get_double(json_object_array_get_idx(reg, 3));
				} else if (json_object_object_get_ex(o, "region", &reg) &&
						json_object_is_type(reg, json_type_object)) {
					b.rx = jnum(reg, "x", b.rx);
					b.ry = jnum(reg, "y", b.ry);
					b.rw = jnum(reg, "w", b.rw);
					b.rh = jnum(reg, "h", b.rh);
				}
				/* click position is also the initial touch point for look */
			} else if (strcmp(ts, "bunchclick") == 0 || strcmp(ts, "bunch") == 0) {
				const char *bt = jstr(o, "bunch_click_type", "Continue");
				b.kind = KM_BUNCH;
				b.x = jnum(o, "x", 0.5);
				b.y = jnum(o, "y", 0.5);
				b.one_off = strcmp(bt, "One_Off") == 0 || strcmp(bt, "one_off") == 0;
				if (b.one_off) {
					b.clicks = jint(o, "count", jint(o, "bunch_click_one_off_number", 20));
					b.interval_ms = 50;
				} else {
					b.clicks = jint(o, "rate", jint(o, "bunch_click_continue_number", 4));
					if (b.clicks < 1) b.clicks = 1;
					b.interval_ms = 1000 / b.clicks;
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
				b.x = jnum(o, "x", 0.5);
				b.y = jnum(o, "y", 0.5);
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

/* ---- MuMu (网易模拟器) keymap importer ---- */

struct mumu_builder {
	struct km_binding *b;
	int nb;
	int failed_keys;
};

static const char *mumu_action_type(const char *a, char *out, size_t n) {
	const char *colon = strchr(a, ':');
	size_t len = colon ? (size_t)(colon - a) : strlen(a);
	if (len >= n) len = n - 1;
	memcpy(out, a, len);
	out[len] = '\0';
	return out;
}

static bool mumu_parse_rel(const char *s, double *x, double *y) {
	double a, b;
	if (sscanf(s, "%lf,%lf", &a, &b) == 2) { *x = a; *y = b; return true; }
	return false;
}

static uint32_t mumu_step_key(const char *a) {
	/* MuMu's keyboard_press:<n> uses its own key ids, not evdev. These are
	 * the few values the game profiles use (virtual key ids, not VK codes). */
	int vk;
	if (strncmp(a, "keyboard_press:", 15) == 0) vk = atoi(a + 15);
	else if (strncmp(a, "keyboard_release:", 17) == 0) vk = atoi(a + 17);
	else return 0;
	switch (vk) {
	case 2: return KEY_1;
	case 3: return KEY_2;
	case 4: return KEY_3;
	case 5: return KEY_4;
	case 6: return KEY_5;
	case 7: return KEY_6;
	case 8: return KEY_7;
	case 9: return KEY_8;
	case 10: return KEY_9;
	case 11: return KEY_0;
	case 57: return KEY_SPACE;
	case 30: return KEY_A;
	case 31: return KEY_S;
	case 32: return KEY_D;
	case 16: return KEY_W;
	case 42: return KEY_LEFTSHIFT;
	case 56: return KEY_LEFTALT;
	case 58: return KEY_CAPSLOCK;
	case 17: return KEY_Q;
	case 18: return KEY_E;
	case 19: return KEY_R;
	case 20: return KEY_T;
	case 33: return KEY_F;
	case 34: return KEY_G;
	case 35: return KEY_H;
	case 44: return KEY_Z;
	case 45: return KEY_X;
	case 46: return KEY_C;
	case 47: return KEY_V;
	case 48: return KEY_B;
	case 49: return KEY_N;
	case 50: return KEY_M;
	default: return 0;
	}
}

static void mumu_add_step(struct km_binding *b, enum km_step_type type,
		double x, double y, int ms) {
	if (b->nsteps >= KM_MAX_STEPS) return;
	struct km_step *s = &b->steps[b->nsteps++];
	memset(s, 0, sizeof(*s));
	s->type = type;
	s->x = x; s->y = y;
	s->ms = ms;
}

/* Convert one MuMu macro press/release action string list. */
static bool mumu_actions(struct km_binding *b, struct json_object *actions) {
	if (actions == NULL || !json_object_is_type(actions, json_type_array))
		return true;
	int n = json_object_array_length(actions);
	for (int i = 0; i < n; i++) {
		const char *a = json_object_get_string(json_object_array_get_idx(actions, i));
		char type[32];
		const char *arg;
		if (a == NULL) continue;
		mumu_action_type(a, type, sizeof(type));
		arg = strchr(a, ':'); arg = arg ? arg + 1 : "";

		if (strcmp(type, "click_rel") == 0) {
			double x, y;
			if (mumu_parse_rel(arg, &x, &y)) {
				struct km_binding *bb = b;
				mumu_add_step(bb, STEP_TAP, x, y, 50);
			}
		} else if (strcmp(type, "press_rel") == 0) {
			double x, y;
			if (mumu_parse_rel(arg, &x, &y))
				mumu_add_step(b, STEP_PRESS, x, y, 0);
		} else if (strcmp(type, "release_rel") == 0) {
			double x, y;
			if (mumu_parse_rel(arg, &x, &y))
				mumu_add_step(b, STEP_RELEASE, x, y, 0);
		} else if (strcmp(type, "sleep") == 0) {
			mumu_add_step(b, STEP_WAIT, 0, 0, atoi(arg));
		} else if (strcmp(type, "keyboard_press") == 0) {
			struct km_step *s;
			uint32_t code = mumu_step_key(a);
			if (code == 0) continue;
			if (b->nsteps >= KM_MAX_STEPS) continue;
			s = &b->steps[b->nsteps++];
			memset(s, 0, sizeof(*s));
			s->type = STEP_KEYDOWN;
			s->code = code;
		} else if (strcmp(type, "keyboard_release") == 0) {
			struct km_step *s;
			uint32_t code = mumu_step_key(a);
			if (code == 0) continue;
			if (b->nsteps >= KM_MAX_STEPS) continue;
			s = &b->steps[b->nsteps++];
			memset(s, 0, sizeof(*s));
			s->type = STEP_KEYUP;
			s->code = code;
		} else if (strcmp(type, "curve_rel") == 0) {
			/* curve_rel:(x,y);(x,y)... - drag through the points */
			struct km_step *s;
			const char *p = arg;
			if (b->nsteps >= KM_MAX_STEPS) continue;
			s = &b->steps[b->nsteps++];
			memset(s, 0, sizeof(*s));
			s->type = STEP_SWIPE;
			while (p && *p && s->npts < 16) {
				double x, y;
				if (mumu_parse_rel(p, &x, &y)) {
					s->pts[s->npts][0] = x;
					s->pts[s->npts][1] = y;
					s->npts++;
				}
				p = strchr(p, ';');
				if (p) p++;
			}
			if (s->npts < 2) { b->nsteps--; continue; }
			s->x = s->pts[0][0]; s->y = s->pts[0][1];
			s->x2 = s->pts[s->npts - 1][0];
			s->y2 = s->pts[s->npts - 1][1];
			s->ms = 120 + 40 * (s->npts - 1);
			if (s->ms > 1000) s->ms = 1000;
		} else if (strcmp(type, "start_loop") == 0) {
			struct km_step *s;
			if (b->nsteps >= KM_MAX_STEPS) continue;
			s = &b->steps[b->nsteps++];
			memset(s, 0, sizeof(*s));
			s->type = STEP_LOOP;
			if (strncmp(arg, "until_release", 13) == 0) {
				s->until_release = true;
				s->count = 0;
			} else {
				s->count = atoi(arg);
				if (s->count <= 0) { s->count = 1; }
			}
		} else if (strcmp(type, "stop_loop") == 0) {
			struct km_step *s;
			if (b->nsteps >= KM_MAX_STEPS) continue;
			s = &b->steps[b->nsteps++];
			memset(s, 0, sizeof(*s));
			s->type = STEP_ENDLOOP;
		} else if (strcmp(type, "mouselocked_switch") == 0 ||
				strcmp(type, "keyboard_switch") == 0) {
			/* handled at profile level; nothing to inject */
		} else if (strcmp(type, "sleep") != 0) {
			b->x = b->x; /* unknown, ignore */
		}
	}
	return true;
}

/* Map a MuMu virtual_key number to an evdev code. MuMu uses Windows VK codes
 * for some and its own ids for others; scancode is set1-8 in the file. */
static uint32_t mumu_evdev(struct json_object *key) {
	const char *text = jstr(key, "text", NULL);
	const char *dev = jstr(key, "device", "keyboard");
	uint32_t code;

	if (text == NULL) return 0;
	if (strcmp(text, "wheel_up_mouse") == 0) return KM_WHEEL_UP;
	if (strcmp(text, "wheel_down_mouse") == 0) return KM_WHEEL_DOWN;
	if (strcmp(dev, "mouse") == 0) {
		if (strcmp(text, "right_mouse") == 0) return BTN_RIGHT;
		if (strcmp(text, "middle_mouse") == 0) return BTN_MIDDLE;
		if (strcmp(text, "forward_mouse") == 0) return BTN_FORWARD;
		if (strcmp(text, "back_mouse") == 0) return BTN_SIDE;
		return 0;
	}
	if (strcmp(text, "Caps") == 0) return KEY_CAPSLOCK;
	if (strcmp(text, "Space") == 0) return KEY_SPACE;
	if (strcmp(text, "Enter") == 0) return KEY_ENTER;
	if (strcmp(text, "Shift") == 0) return KEY_LEFTSHIFT;
	if (strcmp(text, "Alt") == 0) return KEY_LEFTALT;
	if (strcmp(text, "Control") == 0 || strcmp(text, "Ctrl") == 0) return KEY_LEFTCTRL;
	if (strcmp(text, "Tab") == 0) return KEY_TAB;
	if (strcmp(text, "Esc") == 0 || strcmp(text, "Escape") == 0) return KEY_ESC;
	if (strlen(text) == 1) {
		char buf[16];
		snprintf(buf, sizeof(buf), "%c", toupper((unsigned char)text[0]));
		if (text[0] >= '0' && text[0] <= '9')
			snprintf(buf, sizeof(buf), "KEY_%c", text[0]);
		else if (text[0] >= 'A' && text[0] <= 'Z')
			snprintf(buf, sizeof(buf), "KEY_%c", text[0]);
		else if (text[0] == '-')
			snprintf(buf, sizeof(buf), "KEY_MINUS");
		else if (text[0] == '=')
			snprintf(buf, sizeof(buf), "KEY_EQUAL");
		else
			snprintf(buf, sizeof(buf), "KEY_%c", text[0]);
		code = key_code(buf);
		if (code != 0) return code;
	}
	/* fall back to scancode (set 1, 8 offset) */
	{
		int scan = jint(key, "scan_code", 0);
		if (scan > 0) {
			const char *name = libevdev_event_code_get_name(EV_KEY, scan + 8);
			if (name != NULL) {
				code = key_code(name);
				if (code != 0) return code;
			}
		}
	}
	return 0;
}


/* Parse one MuMu profile (root object with "keymaps"). Works for both the
 * editor format and the runtime format (both carry keymaps[]). */
static int parse_mumu_profile(struct km_profile *p, struct json_object *root,
		const char *app, const char *scheme) {
	struct json_object *arr = NULL, *info = NULL;
	int n, added = 0;

	p->app = NULL;
	p->scheme = NULL;
	if (json_object_object_get_ex(root, "app", &info) &&
			json_object_is_type(info, json_type_string))
		p->app = strdup(json_object_get_string(info));
	if (p->app == NULL)
		p->app = strdup(app);
	if (json_object_object_get_ex(root, "name", &info) &&
			json_object_is_type(info, json_type_string))
		p->scheme = strdup(json_object_get_string(info));
	if (p->scheme == NULL)
		p->scheme = strdup(scheme);

	if (!json_object_object_get_ex(root, "keymaps", &arr) ||
			!json_object_is_type(arr, json_type_array))
		return 0;
	n = json_object_array_length(arr);
	p->b = calloc(n > 0 ? n : 1, sizeof(*p->b));

	for (int i = 0; i < n; i++) {
		struct json_object *o = json_object_array_get_idx(arr, i);
		struct km_binding b;
		struct json_object *key = NULL, *pos = NULL, *icon = NULL;
		const char *type = jstr(o, "type", "Click");
		double px = 0.5, py = 0.5;
		char label[24];

		memset(&b, 0, sizeof(b));
		b.sens = 1.0;
		b.rx = 0.5; b.ry = 0.1; b.rw = 0.45; b.rh = 0.7;
		b.slot = -1;
		b.bunch_next = -1;
		b.clicks_left = 0;

		if (json_object_object_get_ex(o, "icon", &icon))
			json_object_object_get_ex(icon, "rel_position", &pos);
		if (pos == NULL) json_object_object_get_ex(o, "rel_work_position", &pos);
		if (pos == NULL) json_object_object_get_ex(o, "icon", &icon);
		if (json_object_object_get_ex(o, "rel_work_position", &pos)) {
			px = jnum(pos, "rel_x", 0.5);
			py = jnum(pos, "rel_y", 0.5);
		} else {
			px = jnum(o, "x", 0.5);
			py = jnum(o, "y", 0.5);
		}

		if (json_object_object_get_ex(o, "key", &key)) {
			const char *kt = jstr(key, "text", "");
			b.evdev = mumu_evdev(key);
			if (strcmp(kt, "right_mouse") == 0) snprintf(label, sizeof(label), "RMB");
			else if (strcmp(kt, "left_mouse") == 0) snprintf(label, sizeof(label), "LMB");
			else if (strcmp(kt, "middle_mouse") == 0) snprintf(label, sizeof(label), "MMB");
			else if (strcmp(kt, "forward_mouse") == 0) snprintf(label, sizeof(label), "FWD");
			else if (strcmp(kt, "back_mouse") == 0) snprintf(label, sizeof(label), "BACK");
			else if (strcmp(kt, "wheel_up_mouse") == 0) snprintf(label, sizeof(label), "WHEEL\u2191");
			else if (strcmp(kt, "wheel_down_mouse") == 0) snprintf(label, sizeof(label), "WHEEL\u2193");
			else snprintf(label, sizeof(label), "%s", kt);
			if (label[0] == '\0') key_label(b.evdev, label, sizeof(label));
		} else {
			b.evdev = key_code(jstr(o, "key", ""));
			key_label(b.evdev, label, sizeof(label));
		}
		if (b.evdev == 0) continue; /* an icon-only item */
		snprintf(b.keyname, sizeof(b.keyname), "%s", label);
		b.x = px; b.y = py;

		if (strcmp(type, "Click") == 0) {
			b.kind = KM_TAP;
			b.hold_ms = 0;
		} else if (strcmp(type, "BunchClick") == 0) {
			const char *bt = jstr(o, "bunch_click_type", "Continue");
			b.kind = KM_BUNCH;
			b.one_off = strcmp(bt, "One_Off") == 0;
			if (b.one_off) {
				b.clicks = jint(o, "bunch_click_one_off_number", 20);
				b.interval_ms = 50;
			} else {
				b.clicks = jint(o, "bunch_click_continue_number", 4);
				if (b.clicks < 1) b.clicks = 1;
				b.interval_ms = 1000 / b.clicks;
			}
		} else if (strcmp(type, "Observe") == 0) {
			struct json_object *pol = NULL;
			b.kind = KM_LOOK;
			b.toggle = false;
			b.sens = jnum(o, "sensitivity", 1.0);
			b.sens_x = jnum(o, "sensitivity_x", 30);
			b.sens_y = jnum(o, "sensitivity_y", 30);
			/* the observe icon marks the look area origin/centre */
			b.rx = clamp01(px) - 0.1;
			b.ry = clamp01(py) - 0.1;
			b.rw = 0.2;
			b.rh = 0.2;
			(void)pol;
		} else if (strcmp(type, "Macro") == 0) {
			struct json_object *acts = NULL;
			b.kind = KM_MACRO;
			b.x = px; b.y = py;
			if (json_object_object_get_ex(o, "press_actions", &acts))
				mumu_actions(&b, acts);
			if (json_object_object_get_ex(o, "release_actions", &acts))
				mumu_actions(&b, acts);
			if (b.nsteps == 0) {
				/* pure toggle macros (mouse lock) still need a binding */
				/* skip for now */
				continue;
			}
		} else {
			continue;
		}
		p->b[p->nb++] = b;
		added++;
	}
	return added;
}

static bool ends_with_json(const char *name) {
	size_t n = strlen(name);
	return n > 5 && strcmp(name + n - 5, ".json") == 0;
}

static bool is_mumu(struct json_object *root) {
	struct json_object *arr = NULL;
	return json_object_object_get_ex(root, "keymaps", &arr) &&
		json_object_is_type(arr, json_type_array);
}

/* Extract app name from filename: "com.netease.tom-牛杰.json" -> "com.netease.tom". */
static void app_from_filename(const char *fname, char *out, size_t n) {
	char tmp[256];
	char *dash;
	snprintf(tmp, sizeof(tmp), "%s", fname);
	dash = strchr(tmp, '-');
	if (dash) *dash = '\0';
	snprintf(out, n, "%s", tmp);
}

static void add_profile(struct km *km, struct km_profile *p) {
	struct km_profile *grown = realloc(km->profiles,
		(km->nprofiles + 1) * sizeof(*km->profiles));
	if (grown == NULL) {
		free(p->app); free(p->scheme); free(p->b);
		return;
	}
	km->profiles = grown;
	km->profiles[km->nprofiles++] = *p;
}

static void load_dir(struct km *km, const char *dir, const char *app_hint, int depth);

static void load_file(struct km *km, const char *path, const char *fname,
		const char *app_hint) {
	struct json_object *root = json_object_from_file(path);
	struct km_profile p;
	char stem[256];
	const char *dash;
	size_t len;

	if (root == NULL) {
		fprintf(stderr, "keymap: cannot parse %s\n", fname);
		return;
	}
	/* no extension */
	snprintf(stem, sizeof(stem), "%s", fname);
	len = strlen(stem);
	if (len > 5) stem[len - 5] = '\0';

	memset(&p, 0, sizeof(p));
	if (is_mumu(root)) {
		/* MuMu: app from the directory, else the filename before '-';
		 * scheme from the filename suffix or the root "name" */
		char app[256];
		const char *sch;
		/* a filename that carries a package name (has a dot) wins over
		 * the directory name; "imported/" or "牛杰/" style folders do not */
		if (strchr(stem, '.') != NULL) {
			snprintf(app, sizeof(app), "%s", stem);
			dash = strchr(app, '-');
			if (dash) { char *d = strchr(app, '-'); *d = '\0'; }
		} else if (app_hint != NULL && app_hint[0] != '\0') {
			snprintf(app, sizeof(app), "%s", app_hint);
		} else {
			snprintf(app, sizeof(app), "%s", stem);
		}
		dash = strchr(stem, '-');
		sch = (dash && dash[1]) ? dash + 1 : "default";
		parse_mumu_profile(&p, root, app, sch);
		p.from_mumu = true;
	} else {
		/* our schema: app from "app" or the containing directory, scheme from
		 * "scheme" or the filename stem */
		/* <app>/<scheme>.json uses the directory as app; a flat
		 * <app>.json uses the filename stem as app and "default" as scheme */
		const char *app = app_hint ? app_hint : stem;
		const char *sch = (app_hint != NULL && stem[0] != '\0')
			? stem : "default";
		if (strchr(stem, '.') != NULL) { app = stem; sch = "default"; }
		parse_schema_profile(&p, root, app, sch);
	}
	json_object_put(root);
	if (p.nb == 0) {
		free(p.app); free(p.scheme); free(p.b);
		return;
	}
	add_profile(km, &p);
}

static void load_dir(struct km *km, const char *dir, const char *app_hint, int depth) {
	DIR *d = opendir(dir);
	struct dirent *de;
	if (d == NULL) return;
	while ((de = readdir(d)) != NULL) {
		struct stat st;
		char *path;
		size_t len = strlen(dir) + strlen(de->d_name) + 2;
		if (de->d_name[0] == '.') continue;
		path = malloc(len);
		if (path == NULL) break;
		snprintf(path, len, "%s/%s", dir, de->d_name);
		if (stat(path, &st) != 0) { free(path); continue; }
		if (S_ISDIR(st.st_mode)) {
			if (depth < 2)
				load_dir(km, path, de->d_name, depth + 1);
		} else if (S_ISREG(st.st_mode) && ends_with_json(de->d_name)) {
			load_file(km, path, de->d_name, app_hint);
		}
		free(path);
	}
	closedir(d);
}

static void clear_touches(struct km *km) {
	uint32_t time = km->ops.time_ms ? km->ops.time_ms(km->ops.ctx) : 0;
	for (int pi = 0; pi < km->nprofiles; pi++) {
		struct km_profile *p = &km->profiles[pi];
		for (int bi = 0; bi < p->nb; bi++) {
			struct km_binding *b = &p->b[bi];
			if (b->active && b->slot >= 0 && km->ops.touch_up)
				km->ops.touch_up(km->ops.ctx, b->slot, time);
			b->active = false; b->slot = -1;
			b->tap_until = 0; b->bunch_next = -1; b->bunch_down = false;
			for (int d = 0; d < b->ndirs; d++) b->dirs[d].held = false;
		}
	}
	for (int i = 0; i < KM_MAX_SLOTS; i++) {
		struct km_action *a = &km->actions[i];
		if (a->used && a->slot >= 0 && km->ops.touch_up)
			km->ops.touch_up(km->ops.ctx, a->slot, time);
		a->used = false;
	}
	km->look_active = false;
}

static void free_profiles(struct km *km) {
	for (int i = 0; i < km->nprofiles; i++) {
		free(km->profiles[i].app);
		free(km->profiles[i].scheme);
		free(km->profiles[i].b);
	}
	free(km->profiles);
	km->profiles = NULL;
	km->nprofiles = 0;
}

static void load_all(struct km *km) {
	if (km->dir != NULL && km->dir[0] != '\0')
		load_dir(km, km->dir, NULL, 0);
}

struct km *km_load(const char *dir, const char *scheme, const struct km_ops *ops) {
	struct km *km;
	if (ops == NULL) { ops = &(struct km_ops){0}; }
	km = calloc(1, sizeof(*km));
	if (km == NULL) return NULL;
	km->ops = *ops;
	km->dir = strdup(dir ? dir : "");
	km->scheme = scheme ? strdup(scheme) : NULL;
	if (km->dir == NULL) { km_destroy(km); return NULL; }
	load_all(km);
	if (km->nprofiles == 0) { km_destroy(km); return NULL; }
	return km;
}

void km_reload(struct km *km) {
	if (km == NULL) return;
	clear_touches(km);
	free_profiles(km);
	load_all(km);
}

void km_destroy(struct km *km) {
	if (km == NULL) return;
	if (km->ops.touch_up) clear_touches(km);
	free_profiles(km);
	free(km->dir);
	free(km->scheme);
	free(km);
}

int km_dump(struct km *km) {
	int total = 0;
	if (km == NULL) {
		fprintf(stderr, "keymaps: none\n");
		return 0;
	}
	for (int i = 0; i < km->nprofiles; i++) {
		fprintf(stderr, "keymaps: %s [%s] (%d bindings)\n",
			km->profiles[i].app,
			km->profiles[i].scheme ? km->profiles[i].scheme : "default",
			km->profiles[i].nb);
		total += km->profiles[i].nb;
	}
	return total;
}

/* Exact app_id, then without a leading "waydroid.", then "default". With a
 * scheme set only profiles carrying that scheme match. Hand-written profiles
 * win over imported MuMu ones when both cover the same app/scheme. */
static struct km_profile *find_profile(struct km *km, const char *app) {
	struct km_profile *def = NULL;
	const char *bare;

	if (km == NULL || km->nprofiles == 0) return NULL;
	if (app == NULL) app = "";
	bare = strncmp(app, "waydroid.", 9) == 0 ? app + 9 : app;

	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < km->nprofiles; i++) {
			struct km_profile *p = &km->profiles[i];
			bool match_app;
			if (pass == 0 && p->from_mumu) continue;
			if (pass == 1 && !p->from_mumu) continue;
			if (km->scheme != NULL &&
					(p->scheme == NULL || strcmp(p->scheme, km->scheme) != 0))
				continue;
			match_app = (app[0] && strcmp(p->app, app) == 0) ||
				(bare[0] && strcmp(p->app, bare) == 0);
			if (match_app) return p;
			if (strcmp(p->app, "default") == 0 && def == NULL) def = p;
		}
	}
	/* no scheme match: fall back to any scheme for that app, then default */
	if (km->scheme != NULL) {
		for (int i = 0; i < km->nprofiles; i++) {
			struct km_profile *p = &km->profiles[i];
			bool match_app = (app[0] && strcmp(p->app, app) == 0) ||
				(bare[0] && strcmp(p->app, bare) == 0);
			if (match_app && def == NULL) def = p;
		}
	}
	if (def == NULL) {
		for (int i = 0; i < km->nprofiles; i++) {
			if (strcmp(km->profiles[i].app, "default") == 0) {
				def = &km->profiles[i];
				break;
			}
		}
	}
	return def;
}

int km_items(struct km *km, const char *app, struct km_item *out, int max) {
	struct km_profile *p;
	int n = 0;
	if (km == NULL) return 0;
	if (app == NULL) app = km->ops.focused_app ? km->ops.focused_app(km->ops.ctx) : NULL;
	p = find_profile(km, app);
	if (p == NULL) return 0;
	for (int i = 0; i < p->nb && n < max; i++) {
		struct km_binding *b = &p->b[i];
		struct km_item *it = &out[n++];
		memset(it, 0, sizeof(*it));
		switch (b->kind) {
		case KM_TAP: snprintf(it->type, sizeof(it->type), "tap"); break;
		case KM_BUNCH: snprintf(it->type, sizeof(it->type), "bunch"); break;
		case KM_SWIPE: snprintf(it->type, sizeof(it->type), "swipe"); break;
		case KM_JOYSTICK: snprintf(it->type, sizeof(it->type), "joystick"); break;
		case KM_LOOK: snprintf(it->type, sizeof(it->type), "look"); break;
		case KM_MACRO: snprintf(it->type, sizeof(it->type), "macro"); break;
		}
		snprintf(it->key, sizeof(it->key), "%s", b->keyname);
		it->x = b->x; it->y = b->y;
		it->x2 = b->x2; it->y2 = b->y2;
		it->active = b->active;
	}
	return n;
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

/* Mouse is finger 0; keymap touches use 1..9. */
static int slot_alloc(struct km *km) {
	for (int i = 1; i < KM_TOUCH_IDS; i++) if (!slot_busy(km, i)) return i;
	return -1;
}

static void touch_down(struct km *km, int slot, double fx, double fy, uint32_t time) {
	double vx = clamp01(fx) * km->ops.width(km->ops.ctx);
	double vy = clamp01(fy) * km->ops.height(km->ops.ctx);
	if (km->ops.touch_down) km->ops.touch_down(km->ops.ctx, slot, vx, vy, time);
}
static void touch_move(struct km *km, int slot, double fx, double fy, uint32_t time) {
	double vx = clamp01(fx) * km->ops.width(km->ops.ctx);
	double vy = clamp01(fy) * km->ops.height(km->ops.ctx);
	if (km->ops.touch_move) km->ops.touch_move(km->ops.ctx, slot, vx, vy, time);
}
static void touch_up(struct km *km, int slot, uint32_t time) {
	if (km->ops.touch_up) km->ops.touch_up(km->ops.ctx, slot, time);
}

static void look_update_active(struct km *km) {
	bool any = false;
	for (int pi = 0; pi < km->nprofiles; pi++) {
		struct km_profile *p = &km->profiles[pi];
		for (int bi = 0; bi < p->nb; bi++)
			if (p->b[bi].kind == KM_LOOK && p->b[bi].active) any = true;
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
	/* first move a little so the game sees a drag, not a tap */
	touch_move(km, slot, clamp01(b->jx + 0.002), clamp01(b->jy + 0.002), time);
	look_update_active(km);
}

static void look_stop(struct km *km, struct km_binding *b, uint32_t time) {
	if (!b->active) return;
	b->active = false;
	touch_up(km, b->slot, time);
	b->slot = -1;
	look_update_active(km);
}

/* ---- actions ---- */

static bool action_find_free(struct km *km, int *idx) {
	for (int i = 0; i < KM_MAX_SLOTS; i++) {
		if (!km->actions[i].used) { *idx = i; return true; }
	}
	return false;
}

static bool macro_start(struct km *km, struct km_action *a, uint32_t time) {
	/* entry: push a state; complex loop logic lives in macro_run */
	a->step = 0;
	a->phase = 0;
	a->loop_depth = 0;
	a->nheld = 0;
	a->nheld_keys = 0;
	a->nheld_buttons = 0;
	a->start = now_ms();
	for (int i = 0; i < a->nsteps; i++) {
		if (a->steps[i].type == STEP_LOOP &&
				!a->steps[i].until_release) {
			int count = a->steps[i].count;
			/* skip loop bodies that are a fixed count of simple clicks?
			 * handled in macro_run via loop counters */
			(void)count;
		}
	}
	(void)time;
	return false; /* needs ticking */
}

static void macro_release_held(struct km *km, struct km_action *a, uint32_t time) {
	for (int i = 0; i < a->nheld; i++)
		touch_up(km, a->held[i].slot, time);
	a->nheld = 0;
	for (int i = 0; i < a->nheld_keys; i++)
		if (km->ops.raw_key) km->ops.raw_key(km->ops.ctx, a->held_keys[i], false);
	a->nheld_keys = 0;
	for (int i = 0; i < a->nheld_buttons; i++)
		if (km->ops.raw_button) km->ops.raw_button(km->ops.ctx, a->held_buttons[i], false);
	a->nheld_buttons = 0;
}

static void macro_step_back(struct km_action *a) {
	a->phase = 0;
	a->start = now_ms();
}

/* Run a macro until it blocks. Returns true when finished. */
static bool macro_run(struct km *km, struct km_action *a, uint32_t time) {
	for (;;) {
		const struct km_step *s;
		int64_t elapsed;

		if (a->step < 0) a->step = 0;
		if (a->step >= a->nsteps) {
			if (a->loop_depth > 0) {
				int d = --a->loop_depth;
				if (a->loop_forever[d] && a->owner->pressed) {
					a->step = a->loop_start[d] + 1;
					a->loop_iter[d]++;
					continue;
				}
				if (!a->loop_forever[d] &&
						a->loop_iter[d] + 1 < a->steps[a->loop_start[d]].count) {
					a->loop_iter[d]++;
					a->step = a->loop_start[d] + 1;
					continue;
				}
			}
			return true;
		}
		s = &a->steps[a->step];
		elapsed = now_ms() - a->start;

		if (s->type == STEP_LOOP) {
			/* skip empty loops with a fixed count */
			if (a->loop_depth < KM_MAX_LOOPS &&
					!s->until_release && s->count <= 1) {
				/* count<=1: just enter body once without a counter */
			}
			if (a->loop_depth < KM_MAX_LOOPS) {
				int d = a->loop_depth++;
				a->loop_start[d] = a->step;
				a->loop_iter[d] = 0;
				a->loop_forever[d] = s->until_release;
			}
			a->step++;
			continue;
		}
		if (s->type == STEP_ENDLOOP) {
			if (a->loop_depth > 0) {
				int d = a->loop_depth - 1;
				a->loop_iter[d]++;
				if (a->loop_forever[d]
						? a->owner->pressed
						: a->loop_iter[d] < a->steps[a->loop_start[d]].count) {
					a->step = a->loop_start[d] + 1;
					continue;
				}
				a->loop_depth--;
				a->step++;
				continue;
			}
			a->step++;
			continue;
		}

		if (a->phase == 0) {
			switch (s->type) {
			case STEP_WAIT:
				a->phase = 1; break;
			case STEP_TAP: {
				int slot = slot_alloc(km);
				if (slot < 0) { a->phase = 1; break; }
				a->slot = slot;
				a->tx = s->x; a->ty = s->y;
				touch_down(km, slot, s->x, s->y, time);
				break;
			}
			case STEP_SWIPE:
				if (a->slot < 0) a->slot = slot_alloc(km);
				if (a->slot < 0) { a->phase = 1; break; }
				a->tx = s->x; a->ty = s->y;
				touch_down(km, a->slot, clamp01(s->x), clamp01(s->y), time);
				break;
			case STEP_PRESS:
				if (a->slot < 0) a->slot = slot_alloc(km);
				if (a->slot >= 0) {
					struct km_raw_touch *h = &a->held[a->nheld++];
					h->slot = a->slot;
					h->x = s->x; h->y = s->y;
					touch_down(km, h->slot, h->x, h->y, time);
					/* cause a tiny move so the game sees the hold */
					touch_move(km, h->slot, clamp01(h->x + 0.002), clamp01(h->y), time);
					a->slot = -1;
				}
				a->step++; a->phase = 0; continue;
			case STEP_RELEASE:
				for (int i = 0; i < a->nheld; i++) {
					if (fabs(a->held[i].x - s->x) < 0.02 &&
							fabs(a->held[i].y - s->y) < 0.02) {
						touch_up(km, a->held[i].slot, time);
						a->held[i] = a->held[--a->nheld];
						break;
					}
				}
				a->step++; a->phase = 0; continue;
			case STEP_KEYDOWN:
				if (km->ops.raw_key) km->ops.raw_key(km->ops.ctx, s->code, true);
				a->held_keys[a->nheld_keys++] = s->code;
				a->step++; a->phase = 0; continue;
			case STEP_KEYUP:
				if (km->ops.raw_key) km->ops.raw_key(km->ops.ctx, s->code, false);
				a->step++; a->phase = 0; continue;
			case STEP_BUTTONDOWN:
				if (km->ops.raw_button) km->ops.raw_button(km->ops.ctx, s->code, true);
				a->held_buttons[a->nheld_buttons++] = s->code;
				a->step++; a->phase = 0; continue;
			case STEP_BUTTONUP:
				if (km->ops.raw_button) km->ops.raw_button(km->ops.ctx, s->code, false);
				a->step++; a->phase = 0; continue;
			default: break;
			}
			a->start = now_ms();
			a->phase = 1;
			return false;
		}

		switch (s->type) {
		case STEP_WAIT:
			if (elapsed < s->ms) return false;
			a->step++; a->phase = 0;
			continue;
		case STEP_TAP:
		case STEP_SWIPE:
			if (s->ms > 0 && elapsed < s->ms) return false;
			touch_up(km, a->slot, time);
			a->slot = -1;
			a->step++; a->phase = 0;
			continue;
		case STEP_PRESS:
		case STEP_RELEASE:
			a->step++; a->phase = 0;
			continue;
		default:
			a->step++; a->phase = 0;
			continue;
		}
	}
}

static bool macro_finish(struct km *km, struct km_action *a, uint32_t time) {
	macro_release_held(km, a, time);
	if (a->slot >= 0) {
		touch_up(km, a->slot, time);
		a->slot = -1;
	}
	return true;
}

static bool action_start(struct km *km, struct km_binding *b) {
	uint32_t time = km->ops.time_ms(km->ops.ctx);
	int slot = slot_alloc(km);
	int idx;
	if (slot < 0) return false;
	if (!action_find_free(km, &idx)) return false;
	{
		struct km_action *a = &km->actions[idx];
		memset(a, 0, sizeof(*a));
		a->used = true;
		a->slot = -1;
		a->owner = b;
		a->start = now_ms();
		b->slot = slot;
		b->active = true;
		if (b->kind == KM_SWIPE) {
			a->fx = b->x; a->fy = b->y;
			a->tx = b->x2; a->ty = b->y2;
			a->dur = b->ms;
			a->slot = slot;
			touch_down(km, slot, a->fx, a->fy, time);
		} else {
			a->steps = b->steps;
			a->nsteps = b->nsteps;
			macro_start(km, a, time);
		}
		if (km->ops.wake) km->ops.wake(km->ops.ctx);
		return true;
	}
}

static bool action_stop(struct km *km, struct km_binding *b) {
	uint32_t time = km->ops.time_ms(km->ops.ctx);
	for (int i = 0; i < KM_MAX_SLOTS; i++) {
		struct km_action *a = &km->actions[i];
		if (!a->used || a->owner != b) continue;
		macro_finish(km, a, time);
		b->active = false; b->slot = -1;
		a->used = false;
		return true;
	}
	return false;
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

/* ---- key events ---- */

static bool bunch_start(struct km *km, struct km_binding *b, uint32_t time) {
	int slot = slot_alloc(km);
	if (slot < 0) return false;
	b->slot = slot;
	b->bunch_slot = slot;
	b->clicks_left = b->one_off ? b->clicks : 0;
	b->bunch_down = false;
	b->bunch_next = 0; /* fire on the next tick */
	b->active = true;
	(void)time;
	if (km->ops.wake) km->ops.wake(km->ops.ctx);
	return true;
}

static void bunch_stop(struct km *km, struct km_binding *b, uint32_t time) {
	if (b->bunch_down) {
		touch_up(km, b->slot, time);
		b->bunch_down = false;
	}
	b->active = false;
	b->bunch_next = -1;
	b->slot = -1;
}

/* Advance bunch clicks. Returns true while more work is pending. */
static bool bunch_tick(struct km *km, struct km_binding *b, uint32_t time, int64_t now) {
	if (!b->active || b->bunch_next < 0) return false;
	if (b->bunch_next > 0 && now < b->bunch_next) return true;
	if (b->bunch_down) {
		touch_up(km, b->slot, time);
		b->bunch_down = false;
		b->bunch_next = now + 30;
		return true;
	}
	if (b->one_off) {
		if (b->clicks_left <= 0) {
			bunch_stop(km, b, time);
			return false;
		}
		b->clicks_left--;
		touch_down(km, b->slot, b->x, b->y, time);
		b->bunch_down = true;
		b->bunch_next = now + 40;
		return b->clicks_left > 0 || b->bunch_down;
	}
	if (!b->pressed) {
		bunch_stop(km, b, time);
		return false;
	}
	touch_down(km, b->slot, b->x, b->y, time);
	b->bunch_down = true;
	b->bunch_next = now + b->interval_ms;
	return true;
}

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
				b->pressed = true;
				b->tap_until = 0;
				touch_down(km, slot, b->x, b->y, time);
				if (b->hold_ms > 0) {
					b->tap_until = now_ms() + b->hold_ms;
					if (km->ops.wake) km->ops.wake(km->ops.ctx);
				}
			} else if (b->active && b->tap_until == 0) {
				int slot = b->slot;
				b->active = false;
				b->slot = -1;
				if (slot >= 0) touch_up(km, slot, time);
			}
			return true;

		case KM_BUNCH:
			if (pressed) {
				if (b->active) return true;
				b->pressed = true;
				if (!bunch_start(km, b, time)) { b->active = false; }
			} else {
				b->pressed = false;
				if (b->one_off) return true; /* keeps clicking */
				if (b->active) bunch_stop(km, b, time);
			}
			return true;

		case KM_SWIPE:
			if (!pressed || b->active) return true;
			if (!action_start(km, b)) b->active = false;
			return true;

		case KM_MACRO:
			if (pressed) {
				if (b->active) return true;
				b->pressed = true;
				if (!action_start(km, b)) { b->active = false; b->pressed = false; }
			} else {
				b->pressed = false;
				/* release_actions in MuMu semantics: loops that run until
				 * the key is released stop here and held touches release */
				for (int ai = 0; ai < KM_MAX_SLOTS; ai++) {
					struct km_action *a = &km->actions[ai];
					if (!a->used || a->owner != b) continue;
					macro_release_held(km, a, time);
				}
			}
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
	double w, h;
	bool handled = false;
	if (km == NULL || !km->look_active) return false;
	w = (double)km->ops.width(km->ops.ctx);
	h = (double)km->ops.height(km->ops.ctx);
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
			if (b->kind == KM_BUNCH && b->active) {
				if (bunch_tick(km, b, time, now))
					busy = true;
			}
		}
	}

	for (int i = 0; i < KM_MAX_SLOTS; i++) {
		struct km_action *a = &km->actions[i];
		if (!a->used) continue;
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
				busy = true;
			}
		} else {
			if (macro_run(km, a, time)) {
				macro_finish(km, a, time);
				a->owner->active = false;
				a->owner->slot = -1;
				a->used = false;
			} else {
				busy = true;
			}
		}
	}

	return busy;
}

/* ---- import and list ---- */

int km_import(const char *keymap_dir, const char *source) {
	struct stat st;
	char dest[1024];
	int copied = 0;
	if (keymap_dir == NULL || source == NULL) return -1;
	snprintf(dest, sizeof(dest), "%s/imported", keymap_dir);
	mkdir(keymap_dir, 0755);
	if (mkdir(dest, 0755) != 0 && errno != EEXIST) return -1;
	if (stat(source, &st) != 0) return -1;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(source);
		struct dirent *de;
		if (d == NULL) return -1;
		while ((de = readdir(d)) != NULL) {
			char src[1024], dst[1024];
			FILE *in, *outf;
			char buf[65536];
			size_t n;
			if (!ends_with_json(de->d_name)) continue;
			snprintf(src, sizeof(src), "%s/%s", source, de->d_name);
			snprintf(dst, sizeof(dst), "%s/%s", dest, de->d_name);
			in = fopen(src, "rb");
			if (in == NULL) continue;
			outf = fopen(dst, "wb");
			if (outf == NULL) { fclose(in); continue; }
			while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
				fwrite(buf, 1, n, outf);
			fclose(in);
			fclose(outf);
			copied++;
		}
		closedir(d);
		return copied;
	}
	if (S_ISREG(st.st_mode) && ends_with_json(source)) {
		const char *base = strrchr(source, '/');
		FILE *in, *outf;
		char buf[65536];
		size_t n;
		base = base ? base + 1 : source;
		snprintf(dest, sizeof(dest), "%s/imported/%s", keymap_dir, base);
		in = fopen(source, "rb");
		if (in == NULL) return -1;
		outf = fopen(dest, "wb");
		if (outf == NULL) { fclose(in); return -1; }
		while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
			fwrite(buf, 1, n, outf);
		fclose(in);
		fclose(outf);
		return 1;
	}
	return -1;
}

int km_list_schemes(const char *keymap_dir, char *out, size_t out_size) {
	DIR *d;
	struct dirent *de;
	size_t used = 0;
	int count = 0;
	if (out_size == 0) return 0;
	out[0] = '\0';
	if (keymap_dir == NULL) return 0;
	d = opendir(keymap_dir);
	if (d == NULL) return 0;
	while ((de = readdir(d)) != NULL) {
		char path[1024], stem[256];
		char *dash;
		size_t n;
		if (!ends_with_json(de->d_name) && de->d_name[0] != '.') {
			/* one level of subdirectories holds schema files or imports */
			struct stat st;
			snprintf(path, sizeof(path), "%s/%s", keymap_dir, de->d_name);
			if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
				DIR *sd = opendir(path);
				struct dirent *se;
				if (sd == NULL) continue;
				while ((se = readdir(sd)) != NULL) {
					char app[256], sch[256];
					if (!ends_with_json(se->d_name)) continue;
					snprintf(stem, sizeof(stem), "%s", se->d_name);
					n = strlen(stem);
					stem[n - 5] = '\0';
					dash = strchr(stem, '-');
					if (dash != NULL) {
						*dash = '\0';
						snprintf(app, sizeof(app), "%s", stem);
						snprintf(sch, sizeof(sch), "%s", dash + 1);
					} else {
						snprintf(app, sizeof(app), "%s", de->d_name);
						snprintf(sch, sizeof(sch), "%s", stem);
					}
					used += (size_t)snprintf(out + used,
						out_size > used ? out_size - used : 0,
						"%s\t%s\t%s\n", app, sch, de->d_name);
					if (used >= out_size) { closedir(sd); closedir(d); return count; }
					count++;
				}
				closedir(sd);
			}
			continue;
		}
		if (!ends_with_json(de->d_name)) continue;
		snprintf(stem, sizeof(stem), "%s", de->d_name);
		n = strlen(stem);
		stem[n - 5] = '\0';
		dash = strchr(stem, '-');
		if (dash != NULL) {
			*dash = '\0';
			used += (size_t)snprintf(out + used,
				out_size > used ? out_size - used : 0,
				"%s\t%s\tflat\n", stem, dash + 1);
		} else {
			used += (size_t)snprintf(out + used,
				out_size > used ? out_size - used : 0,
				"%s\t%s\tflat\n", stem, "default");
		}
		if (used >= out_size) break;
		count++;
	}
	closedir(d);
	return count;
}
