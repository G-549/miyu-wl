#ifndef MIYU_WL_OVERLAY_H
#define MIYU_WL_OVERLAY_H

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_scene.h>

struct overlay;
struct km;
struct km_item;

/* Create a transparent overlay layer attached to the scene graph root. The
 * overlay paints HUD key hints and can show an editor cursor. */
struct overlay *overlay_create(struct wlr_scene_tree *parent, int width, int height,
		struct wl_event_loop *loop);
void overlay_destroy(struct overlay *ov);

/* Repaint with the current bindings. hud=true draws all hints; reveal_key
 * highlights the control matching that evdev code for ~1.2 s. */
void overlay_set_items(struct overlay *ov, const struct km_item *items, int n,
		bool hud_visible);
void overlay_reveal_key(struct overlay *ov, const char *keyname);
void overlay_mark_active(struct overlay *ov, const char *name, bool active);
/* Opaque and alpha helpers for key hints: mouse key names like LMB/RMB. */
bool overlay_is_revealing(struct overlay *ov);

/* Editor mode: show all bindings plus a preview marker at fraction x/y. */
void overlay_set_editor(struct overlay *ov, bool editing, double px, double py);
void overlay_resize(struct overlay *ov, int width, int height);

/* Returns how many pixels high the hint strip is, for hit testing. */
int overlay_height(struct overlay *ov);

/* Keep the HUD above newly mapped client surfaces. */
void overlay_raise(struct overlay *ov);

#endif
