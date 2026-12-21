#define _GNU_SOURCE
/* HUD overlay: cairo-drawn wl_shm buffers composited by the scene graph. */
#include "overlay.h"

#include <cairo/cairo.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/util/log.h>
#include <pixman.h>
#include <time.h>
#include "keymap.h"

#define MAX_ITEMS 64
#define HINT_FADE_MS 1500
#define HINT_W 30
#define HINT_GAP 6
#define MARGIN 8

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

struct item_copy {
	char type[16];
	char key[24];
	double x, y, x2, y2;
	bool active;
};

struct overlay {
	struct wl_event_loop *loop;
	struct wl_event_source *timer;
	struct wlr_scene_tree *tree;
	struct wlr_scene_buffer *node;
	struct wlr_scene_buffer *node_below;
	struct wlr_buffer *buffer;
	int width, height;
	int buf_width, buf_height;
	bool hud_visible;
	bool editing;
	double editor_x, editor_y;
	int64_t reveal_until;
	char reveal_key[24];
	struct item_copy items[MAX_ITEMS];
	int nitems;
	int dirty;
};

struct miyu_gl_buffer {
	struct wlr_buffer base;
	unsigned char *data;
	size_t size;
};

static void gl_buffer_destroy(struct wlr_buffer *buffer) {
	struct miyu_gl_buffer *b = (struct miyu_gl_buffer *)buffer;
	free(b->data);
	free(b);
}

static bool gl_buffer_begin(struct wlr_buffer *buffer, uint32_t flags,
		void **data, uint32_t *format, size_t *stride) {
	struct miyu_gl_buffer *b = (struct miyu_gl_buffer *)buffer;
	(void)flags;
	*data = b->data;
	*format = 0x34325241; /* DRM_FORMAT_ARGB8888 */
	*stride = (size_t)buffer->width * 4;
	return true;
}

static void gl_buffer_end(struct wlr_buffer *buffer) { (void)buffer; }

static const struct wlr_buffer_impl gl_buffer_impl = {
	.destroy = gl_buffer_destroy,
	.begin_data_ptr_access = gl_buffer_begin,
	.end_data_ptr_access = gl_buffer_end,
};

static struct wlr_buffer *buffer_new(int w, int h) {
	struct miyu_gl_buffer *b = calloc(1, sizeof(*b));
	b->size = (size_t)w * h * 4;
	b->data = calloc(1, b->size);
	wlr_buffer_init(&b->base, &gl_buffer_impl, w, h);
	return &b->base;
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void paint(struct overlay *ov) {
	int w = ov->width, h = ov->height;
	unsigned char *pixels;
	cairo_surface_t *surf;
	cairo_t *cr;
	PangoLayout *layout;
	PangoFontDescription *font;
	bool draw = ov->hud_visible || ov->editing;
	int64_t now = now_ms();

	if (w <= 0 || h <= 0) return;
	if (ov->buf_width != w || ov->buf_height != h) {
		struct wlr_buffer *nb = buffer_new(w, h);
		if (ov->node != NULL)
			wlr_scene_buffer_set_buffer(ov->node, nb);
		wlr_log(WLR_INFO, "overlay: new buffer %dx%d", w, h);
		if (ov->buffer != NULL)
			wlr_buffer_drop(ov->buffer);
		ov->buffer = nb;
		ov->buf_width = w;
		ov->buf_height = h;
	}
	pixels = ((struct miyu_gl_buffer *)ov->buffer)->data;
	cairo_surface_t *image = cairo_image_surface_create_for_data(pixels,
		CAIRO_FORMAT_ARGB32, w, h, w * 4);
	surf = image;
	cr = cairo_create(surf);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	layout = pango_cairo_create_layout(cr);
	font = pango_font_description_from_string("Noto Sans CJK SC 10");
	pango_layout_set_font_description(layout, font);

	if (draw) {
		for (int i = 0; i < ov->nitems; i++) {
			struct item_copy *it = &ov->items[i];
			double cx = it->x * w, cy = it->y * h;
			bool hot = it->active || (ov->reveal_key[0] != '\0' &&
				strcmp(it->key, ov->reveal_key) == 0);
			bool show = ov->hud_visible || ov->editing || hot ||
				(now < ov->reveal_until && it->active);
			double r = 18;
			double alpha = hot ? 0.92 : (show ? 0.55 : 0.0);
			if (alpha <= 0.01) continue;
			cairo_set_source_rgba(cr, 0.08, 0.10, 0.15, alpha);
			rounded_rect(cr, cx - r, cy - r, 2 * r, 2 * r, 8);
			cairo_fill(cr);
			cairo_set_source_rgba(cr, hot ? 0.55 : 0.80, hot ? 0.80 : 0.88,
				hot ? 0.95 : 1.0, alpha);
			cairo_set_line_width(cr, hot ? 2.0 : 1.0);
			rounded_rect(cr, cx - r, cy - r, 2 * r, 2 * r, 8);
			cairo_stroke(cr);

			const char *label = it->key;
			if (strcmp(it->type, "joystick") == 0) label = "WASD";
			else if (strcmp(it->type, "look") == 0) label = it->key[0] ? it->key : "look";
			else if (strcmp(it->type, "macro") == 0) label = it->key[0] ? it->key : "M";
			pango_layout_set_text(layout, label, -1);
			int tw, th;
			pango_layout_get_pixel_size(layout, &tw, &th);
			cairo_set_source_rgba(cr, 1, 1, 1, alpha);
			cairo_move_to(cr, cx - tw / 2.0, cy - th / 2.0);
			pango_cairo_show_layout(cr, layout);

			/* swipe endpoint line */
			if (strcmp(it->type, "swipe") == 0) {
				double ex = it->x2 * w, ey = it->y2 * h;
				cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
				cairo_set_line_width(cr, 1.5);
				cairo_move_to(cr, cx, cy);
				cairo_line_to(cr, ex, ey);
				cairo_stroke(cr);
				cairo_arc(cr, ex, ey, 4, 0, 2 * M_PI);
				cairo_fill(cr);
			}
		}
	}

	if (ov->editing) {
		double ex = ov->editor_x * w, ey = ov->editor_y * h;
		cairo_set_source_rgba(cr, 0.3, 0.85, 0.4, 0.9);
		cairo_set_line_width(cr, 2.0);
		cairo_arc(cr, ex, ey, 12, 0, 2 * M_PI);
		cairo_stroke(cr);
		cairo_move_to(cr, ex - 18, ey);
		cairo_line_to(cr, ex + 18, ey);
		cairo_move_to(cr, ex, ey - 18);
		cairo_line_to(cr, ex, ey + 18);
		cairo_stroke(cr);
	}

	wlr_log(WLR_DEBUG, "overlay: paint draw=%d items=%d first=%s alpha?",
		draw, ov->nitems, ov->nitems ? ov->items[0].key : "-");
	pango_font_description_free(font);
	g_object_unref(layout);
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	wlr_log(WLR_DEBUG, "overlay: pixel center=%02x%02x%02x%02x",
		pixels[(h/2*w + w/2)*4+0], pixels[(h/2*w + w/2)*4+1],
		pixels[(h/2*w + w/2)*4+2], pixels[(h/2*w + w/2)*4+3]);
	if (ov->node != NULL) {
		pixman_region32_t damage;
		pixman_region32_init_rect(&damage, 0, 0, w, h);
		wlr_scene_buffer_set_buffer_with_damage(ov->node, ov->buffer, &damage);
		pixman_region32_fini(&damage);
	}
}

static int timer_cb(void *data) {
	struct overlay *ov = data;
	int64_t now = now_ms();
	bool again = false;
	if (ov->reveal_until > 0 && now < ov->reveal_until) {
		wl_event_source_timer_update(ov->timer, 100);
		again = true;
	}
	if (!again && ov->reveal_key[0] != '\0') {
		ov->reveal_key[0] = '\0';
		ov->dirty = 1;
	}
	paint(ov);
	return 0;
}

struct overlay *overlay_create(struct wlr_scene_tree *parent, int width, int height,
		struct wl_event_loop *loop) {
	struct overlay *ov = calloc(1, sizeof(*ov));
	ov->loop = loop;
	ov->width = width;
	ov->height = height;

	/* hints live in a buffer node above everything else in the scene tree */
	ov->node = wlr_scene_buffer_create(parent, NULL);
	if (ov->node == NULL) { free(ov); return NULL; }
	wlr_scene_node_set_position(&ov->node->node, 0, 0);
	ov->buffer = buffer_new(width, height);
	ov->buf_width = width;
	ov->buf_height = height;
	wlr_scene_buffer_set_buffer(ov->node, ov->buffer);
	ov->node->point_accepts_input = NULL;
	ov->timer = wl_event_loop_add_timer(loop, timer_cb, ov);
	wlr_log(WLR_INFO, "overlay: created %dx%d node=%p", width, height, (void*)ov->node);
	paint(ov);
	return ov;
}

void overlay_destroy(struct overlay *ov) {
	if (ov == NULL) return;
	if (ov->timer != NULL) wl_event_source_remove(ov->timer);
	if (ov->node != NULL) wlr_scene_node_destroy(&ov->node->node);
	if (ov->buffer != NULL) wlr_buffer_drop(ov->buffer);
	free(ov);
}

void overlay_set_items(struct overlay *ov, const struct km_item *items, int n,
		bool hud_visible) {
	if (ov == NULL) return;
	if (n > MAX_ITEMS) n = MAX_ITEMS;
	ov->nitems = n;
	for (int i = 0; i < n; i++) {
		snprintf(ov->items[i].type, sizeof(ov->items[i].type), "%s", items[i].type);
		snprintf(ov->items[i].key, sizeof(ov->items[i].key), "%s", items[i].key);
		ov->items[i].x = items[i].x;
		ov->items[i].y = items[i].y;
		ov->items[i].x2 = items[i].x2;
		ov->items[i].y2 = items[i].y2;
		ov->items[i].active = items[i].active;
	}
	ov->hud_visible = hud_visible;
	paint(ov);
}

void overlay_reveal_key(struct overlay *ov, const char *keyname) {
	if (ov == NULL || keyname == NULL) return;
	snprintf(ov->reveal_key, sizeof(ov->reveal_key), "%s", keyname);
	ov->reveal_until = now_ms() + HINT_FADE_MS;
	if (ov->timer != NULL) wl_event_source_timer_update(ov->timer, HINT_FADE_MS);
	paint(ov);
}

void overlay_mark_active(struct overlay *ov, const char *keyname, bool active) {
	if (ov == NULL || keyname == NULL) return;
	for (int i = 0; i < ov->nitems; i++) {
		if (strcmp(ov->items[i].key, keyname) == 0)
			ov->items[i].active = active;
	}
	ov->reveal_until = now_ms() + HINT_FADE_MS;
	paint(ov);
}

void overlay_set_editor(struct overlay *ov, bool editing, double px, double py) {
	if (ov == NULL) return;
	ov->editing = editing;
	ov->editor_x = px;
	ov->editor_y = py;
	paint(ov);
}

void overlay_resize(struct overlay *ov, int width, int height) {
	if (ov == NULL || width <= 0 || height <= 0) return;
	if (ov->width == width && ov->height == height) return;
	ov->width = width;
	ov->height = height;
	paint(ov);
}

int overlay_height(struct overlay *ov) {
	return ov ? ov->height : 0;
}

void overlay_raise(struct overlay *ov) {
	if (ov == NULL || ov->node == NULL) return;
	wlr_scene_node_raise_to_top(&ov->node->node);
}

bool overlay_is_revealing(struct overlay *ov) {
	return ov != NULL && now_ms() < ov->reveal_until;
}
