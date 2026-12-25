#include <assert.h>
#include <getopt.h>
#include <ctype.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/wayland.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_touch.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/util/log.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include <libevdev/libevdev.h>
#include "keymap.h"
#include "overlay.h"
#include <dirent.h>

#ifndef MIYU_WL_VERSION
#define MIYU_WL_VERSION "dev"
#endif

/* For brevity's sake, struct members are annotated where they are used. */
enum tinywl_cursor_mode {
	TINYWL_CURSOR_PASSTHROUGH,
	TINYWL_CURSOR_MOVE,
	TINYWL_CURSOR_RESIZE,
};

struct tinywl_toplevel;
struct tinywl_server;

static struct tinywl_toplevel *desktop_toplevel_at(
		struct tinywl_server *server, double lx, double ly,
		struct wlr_surface **surface, double *sx, double *sy);

struct tinywl_touch {
	struct wl_list link;
	struct tinywl_server *server;
	struct wlr_touch *wlr_touch;
	struct wl_listener down;
	struct wl_listener motion;
	struct wl_listener up;
	struct wl_listener cancel;
};

struct tinywl_server {
	struct wl_display *wl_display;
	struct wlr_backend *backend;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;

	int cfg_width;
	int cfg_height;
	int cfg_refresh;
	struct km *keymap;
	struct wl_event_source *km_timer;
	bool km_timer_armed;
	struct overlay *overlay;
	char scheme[64];
	char last_app[128];
	const char *keymap_dir;
	char sock_path[256];
	int ctl_fd;
	struct wl_event_source *ctl_src;
	struct wl_client *ctl_client;
	bool hud_visible;
	bool tiling;
	bool editor_mode;
	struct km_item items[64];
	int nitems;
	int snap_width;
	int snap_height;
	uint64_t next_toplevel_serial;
	struct tinywl_toplevel *focused_toplevel;
	struct wl_event_source *snap_timer;
	/* Scale actually applied to the toplevels, only used for logging */
	double applied_scale;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wl_list toplevels;
	struct wl_list touches_list;

	struct {
		struct wlr_surface *surface;
		double sx, sy;
		bool active;
	} touches[10];
	bool mouse_touch_active;

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;

	struct wlr_seat *seat;
	struct wl_listener new_input;
	struct wl_listener request_cursor;
	struct wl_listener pointer_focus_change;
	struct wl_listener request_set_selection;
	struct wl_list keyboards;
	enum tinywl_cursor_mode cursor_mode;
	struct tinywl_toplevel *grabbed_toplevel;
	double grab_x, grab_y;
	struct wlr_box grab_geobox;
	uint32_t resize_edges;

	struct wlr_output_layout *output_layout;
	struct wl_list outputs;
	struct wl_listener new_output;
};

struct tinywl_output {
	struct wl_list link;
	struct tinywl_server *server;
	struct wlr_output *wlr_output;
	int pending_width;
	int pending_height;
	struct wl_listener frame;
	struct wl_listener needs_frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
};

struct tinywl_toplevel {
	struct wl_list link;
	struct tinywl_server *server;
	struct wlr_xdg_toplevel *xdg_toplevel;
	struct wlr_scene_tree *scene_tree;
	int last_surface_width, last_surface_height;
	double tile_scale;
	int tile_x, tile_y;
	int tile_bx, tile_by, tile_bw, tile_bh;
	bool tiled;
	uint64_t serial;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_move;
	struct wl_listener request_resize;
	struct wl_listener request_maximize;
	struct wl_listener request_fullscreen;
};

struct tinywl_popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

struct tinywl_keyboard {
	struct wl_list link;
	struct tinywl_server *server;
	struct wlr_keyboard *wlr_keyboard;

	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

static void overlay_sync(struct tinywl_server *server);

static void focus_toplevel(struct tinywl_toplevel *toplevel) {
	/* Note: this function only deals with keyboard focus. */
	if (toplevel == NULL) {
		return;
	}
	struct tinywl_server *server = toplevel->server;
	struct wlr_seat *seat = server->seat;
	server->focused_toplevel = toplevel;
	struct wlr_surface *prev_surface = seat->keyboard_state.focused_surface;
	struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
	if (prev_surface == surface) {
		/* Don't re-focus an already focused surface. */
		return;
	}
	if (prev_surface) {
		/*
		 * Deactivate the previously focused surface. This lets the client know
		 * it no longer has focus and the client will repaint accordingly, e.g.
		 * stop displaying a caret.
		 */
		struct wlr_xdg_toplevel *prev_toplevel =
			wlr_xdg_toplevel_try_from_wlr_surface(prev_surface);
		if (prev_toplevel != NULL) {
			wlr_xdg_toplevel_set_activated(prev_toplevel, false);
		}
	}
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	if (toplevel->xdg_toplevel->app_id != NULL) {
		if (strcmp(server->last_app, toplevel->xdg_toplevel->app_id) != 0) {
			snprintf(server->last_app, sizeof(server->last_app), "%s",
				toplevel->xdg_toplevel->app_id);
			overlay_sync(server);
		}
	}
	/* Move the toplevel to the front */
	wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
	wl_list_remove(&toplevel->link);
	wl_list_insert(&server->toplevels, &toplevel->link);
	/* Activate the new surface */
	wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
	/*
	 * Tell the seat to have the keyboard enter this surface. wlroots will keep
	 * track of this and automatically send key events to the appropriate
	 * clients without additional work on your part.
	 */
	if (keyboard != NULL) {
		wlr_seat_keyboard_notify_enter(seat, surface,
			keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	}
}

static void keyboard_handle_modifiers(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a modifier key, such as shift or alt, is
	 * pressed. We simply communicate this to the client. */
	struct tinywl_keyboard *keyboard =
		wl_container_of(listener, keyboard, modifiers);
	/*
	 * A seat can only have one keyboard, but this is a limitation of the
	 * Wayland protocol - not wlroots. We assign all connected keyboards to the
	 * same seat. You can swap out the underlying wlr_keyboard like this and
	 * wlr_seat handles this transparently.
	 */
	wlr_seat_set_keyboard(keyboard->server->seat, keyboard->wlr_keyboard);
	/* Send modifiers to the client. */
	wlr_seat_keyboard_notify_modifiers(keyboard->server->seat,
		&keyboard->wlr_keyboard->modifiers);
}

static bool handle_keybinding(struct tinywl_server *server, xkb_keysym_t sym) {
	/*
	 * Here we handle compositor keybindings. This is when the compositor is
	 * processing keys, rather than passing them on to the client for its own
	 * processing.
	 *
	 * This function assumes Alt is held down.
	 */
	switch (sym) {
	case XKB_KEY_Escape:
		wl_display_terminate(server->wl_display);
		break;
	case XKB_KEY_F12:
		server->hud_visible = !server->hud_visible;
		if (server->overlay != NULL)
			overlay_set_items(server->overlay, server->items,
				server->nitems, server->hud_visible);
		break;
	case XKB_KEY_F1:
		/* Cycle to the next toplevel */
		if (wl_list_length(&server->toplevels) < 2) {
			break;
		}
		struct tinywl_toplevel *next_toplevel =
			wl_container_of(server->toplevels.prev, next_toplevel, link);
		focus_toplevel(next_toplevel);
		break;
	default:
		return false;
	}
	return true;
}

static void keyboard_highlight(struct tinywl_server *server, uint32_t keycode) {
	const char *name;
	char label[24];
	if (server->overlay == NULL) return;
	name = libevdev_event_code_get_name(EV_KEY, keycode);
	if (name == NULL) return;
	if (strncmp(name, "KEY_", 4) == 0)
		snprintf(label, sizeof(label), "%s", name + 4);
	else if (strncmp(name, "BTN_", 4) == 0)
		snprintf(label, sizeof(label), "%s", name + 4);
	else
		snprintf(label, sizeof(label), "%s", name);
	for (char *p = label; *p; p++) *p = (char)toupper((unsigned char)*p);
	overlay_reveal_key(server->overlay, label);
}

static void keyboard_handle_key(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a key is pressed or released. */
	struct tinywl_keyboard *keyboard =
		wl_container_of(listener, keyboard, key);
	struct tinywl_server *server = keyboard->server;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_seat *seat = server->seat;

	/* Translate libinput keycode -> xkbcommon */
	uint32_t keycode = event->keycode + 8;
	/* Get a list of keysyms based on the keymap for this keyboard */
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(
			keyboard->wlr_keyboard->xkb_state, keycode, &syms);

	bool handled = false;
	uint32_t modifiers = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);

	/* F12 toggles the key hint HUD, with or without modifiers. */
	if (event->keycode == KEY_F12 &&
			event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		server->hud_visible = !server->hud_visible;
		overlay_sync(server);
		return;
	}

	/* Super always stays with the desktop: never forward it to Android. */
	if ((modifiers & WLR_MODIFIER_LOGO) || event->keycode == KEY_LEFTMETA ||
			event->keycode == KEY_RIGHTMETA) {
		return;
	}

	/* Keymap: a binding that matches turns the key into a touch and eats it;
	 * anything else is forwarded unchanged. */
	if (server->keymap != NULL &&
			km_key(server->keymap, event->keycode,
				event->state == WL_KEYBOARD_KEY_STATE_PRESSED,
				event->time_msec)) {
		overlay_sync(server);
		keyboard_highlight(server, event->keycode);
		wlr_log(WLR_INFO, "keymap: key %u handled by profile", event->keycode);
		return;
	}

	if ((modifiers & WLR_MODIFIER_ALT) &&
			event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		/* If alt is held down and this button was _pressed_, we attempt to
		 * process it as a compositor keybinding. */
		for (int i = 0; i < nsyms; i++) {
			handled = handle_keybinding(server, syms[i]);
		}
	}

	if (!handled) {
		/* Otherwise, we pass it along to the client. */
		wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(seat, event->time_msec,
			event->keycode, event->state);
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	/* This event is raised by the keyboard base wlr_input_device to signal
	 * the destruction of the wlr_keyboard. It will no longer receive events
	 * and should be destroyed.
	 */
	struct tinywl_keyboard *keyboard =
		wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

static void server_new_keyboard(struct tinywl_server *server,
		struct wlr_input_device *device) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);

	struct tinywl_keyboard *keyboard = calloc(1, sizeof(*keyboard));
	keyboard->server = server;
	keyboard->wlr_keyboard = wlr_keyboard;

	/* We need to prepare an XKB keymap and assign it to the keyboard. This
	 * assumes the defaults (e.g. layout = "us"). */
	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, NULL,
		XKB_KEYMAP_COMPILE_NO_FLAGS);

	wlr_keyboard_set_keymap(wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 600);

	/* Here we set up listeners for keyboard events. */
	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);

	/* And add the keyboard to our list of keyboards */
	wl_list_insert(&server->keyboards, &keyboard->link);
}

static void server_new_pointer(struct tinywl_server *server,
		struct wlr_input_device *device) {
	/* We don't do anything special with pointers. All of our pointer handling
	 * is proxied through wlr_cursor. On another compositor, you might take this
	 * opportunity to do libinput configuration on the device to set
	 * acceleration, etc. */
	wlr_cursor_attach_input_device(server->cursor, device);
}

static void touch_handle_down(struct wl_listener *listener, void *data) {
	struct tinywl_touch *touch = wl_container_of(listener, touch, down);
	struct tinywl_server *server = touch->server;
	struct wlr_touch_down_event *event = data;

	double sx, sy;
	struct wlr_surface *surface = NULL;
	struct tinywl_toplevel *toplevel =
		desktop_toplevel_at(server, event->x, event->y, &surface, &sx, &sy);
	if (surface == NULL) {
		return;
	}
	focus_toplevel(toplevel);
	if (event->touch_id < 0 || event->touch_id >= 10) {
		return;
	}
	server->touches[event->touch_id].surface = surface;
	server->touches[event->touch_id].sx = sx;
	server->touches[event->touch_id].sy = sy;
	server->touches[event->touch_id].active = true;
	wlr_seat_touch_notify_down(server->seat, surface, event->time_msec,
		event->touch_id, sx, sy);
}

static void touch_handle_motion(struct wl_listener *listener, void *data) {
	struct tinywl_touch *touch = wl_container_of(listener, touch, motion);
	struct tinywl_server *server = touch->server;
	struct wlr_touch_motion_event *event = data;

	if (event->touch_id < 0 || event->touch_id >= 10 ||
			!server->touches[event->touch_id].active) {
		return;
	}
	double sx, sy;
	struct wlr_surface *surface = NULL;
	struct tinywl_toplevel *toplevel =
		desktop_toplevel_at(server, event->x, event->y, &surface, &sx, &sy);
	if (toplevel == NULL) {
		return;
	}
	server->touches[event->touch_id].sx = sx;
	server->touches[event->touch_id].sy = sy;
	wlr_seat_touch_notify_motion(server->seat, event->time_msec,
		event->touch_id, sx, sy);
}

static void touch_handle_up(struct wl_listener *listener, void *data) {
	struct tinywl_touch *touch = wl_container_of(listener, touch, up);
	struct tinywl_server *server = touch->server;
	struct wlr_touch_up_event *event = data;

	if (event->touch_id < 0 || event->touch_id >= 10 ||
			!server->touches[event->touch_id].active) {
		return;
	}
	server->touches[event->touch_id].active = false;
	wlr_seat_touch_notify_up(server->seat, event->time_msec, event->touch_id);
}

static void touch_handle_cancel(struct wl_listener *listener, void *data) {
	struct tinywl_touch *touch = wl_container_of(listener, touch, cancel);
	struct tinywl_server *server = touch->server;
	struct wlr_touch_cancel_event *event = data;

	if (event->touch_id < 0 || event->touch_id >= 10 ||
			!server->touches[event->touch_id].active) {
		return;
	}
	server->touches[event->touch_id].active = false;
	wlr_seat_touch_notify_clear_focus(server->seat, event->time_msec, event->touch_id);
}

static void server_new_touch(struct tinywl_server *server,
		struct wlr_input_device *device) {
	struct tinywl_touch *touch = calloc(1, sizeof(*touch));
	touch->server = server;
	touch->wlr_touch = wlr_touch_from_input_device(device);

	touch->down.notify = touch_handle_down;
	wl_signal_add(&touch->wlr_touch->events.down, &touch->down);
	touch->motion.notify = touch_handle_motion;
	wl_signal_add(&touch->wlr_touch->events.motion, &touch->motion);
	touch->up.notify = touch_handle_up;
	wl_signal_add(&touch->wlr_touch->events.up, &touch->up);
	touch->cancel.notify = touch_handle_cancel;
	wl_signal_add(&touch->wlr_touch->events.cancel, &touch->cancel);

	wl_list_insert(&server->touches_list, &touch->link);
}

static void server_new_input(struct wl_listener *listener, void *data) {
	/* This event is raised by the backend when a new input device becomes
	 * available. */
	struct tinywl_server *server =
		wl_container_of(listener, server, new_input);
	struct wlr_input_device *device = data;
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		server_new_keyboard(server, device);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		server_new_pointer(server, device);
		break;
	case WLR_INPUT_DEVICE_TOUCH:
		server_new_touch(server, device);
		break;
	default:
		break;
	}
	/* We need to let the wlr_seat know what our capabilities are, which is
	 * communiciated to the client. In TinyWL we always have a cursor, even if
	 * there are no pointer devices, so we always include that capability. */
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&server->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	if (!wl_list_empty(&server->touches_list)) {
		caps |= WL_SEAT_CAPABILITY_TOUCH;
	}
	wlr_seat_set_capabilities(server->seat, caps);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
	struct tinywl_server *server = wl_container_of(
			listener, server, request_cursor);
	/* This event is raised by the seat when a client provides a cursor image */
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	struct wlr_seat_client *focused_client =
		server->seat->pointer_state.focused_client;
	/* This can be sent by any client, so we check to make sure this one is
	 * actually has pointer focus first. */
	if (focused_client == event->seat_client) {
		/* Once we've vetted the client, we can tell the cursor to use the
		 * provided surface as the cursor image. It will set the hardware cursor
		 * on the output that it's currently on and continue to do so as the
		 * cursor moves between outputs. */
		wlr_cursor_set_surface(server->cursor, event->surface,
				event->hotspot_x, event->hotspot_y);
	}
}

static void seat_pointer_focus_change(struct wl_listener *listener, void *data) {
	struct tinywl_server *server = wl_container_of(
			listener, server, pointer_focus_change);
	/* This event is raised when the pointer focus is changed, including when the
	 * client is closed. We set the cursor image to its default if target surface
	 * is NULL */
	struct wlr_seat_pointer_focus_change_event *event = data;
	if (event->new_surface == NULL) {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
	/* This event is raised by the seat when a client wants to set the selection,
	 * usually when the user copies something. wlroots allows compositors to
	 * ignore such requests if they so choose, but in tinywl we always honor
	 */
	struct tinywl_server *server = wl_container_of(
			listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(server->seat, event->source, event->serial);
}

/*
 * Fixed logical resolution for the clients, scaled output.
 *
 * The client (Android / hwcomposer) is always configured with
 * cfg_width x cfg_height and never re-configured when the (nested) output is
 * resized. The output itself follows the size of the host window, so the
 * content is scaled in the scene-graph: every client surface buffer in the
 * toplevel subtree gets a destination size of "surface size * scale", and the
 * toplevel is positioned so that the whole picture is centered (letterboxed).
 */

static struct tinywl_output *server_first_output(struct tinywl_server *server) {
	struct tinywl_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		return output;
	}
	return NULL;
}

struct content_scale {
	double x;
	double y;
};

/* Ratio between output pixels and client (logical) pixels. The content is
 * stretched to fill the output, so the picture always has the same aspect as
 * the window. */
static struct content_scale server_content_scale(struct tinywl_server *server) {
	struct content_scale scale = {1.0, 1.0};
	if (server->cfg_width <= 0 || server->cfg_height <= 0) {
		/* No fixed logical resolution: behave like upstream tinywl. */
		return scale;
	}

	struct tinywl_output *output = server_first_output(server);
	if (output == NULL) {
		return scale;
	}

	int width = output->wlr_output->width;
	int height = output->wlr_output->height;
	if (width <= 0 || height <= 0) {
		return scale;
	}

	double sx = (double)width / (double)server->cfg_width;
	double sy = (double)height / (double)server->cfg_height;
	double s = sx < sy ? sx : sy;
	if (s <= 0) s = 1.0;
	scale.x = s;
	scale.y = s;
	return scale;
}

/* Returns the surface displayed by a scene-graph subtree created with
 * wlr_scene_surface_create() / wlr_scene_subsurface_tree_create(). */
static struct wlr_surface *scene_tree_surface(struct wlr_scene_node *node) {
	if (node->type != WLR_SCENE_NODE_TREE) {
		return NULL;
	}

	struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
	struct wlr_scene_node *child;
	wl_list_for_each(child, &tree->children, link) {
		if (child->type != WLR_SCENE_NODE_BUFFER) {
			continue;
		}
		struct wlr_scene_surface *scene_surface =
			wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(child));
		if (scene_surface != NULL) {
			return scene_surface->surface;
		}
	}

	return NULL;
}

/* Scale one surface and, recursively, all of its sub-surfaces. */
static void scale_surface_tree(struct wlr_scene_node *node,
		struct wlr_surface *surface, struct content_scale scale) {
	struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);

	struct wlr_scene_node *child;
	wl_list_for_each(child, &tree->children, link) {
		if (child->type == WLR_SCENE_NODE_BUFFER) {
			struct wlr_scene_surface *scene_surface =
				wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(child));
			if (scene_surface == NULL || scene_surface->surface != surface) {
				continue;
			}

			int width = surface->current.width;
			int height = surface->current.height;
			if (width <= 0 || height <= 0) {
				continue;
			}

			/* The scene-graph rescales the buffer on every surface commit
			 * (the destination size is reset to the surface size), so we
			 * re-apply our destination size from here. */
			wlr_scene_buffer_set_dest_size(scene_surface->buffer,
				(int)lround(width * scale.x), (int)lround(height * scale.y));
		} else if (child->type == WLR_SCENE_NODE_TREE) {
			struct wlr_surface *subsurface_surface =
				scene_tree_surface(child);
			if (subsurface_surface == NULL) {
				continue;
			}

			/* Sub-surfaces are positioned by wlroots in surface-local
			 * coordinates; scale their position together with the content. */
			int x = 0, y = 0;
			struct wlr_subsurface *subsurface =
				wlr_subsurface_try_from_wlr_surface(subsurface_surface);
			if (subsurface != NULL) {
				x = (int)lround(subsurface->current.x * scale.x);
				y = (int)lround(subsurface->current.y * scale.y);
			}
			wlr_scene_node_set_position(child, x, y);

			scale_surface_tree(child, subsurface_surface, scale);
		}
	}
}


/* Union of the subsurfaces (layers) of a toplevel, in root surface
 * coordinates. Waydroid's multi-window mode gives every window its own root
 * surface whose subsurfaces cover only that app's display area. */
struct bbox_acc { struct wlr_box box; bool any; struct wlr_surface *skip; };

static void bbox_iter(struct wlr_surface *surface, int x, int y, void *data) {
	struct bbox_acc *acc = data;
	if (surface == acc->skip) return;
	int w = surface->current.width, h = surface->current.height;
	if (w <= 0 || h <= 0) return;
	struct wlr_box b = { .x = x, .y = y, .width = w, .height = h };
	if (!acc->any) {
		acc->box = b;
		acc->any = true;
		return;
	}
	int x1 = acc->box.x < b.x ? acc->box.x : b.x;
	int y1 = acc->box.y < b.y ? acc->box.y : b.y;
	int x2 = acc->box.x + acc->box.width > b.x + b.width
		? acc->box.x + acc->box.width : b.x + b.width;
	int y2 = acc->box.y + acc->box.height > b.y + b.height
		? acc->box.y + acc->box.height : b.y + b.height;
	acc->box = (struct wlr_box){ .x = x1, .y = y1, .width = x2 - x1, .height = y2 - y1 };
}

static void toplevel_content_box(struct tinywl_toplevel *toplevel, struct wlr_box *out) {
	struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
	struct wlr_surface *root = xdg_surface->surface;
	struct bbox_acc acc = {0};
	acc.skip = root;
	wlr_surface_for_each_surface(root, bbox_iter, &acc);
	if (!acc.any) {
		acc.box = (struct wlr_box){ .x = 0, .y = 0,
			.width = root->current.width, .height = root->current.height };
	}
	*out = acc.box;
}

static void toplevel_arrange_tiled(struct tinywl_toplevel *toplevel,
		int cell_x, int cell_y, int cell_w, int cell_h) {
	struct wlr_box content;
	struct content_scale scale = {1.0, 1.0};
	toplevel_content_box(toplevel, &content);
	if (content.width <= 0 || content.height <= 0 || cell_w <= 0 || cell_h <= 0) {
		wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
		toplevel->tiled = false;
		return;
	}
	double sx = (double)cell_w / (double)content.width;
	double sy = (double)cell_h / (double)content.height;
	double s = sx < sy ? sx : sy;
	if (s <= 0) s = 1.0;
	scale.x = s;
	scale.y = s;
	toplevel->tile_scale = s;
	toplevel->tile_bx = content.x;
	toplevel->tile_by = content.y;
	toplevel->tile_bw = content.width;
	toplevel->tile_bh = content.height;
	toplevel->tile_x = cell_x;
	toplevel->tile_y = cell_y;
	toplevel->tiled = true;

	int cw = (int)lround(content.width * s);
	int ch = (int)lround(content.height * s);
	int ox = cell_x + (cell_w - cw) / 2;
	int oy = cell_y + (cell_h - ch) / 2;
	/* Put the content box's top-left at (ox, oy): the toplevel node sits at
	 * the cell origin and its surface tree is offset by the box origin inside
	 * the root surface. Waydroid's multi-window windows are transparent
	 * outside their task layers, so no crop is needed. */
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
	wlr_scene_node_set_position(&toplevel->scene_tree->node, ox, oy);
	int offx = -(int)lround(content.x * s);
	int offy = -(int)lround(content.y * s);

	struct wlr_scene_node *child;
	wl_list_for_each(child, &toplevel->scene_tree->children, link) {
		struct wlr_surface *child_surface = scene_tree_surface(child);
		if (child_surface == NULL) continue;
		wlr_scene_node_set_position(child, offx, offy);
		scale_surface_tree(child, child_surface, scale);
	}
	toplevel->tile_x = ox;
	toplevel->tile_y = oy;
}
/* Apply the fixed-resolution layout to one toplevel. */
static void toplevel_arrange(struct tinywl_toplevel *toplevel, struct content_scale scale,
		int output_width, int output_height) {
	if (toplevel->server->tiling) {
		/* placed by server_arrange_toplevels_tiled */
		return;
	}
	toplevel->tiled = false;
	struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
	struct wlr_surface *surface = xdg_surface->surface;

	/* Clients may leave the window geometry unset (which wlroots reports as
	 * 0x0); in that case the whole surface is the content. */
	struct wlr_box geo = xdg_surface->geometry;
	if (geo.width <= 0 || geo.height <= 0) {
		geo = (struct wlr_box){
			.width = surface->current.width,
			.height = surface->current.height,
		};
	}
	if (geo.width <= 0 || geo.height <= 0) {
		return;
	}

	int content_width = (int)lround(geo.width * scale.x);
	int content_height = (int)lround(geo.height * scale.y);

	int x = (output_width - content_width) / 2;
	int y = (output_height - content_height) / 2;
	if (x < 0) {
		x = 0;
	}
	if (y < 0) {
		y = 0;
	}

	/* The scene tree of a toplevel has the origin of its window geometry. */
	wlr_scene_node_set_position(&toplevel->scene_tree->node, x, y);

	struct wlr_scene_node *child;
	wl_list_for_each(child, &toplevel->scene_tree->children, link) {
		struct wlr_surface *child_surface = scene_tree_surface(child);
		if (child_surface == NULL) {
			continue;
		}

		/* wlroots offsets the surface tree by -window geometry; keep that
		 * offset scaled so the content stays inside the centered box. */
		wlr_scene_node_set_position(child,
			-(int)lround(geo.x * scale.x), -(int)lround(geo.y * scale.y));

		scale_surface_tree(child, child_surface, scale);
	}
}

static void toplevel_update_layout(struct tinywl_toplevel *toplevel) {
	struct tinywl_output *output =
		server_first_output(toplevel->server);
	if (output == NULL) {
		return;
	}

	toplevel_arrange(toplevel, server_content_scale(toplevel->server),
		output->wlr_output->width, output->wlr_output->height);
}

/* Recompute the scaling and the position of every mapped toplevel. Cheap and
 * idempotent: it is called on output resizes, on surface commits and once per
 * frame. */
static void server_arrange_toplevels(struct tinywl_server *server) {
	struct tinywl_output *output = server_first_output(server);
	if (output == NULL) {
		return;
	}

	int output_width = output->wlr_output->width;
	int output_height = output->wlr_output->height;
	if (output_width <= 0 || output_height <= 0) {
		return;
	}

	struct content_scale scale = server_content_scale(server);

	if (server->tiling) {
		/* Stable order: creation serial, not focus order (focus moves the
		 * node to the head of server->toplevels). */
		struct tinywl_toplevel *list[32];
		int count = 0;
		struct tinywl_toplevel *toplevel;
		wl_list_for_each(toplevel, &server->toplevels, link) {
			if (count >= 32) break;
			if (toplevel->xdg_toplevel->base->surface->mapped)
				list[count++] = toplevel;
		}
		if (count == 0) return;
		for (int i = 1; i < count; i++) {
			struct tinywl_toplevel *key = list[i];
			int j = i - 1;
			while (j >= 0 && list[j]->serial > key->serial) {
				list[j + 1] = list[j];
				j--;
			}
			list[j + 1] = key;
		}
		int cols = (int)ceil(sqrt((double)count));
		if (cols < 1) cols = 1;
		int rows = (count + cols - 1) / cols;
		if (rows < 1) rows = 1;
		int cell_w = output_width / cols;
		int cell_h = output_height / rows;
		for (int idx = 0; idx < count; idx++) {
			int r = idx / cols, c = idx % cols;
			toplevel_arrange_tiled(list[idx], c * cell_w, r * cell_h,
				cell_w, cell_h);
		}
		return;
	}

	struct tinywl_toplevel *toplevel;
	wl_list_for_each(toplevel, &server->toplevels, link) {
		toplevel_arrange(toplevel, scale, output_width, output_height);
	}
}

struct tinywl_toplevel;
struct tinywl_server;

static struct tinywl_toplevel *desktop_toplevel_at(
		struct tinywl_server *server, double lx, double ly,
		struct wlr_surface **surface, double *sx, double *sy) {
	/* Find the topmost toplevel under the given layout coordinates and
	 * convert them to surface-local coordinates. The conversion has to be
	 * done here: wlr_scene_node_at() does not undo wlr_scene_buffer dest
	 * sizes, and it would also reject points outside of the unscaled
	 * surface box when the content is scaled up. */
	struct content_scale scale = server_content_scale(server);

	struct tinywl_toplevel *toplevel;
	wl_list_for_each(toplevel, &server->toplevels, link) {
		struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
		struct wlr_surface *candidate = xdg_surface->surface;
		if (!candidate->mapped) {
			continue;
		}

		if (toplevel->tiled && toplevel->tile_scale > 0) {
			/* Tiled: the root surface spans the whole virtual display and
			 * the scene subtree is scaled by tile_scale. Convert the global
			 * point to root-surface coordinates and let the surface's own
			 * input region decide whether this window is hit. */
			struct wlr_scene_node *child;
			int cx = 0, cy = 0;
			bool have = false;
			wl_list_for_each(child, &toplevel->scene_tree->children, link) {
				if (scene_tree_surface(child) == candidate &&
						wlr_scene_node_coords(child, &cx, &cy)) {
					have = true;
					break;
				}
			}
			if (!have) continue;
			double qx = (lx - cx) / toplevel->tile_scale;
			double qy = (ly - cy) / toplevel->tile_scale;
			if (qx < 0 || qy < 0 ||
					qx >= candidate->current.width ||
					qy >= candidate->current.height)
				continue;
			if (!wlr_surface_point_accepts_input(candidate, qx, qy))
				continue;
			*surface = candidate;
			*sx = qx;
			*sy = qy;
			return toplevel;
		}

		int width = candidate->current.width;
		int height = candidate->current.height;
		if (width <= 0 || height <= 0) {
			continue;
		}

		int node_x = 0, node_y = 0;
		if (!wlr_scene_node_coords(&toplevel->scene_tree->node,
				&node_x, &node_y)) {
			continue;
		}

		struct wlr_box geo = xdg_surface->geometry;
		if (geo.width <= 0 || geo.height <= 0) {
			geo = (struct wlr_box){0};
		}

		int surface_x = node_x - (int)lround(geo.x * scale.x);
		int surface_y = node_y - (int)lround(geo.y * scale.y);
		int surface_width = (int)lround(width * scale.x);
		int surface_height = (int)lround(height * scale.y);

		if (lx < surface_x || ly < surface_y ||
				lx >= surface_x + surface_width ||
				ly >= surface_y + surface_height) {
			continue;
		}

		double local_x = (lx - surface_x) / scale.x;
		double local_y = (ly - surface_y) / scale.y;
		if (!wlr_surface_point_accepts_input(candidate, local_x, local_y)) {
			continue;
		}

		*surface = candidate;
		*sx = local_x;
		*sy = local_y;
		return toplevel;
	}

	return NULL;
}


/* ---- keymap bridge (src/keymap.c) ---- */

static struct km_ops km_ops_for_server(struct tinywl_server *server);

static double clamp01(double v) {
	if (v < 0) return 0;
	if (v > 1) return 1;
	return v;
}

/* Translate a keymap point (fraction of the focused app's screen) into the
 * root-surface coordinate the Android side expects (the display coordinate
 * space of the task's window). Returns false when nothing is focused. */
static bool km_point_to_surface(struct tinywl_server *server, double fx, double fy,
		struct wlr_surface **surface, double *sx, double *sy) {
	struct tinywl_toplevel *t = server->focused_toplevel;
	if (t == NULL || t->xdg_toplevel == NULL) return false;
	struct wlr_xdg_surface *xs = t->xdg_toplevel->base;
	struct wlr_surface *root = xs->surface;
	if (!root->mapped) return false;
	(void)t;
	/* vx/vy are fractions of the virtual screen (Android display space), and
	 * the window's root surface is sized to that display, so the point is
	 * simply fx * display width. */
	*surface = root;
	*sx = clamp01(fx) * root->current.width;
	*sy = clamp01(fy) * root->current.height;
	if (!wlr_surface_point_accepts_input(root, *sx, *sy)) return false;
	return true;
}

static bool km_ops_touch_down(void *ctx, int slot, double vx, double vy, uint32_t time) {
	struct tinywl_server *server = ctx;
	if (slot < 0 || slot >= 10) return false;
	double fx = server->cfg_width > 0 ? vx / server->cfg_width : vx;
	double fy = server->cfg_height > 0 ? vy / server->cfg_height : vy;
	struct wlr_surface *surface = NULL;
	double sx, sy;
	if (!km_point_to_surface(server, fx, fy, &surface, &sx, &sy)) return false;
	server->touches[slot].surface = surface;
	server->touches[slot].sx = sx;
	server->touches[slot].sy = sy;
	server->touches[slot].active = true;
	wlr_seat_touch_notify_down(server->seat, surface, time, slot, sx, sy);
	wlr_seat_touch_notify_frame(server->seat);
	return true;
}

static void km_ops_touch_move(void *ctx, int slot, double vx, double vy, uint32_t time) {
	struct tinywl_server *server = ctx;
	if (slot < 0 || slot >= 10 || !server->touches[slot].active) return;
	double fx = server->cfg_width > 0 ? vx / server->cfg_width : vx;
	double fy = server->cfg_height > 0 ? vy / server->cfg_height : vy;
	struct wlr_surface *surface = NULL;
	double sx, sy;
	if (!km_point_to_surface(server, fx, fy, &surface, &sx, &sy)) return;
	if (surface != server->touches[slot].surface) return;
	server->touches[slot].sx = sx;
	server->touches[slot].sy = sy;
	wlr_seat_touch_notify_motion(server->seat, time, slot, sx, sy);
	wlr_seat_touch_notify_frame(server->seat);
}

static void km_ops_touch_up(void *ctx, int slot, uint32_t time) {
	struct tinywl_server *server = ctx;
	if (slot < 0 || slot >= 10 || !server->touches[slot].active) return;
	server->touches[slot].active = false;
	wlr_seat_touch_notify_up(server->seat, time, slot);
	wlr_seat_touch_notify_frame(server->seat);
}

static uint32_t km_ops_time_ms(void *ctx) {
	struct tinywl_server *server = ctx;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	(void)server;
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000) & 0xffffffffu;
}

static int km_ops_width(void *ctx) {
	return ((struct tinywl_server *)ctx)->cfg_width;
}

static int km_ops_height(void *ctx) {
	return ((struct tinywl_server *)ctx)->cfg_height;
}

static const char *km_ops_focused_app(void *ctx) {
	struct tinywl_server *server = ctx;
	struct wlr_surface *surf = server->seat->keyboard_state.focused_surface;
	struct wlr_xdg_toplevel *tl;
	if (surf != NULL) {
		tl = wlr_xdg_toplevel_try_from_wlr_surface(surf);
		if (tl != NULL && tl->app_id != NULL) return tl->app_id;
	}
	return server->last_app;
}

/* ---- control socket: line commands for the GUI manager ---- */

static int ctl_read_cb(int fd, uint32_t mask, void *data) {
	struct tinywl_server *server = data;
	char buf[1024];
	ssize_t n;
	(void)mask;
	n = read(fd, buf, sizeof(buf) - 1);
	if (n <= 0) return 0;
	buf[n] = '\0';

	char *save = NULL;
	for (char *line = strtok_r(buf, "\r\n", &save); line != NULL;
			line = strtok_r(NULL, "\r\n", &save)) {
		if (strncmp(line, "scheme ", 7) == 0) {
			snprintf(server->scheme, sizeof(server->scheme), "%s", line + 7);
			if (server->keymap != NULL) km_destroy(server->keymap);
			struct km_ops ops = km_ops_for_server(server);
			server->keymap = server->keymap_dir != NULL
				? km_load(server->keymap_dir, server->scheme, &ops) : NULL;
			if (server->keymap != NULL) {
				km_dump(server->keymap);
				overlay_sync(server);
			}
		} else if (strcmp(line, "reload") == 0) {
			if (server->keymap != NULL) {
				km_reload(server->keymap);
				overlay_sync(server);
			}
		} else if (strcmp(line, "hud on") == 0) {
			server->hud_visible = true;
			overlay_sync(server);
		} else if (strcmp(line, "hud off") == 0) {
			server->hud_visible = false;
			overlay_sync(server);
		} else if (strcmp(line, "tiling on") == 0) {
			server->tiling = true;
			server_arrange_toplevels(server);
		} else if (strcmp(line, "tiling off") == 0) {
			server->tiling = false;
			server_arrange_toplevels(server);
		} else if (strcmp(line, "hud toggle") == 0) {
			server->hud_visible = !server->hud_visible;
			overlay_sync(server);
		} else if (strncmp(line, "editor ", 7) == 0) {
			double x = 0.5, y = 0.5;
			bool on = strstr(line, " on") != NULL;
			if (sscanf(line + 7, "%lf %lf", &x, &y) == 2)
				overlay_set_editor(server->overlay, on, x, y);
			else
				overlay_set_editor(server->overlay, on, 0.5, 0.5);
		} else if (strcmp(line, "quit") == 0) {
			wl_display_terminate(server->wl_display);
		} else if (strncmp(line, "import ", 7) == 0) {
			int n = km_import(server->keymap_dir, line + 7);
			if (n > 0 && server->keymap != NULL) {
				km_reload(server->keymap);
				overlay_sync(server);
			}
		}
	}
	return 0;
}

static int ctl_init(struct tinywl_server *server, const char *path) {
	struct sockaddr_un addr;
	int fd;
	if (path == NULL || path[0] == '\0') return -1;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
	unlink(path);
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
			listen(fd, 8) < 0) {
		close(fd);
		return -1;
	}
	chmod(path, 0600);
	server->ctl_fd = fd;
	server->ctl_src = wl_event_loop_add_fd(
		wl_display_get_event_loop(server->wl_display), fd,
		WL_EVENT_READABLE, ctl_read_cb, server);
	return 0;
}

static void overlay_sync(struct tinywl_server *server) {
	struct km_item items[64];
	int n;
	if (server->overlay == NULL) return;
	n = km_items(server->keymap, NULL, items, 64);
	memcpy(server->items, items, (size_t)n * sizeof(items[0]));
	server->nitems = n;
	overlay_set_items(server->overlay, items, n, server->hud_visible);
}

static int km_timer_cb(void *data) {
	struct tinywl_server *server = data;
	bool busy = km_tick(server->keymap);
	/* Timed taps, swipes, macros and held look controls need another tick. */
	server->km_timer_armed = busy;
	if (server->overlay != NULL)
		overlay_sync(server);
	wl_event_source_timer_update(server->km_timer, busy ? 4 : 0);
	return 0;
}

static void km_ops_wake(void *ctx) {
	struct tinywl_server *server = ctx;
	if (server->km_timer == NULL) return;
	if (!server->km_timer_armed) {
		server->km_timer_armed = true;
		wl_event_source_timer_update(server->km_timer, 4);
	}
}

static void km_ops_raw_key(void *ctx, uint32_t code, bool pressed) {
	struct tinywl_server *server = ctx;
	struct tinywl_keyboard *k;
	wl_list_for_each(k, &server->keyboards, link) {
		wlr_seat_set_keyboard(server->seat, k->wlr_keyboard);
		wlr_seat_keyboard_notify_key(server->seat,
			km_ops_time_ms(server), code, pressed
			? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
		return;
	}
}

static void km_ops_raw_button(void *ctx, uint32_t button, bool pressed) {
	struct tinywl_server *server = ctx;
	wlr_seat_pointer_notify_button(server->seat, km_ops_time_ms(server),
		button, pressed ? WL_POINTER_BUTTON_STATE_PRESSED
		: WL_POINTER_BUTTON_STATE_RELEASED);
}

static struct km_ops km_ops_for_server(struct tinywl_server *server) {
	struct km_ops ops = {
		.ctx = server,
		.width = km_ops_width,
		.height = km_ops_height,
		.focused_app = km_ops_focused_app,
		.touch_down = km_ops_touch_down,
		.touch_move = km_ops_touch_move,
		.touch_up = km_ops_touch_up,
		.time_ms = km_ops_time_ms,
		.wake = km_ops_wake,
		.raw_key = km_ops_raw_key,
		.raw_button = km_ops_raw_button,
	};
	return ops;
}

static void reset_cursor_mode(struct tinywl_server *server) {
	/* Reset the cursor mode to passthrough. */
	server->cursor_mode = TINYWL_CURSOR_PASSTHROUGH;
	server->grabbed_toplevel = NULL;
}

static void process_cursor_move(struct tinywl_server *server) {
	/* Move the grabbed toplevel to the new position. */
	struct tinywl_toplevel *toplevel = server->grabbed_toplevel;
	wlr_scene_node_set_position(&toplevel->scene_tree->node,
		server->cursor->x - server->grab_x,
		server->cursor->y - server->grab_y);
}

static void process_cursor_resize(struct tinywl_server *server) {
	/*
	 * Resizing the grabbed toplevel can be a little bit complicated, because we
	 * could be resizing from any corner or edge. This not only resizes the
	 * toplevel on one or two axes, but can also move the toplevel if you resize
	 * from the top or left edges (or top-left corner).
	 *
	 * Note that some shortcuts are taken here. In a more fleshed-out
	 * compositor, you'd wait for the client to prepare a buffer at the new
	 * size, then commit any movement that was prepared.
	 */
	struct tinywl_toplevel *toplevel = server->grabbed_toplevel;
	double border_x = server->cursor->x - server->grab_x;
	double border_y = server->cursor->y - server->grab_y;
	int new_left = server->grab_geobox.x;
	int new_right = server->grab_geobox.x + server->grab_geobox.width;
	int new_top = server->grab_geobox.y;
	int new_bottom = server->grab_geobox.y + server->grab_geobox.height;

	if (server->resize_edges & WLR_EDGE_TOP) {
		new_top = border_y;
		if (new_top >= new_bottom) {
			new_top = new_bottom - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_BOTTOM) {
		new_bottom = border_y;
		if (new_bottom <= new_top) {
			new_bottom = new_top + 1;
		}
	}
	if (server->resize_edges & WLR_EDGE_LEFT) {
		new_left = border_x;
		if (new_left >= new_right) {
			new_left = new_right - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_RIGHT) {
		new_right = border_x;
		if (new_right <= new_left) {
			new_right = new_left + 1;
		}
	}

	struct wlr_box *geo_box = &toplevel->xdg_toplevel->base->geometry;
	wlr_scene_node_set_position(&toplevel->scene_tree->node,
		new_left - geo_box->x, new_top - geo_box->y);

	if (server->cfg_width > 0 && server->cfg_height > 0) {
		/* The client resolution is fixed, the window content is scaled
		 * instead: never reconfigure the client here. */
		return;
	}

	int new_width = new_right - new_left;
	int new_height = new_bottom - new_top;
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, new_width, new_height);
}

static void process_cursor_motion(struct tinywl_server *server, uint32_t time) {
	/* If the mode is non-passthrough, delegate to those functions. */
	if (server->cursor_mode == TINYWL_CURSOR_MOVE) {
		process_cursor_move(server);
		return;
	} else if (server->cursor_mode == TINYWL_CURSOR_RESIZE) {
		process_cursor_resize(server);
		return;
	}

	/* Otherwise, find the toplevel under the pointer and send the event along. */
	double sx, sy;
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *surface = NULL;
	struct tinywl_toplevel *toplevel = desktop_toplevel_at(server,
			server->cursor->x, server->cursor->y, &surface, &sx, &sy);
	if (!toplevel) {
		/* If there's no toplevel under the cursor, set the cursor image to a
		 * default. This is what makes the cursor image appear when you move it
		 * around the screen, not over any toplevels. */
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}

	/* While the left button is held, drag the finger instead of the pointer. */
	if (server->mouse_touch_active && surface != NULL) {
		server->touches[0].sx = sx;
		server->touches[0].sy = sy;
		wlr_seat_touch_notify_motion(seat, time, 0, sx, sy);
		wlr_seat_touch_notify_frame(seat);
		return;
	}
	if (surface) {
		/*
		 * Send pointer enter and motion events.
		 *
		 * The enter event gives the surface "pointer focus", which is distinct
		 * from keyboard focus. You get pointer focus by moving the pointer over
		 * a window.
		 *
		 * Note that wlroots will avoid sending duplicate enter/motion events if
		 * the surface has already has pointer focus or if the client is already
		 * aware of the coordinates passed.
		 */
		wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(seat, time, sx, sy);
	} else {
		/* Clear pointer focus so future button events and such are not sent to
		 * the last client to have the cursor over it. */
		wlr_seat_pointer_clear_focus(seat);
	}
}

static void server_cursor_motion(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits a _relative_
	 * pointer motion event (i.e. a delta) */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	/* The cursor doesn't move unless we tell it to. The cursor automatically
	 * handles constraining the motion to the output layout, as well as any
	 * special configuration applied for the specific input device which
	 * generated the event. You can pass NULL for the device if you want to move
	 * the cursor around without any input. */
	double prev_x = server->cursor->x, prev_y = server->cursor->y;
	wlr_cursor_move(server->cursor, &event->pointer->base,
			event->delta_x, event->delta_y);
	struct content_scale scale = server_content_scale(server);
	if (server->keymap != NULL && server->mouse_touch_active == false &&
			km_pointer_motion(server->keymap,
				(server->cursor->x - prev_x) / scale.x,
				(server->cursor->y - prev_y) / scale.y,
				event->time_msec)) {
		/* The look control consumed the motion: put the cursor back where
		 * it was so the desktop pointer does not wander off the window. */
		wlr_cursor_warp_closest(server->cursor,
			&event->pointer->base, prev_x, prev_y);
		return;
	}
	process_cursor_motion(server, event->time_msec);
}

static void server_cursor_motion_absolute(
		struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an _absolute_
	 * motion event, from 0..1 on each axis. This happens, for example, when
	 * wlroots is running under a Wayland window rather than KMS+DRM, and you
	 * move the mouse over the window. You could enter the window from any edge,
	 * so we have to warp the mouse there. There is also some hardware which
	 * emits these events. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	double prev_x = server->cursor->x, prev_y = server->cursor->y;
	wlr_cursor_warp_absolute(server->cursor, &event->pointer->base, event->x,
		event->y);
	struct content_scale scale = server_content_scale(server);
	if (server->keymap != NULL && server->mouse_touch_active == false &&
			km_pointer_motion(server->keymap,
				(server->cursor->x - prev_x) / scale.x,
				(server->cursor->y - prev_y) / scale.y,
				event->time_msec)) {
		wlr_cursor_warp_closest(server->cursor,
			&event->pointer->base, prev_x, prev_y);
		return;
	}
	process_cursor_motion(server, event->time_msec);
}

static void server_cursor_button(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits a button
	 * event. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *event = data;

	/* Android games only understand touches, so the left button acts as one
	 * finger. Other buttons keep the normal pointer behaviour. */
	if (event->button == BTN_LEFT) {
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			double sx, sy;
			struct wlr_surface *surface = NULL;
			struct tinywl_toplevel *toplevel = desktop_toplevel_at(server,
					server->cursor->x, server->cursor->y, &surface, &sx, &sy);
			if (surface != NULL) {
				focus_toplevel(toplevel);
				server->touches[0].surface = surface;
				server->touches[0].sx = sx;
				server->touches[0].sy = sy;
				server->touches[0].active = true;
				server->mouse_touch_active = true;
				wlr_seat_touch_notify_down(server->seat, surface,
					event->time_msec, 0, sx, sy);
				wlr_seat_touch_notify_frame(server->seat);
			}
		} else if (server->mouse_touch_active) {
			server->mouse_touch_active = false;
			server->touches[0].active = false;
			wlr_seat_touch_notify_up(server->seat, event->time_msec, 0);
			wlr_seat_touch_notify_frame(server->seat);
		}
		return;
	}

	/* Notify the client with pointer focus that a button press has occurred */
	wlr_seat_pointer_notify_button(server->seat,
			event->time_msec, event->button, event->state);
	if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		/* If you released any buttons, we exit interactive move/resize mode. */
		reset_cursor_mode(server);
	} else {
		/* Focus that client if the button was _pressed_ */
		double sx, sy;
		struct wlr_surface *surface = NULL;
		struct tinywl_toplevel *toplevel = desktop_toplevel_at(server,
				server->cursor->x, server->cursor->y, &surface, &sx, &sy);
		focus_toplevel(toplevel);
	}
}

static void server_cursor_axis(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an axis event,
	 * for example when you move the scroll wheel. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	/* Notify the client with pointer focus of the axis event. */
	wlr_seat_pointer_notify_axis(server->seat,
			event->time_msec, event->orientation, event->delta,
			event->delta_discrete, event->source, event->relative_direction);
}

static void server_cursor_frame(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an frame
	 * event. Frame events are sent after regular pointer events to group
	 * multiple events together. For instance, two axis events may happen at the
	 * same time, in which case a frame event won't be sent in between. */
	struct tinywl_server *server =
		wl_container_of(listener, server, cursor_frame);
	/* Notify the client with pointer focus of the frame event. */
	wlr_seat_pointer_notify_frame(server->seat);
}

static void output_frame(struct wl_listener *listener, void *data) {
	/* This function is called every time an output is ready to display a frame,
	 * generally at the output's refresh rate (e.g. 60Hz). */
	struct tinywl_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene *scene = output->server->scene;

	/* Surface commits reset the buffer destination sizes, and the output may
	 * have been resized: keep the fixed-resolution layout up to date right
	 * before rendering. This is idempotent and cheap. */
	server_arrange_toplevels(output->server);

	struct wlr_scene_output *scene_output = wlr_scene_get_scene_output(
		scene, output->wlr_output);

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	bool resized = output->pending_width > 0 && output->pending_height > 0;
	if (resized) {
		wlr_output_state_set_custom_mode(&state,
			output->pending_width, output->pending_height, 0);
	}

	if (!wlr_scene_output_build_state(scene_output, &state, NULL) ||
			!wlr_output_commit_state(output->wlr_output, &state)) {
		wlr_log(WLR_DEBUG, "DIAG frame: commit failed");
	} else if (resized) {
		output->pending_width = 0;
		output->pending_height = 0;
	}
	wlr_output_state_finish(&state);

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_needs_frame(struct wl_listener *listener, void *data) {
	/* Something (a new client buffer, a frame callback, screencopy, ...) asks
	 * for a new frame while the output is idle. Without this the compositor
	 * would never render again on an idle nested output, and screencopy
	 * requests would time out. */
	struct tinywl_output *output = wl_container_of(listener, output, needs_frame);
	wlr_output_schedule_frame(output->wlr_output);
}

static int output_snap_cb(void *data) {
	struct tinywl_server *server = data;
	struct tinywl_output *output = server_first_output(server);
	if (output == NULL || server->cfg_width <= 0 || server->cfg_height <= 0) {
		return 0;
	}

	int width = output->wlr_output->width;
	int height = output->wlr_output->height;
	if (width <= 0 || height <= 0) {
		return 0;
	}

	double aspect = (double)server->cfg_width / (double)server->cfg_height;
	int snapped_w = width;
	int snapped_h = (int)lround(width / aspect);
	if (snapped_h > height) {
		snapped_h = height;
		snapped_w = (int)lround(height * aspect);
	}
	if (snapped_w < 1 || snapped_h < 1) {
		return 0;
	}
	if (snapped_w == width && snapped_h == height) {
		return 0;
	}

	output->pending_width = snapped_w;
	output->pending_height = snapped_h;
	wlr_output_schedule_frame(output->wlr_output);
	return 0;
}

static void output_request_state(struct wl_listener *listener, void *data) {
	/* The backend asks for a new size when the host window is resized. Do
	 * not commit anything here: the new size is applied together with the
	 * next rendered frame, so no uninitialized or stale buffer is ever
	 * presented. That is what made resizing flicker. */
	struct tinywl_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	struct tinywl_server *server = output->server;

	int req_w = 0, req_h = 0;
	if ((event->state->committed & WLR_OUTPUT_STATE_MODE) &&
			event->state->mode_type == WLR_OUTPUT_STATE_MODE_CUSTOM) {
		req_w = event->state->custom_mode.width;
		req_h = event->state->custom_mode.height;
	} else if (event->state->committed & WLR_OUTPUT_STATE_BUFFER) {
		req_w = event->state->buffer->width;
		req_h = event->state->buffer->height;
	}
	if (req_w <= 0 || req_h <= 0) {
		return;
	}

	/* During an interactive resize the configure size is only a maximum.
	 * Committing a buffer with the client aspect keeps the window in that
	 * aspect ratio, which is what SDL and Qt do for video-like windows. */
	if (server->cfg_width > 0 && server->cfg_height > 0 && req_w > 0 && req_h > 0) {
		double aspect = (double)server->cfg_width / (double)server->cfg_height;
		int snapped_w = req_w;
		int snapped_h = (int)lround(req_w / aspect);
		if (snapped_h > req_h) {
			snapped_h = req_h;
			snapped_w = (int)lround(req_h * aspect);
		}
		if (snapped_w > 0 && snapped_h > 0) {
			req_w = snapped_w;
			req_h = snapped_h;
		}
	}
	wlr_log(WLR_INFO, "resize req -> %dx%d", req_w, req_h);

	output->pending_width = req_w;
	output->pending_height = req_h;
	server_arrange_toplevels(server);
	wlr_output_schedule_frame(output->wlr_output);
}

static void output_destroy(struct wl_listener *listener, void *data) {
	struct tinywl_output *output = wl_container_of(listener, output, destroy);

	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->needs_frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
}

static void server_new_output(struct wl_listener *listener, void *data) {
	/* This event is raised by the backend when a new output (aka a display or
	 * monitor) becomes available. */
	struct tinywl_server *server =
		wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	/* Configures the output created by the backend to use our allocator
	 * and our renderer. Must be done once, before committing the output */
	wlr_output_init_render(wlr_output, server->allocator, server->renderer);

	/* The output may be disabled, switch it on. */
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);

	/* Some backends don't have modes. DRM+KMS does, and we need to set a mode
	 * before we can use the output. The mode is a tuple of (width, height,
	 * refresh rate), and each monitor supports only a specific set of modes. We
	 * just pick the monitor's preferred mode, a more sophisticated compositor
	 * would let the user configure it. */
	if (server->cfg_width > 0 && server->cfg_height > 0) {
		/* The Wayland backend cannot do refresh rates at all (it always
		 * follows the host compositor's repaint cycle), a non-zero value
		 * makes the whole state commit fail. */
		int refresh = wlr_output_is_wl(wlr_output) ? 0 : server->cfg_refresh;
		wlr_output_state_set_custom_mode(&state, server->cfg_width,
			server->cfg_height, refresh);
	} else {
		struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
		if (mode != NULL) {
			wlr_output_state_set_mode(&state, mode);
		}
	}

	/* Atomically applies the new output state. */
	wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);

	/* Allocates and configures our state for this output */
	struct tinywl_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;

	/* Sets up a listener for the frame event. */
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);

	/* Sets up a listener for the "needs frame" event. */
	output->needs_frame.notify = output_needs_frame;
	wl_signal_add(&wlr_output->events.needs_frame, &output->needs_frame);

	/* Sets up a listener for the state request event. */
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);

	/* Sets up a listener for the destroy event. */
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);

	wl_list_insert(&server->outputs, &output->link);

	/* Adds this to the output layout. The add_auto function arranges outputs
	 * from left-to-right in the order they appear. A more sophisticated
	 * compositor would let the user configure the arrangement of outputs in the
	 * layout.
	 *
	 * The output layout utility automatically adds a wl_output global to the
	 * display, which Wayland clients can see to find out information about the
	 * output (such as DPI, scale factor, manufacturer, etc).
	 */
	struct wlr_output_layout_output *l_output = wlr_output_layout_add_auto(server->output_layout,
		wlr_output);
	struct wlr_scene_output *scene_output = wlr_scene_output_create(server->scene, wlr_output);
	wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
}

static void xdg_toplevel_map(struct wl_listener *listener, void *data) {
	/* Called when the surface is mapped, or ready to display on-screen. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, map);

	wl_list_insert(&toplevel->server->toplevels, &toplevel->link);

	toplevel_update_layout(toplevel);

	focus_toplevel(toplevel);
	overlay_sync(toplevel->server);
	server_arrange_toplevels(toplevel->server);
	overlay_raise(toplevel->server->overlay);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data) {
	/* Called when the surface is unmapped, and should no longer be shown. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, unmap);

	/* Reset the cursor mode if the grabbed toplevel was unmapped. */
	if (toplevel == toplevel->server->grabbed_toplevel) {
		reset_cursor_mode(toplevel->server);
	}

	wl_list_remove(&toplevel->link);
	server_arrange_toplevels(toplevel->server);
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data) {
	/* Called when a new surface state is committed. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, commit);
	struct tinywl_server *server = toplevel->server;

	if (toplevel->xdg_toplevel->base->initial_commit) {
		/* When an xdg_surface performs an initial commit, the compositor must
		 * reply with a configure so the client can map the surface.
		 *
		 * We pin the client to the configured logical resolution and never
		 * send a size configure again afterwards: the output (host window)
		 * may be resized at any time, and the picture is scaled instead of
		 * asking the client to render at another resolution. */
		if (server->cfg_width > 0 && server->cfg_height > 0) {
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel,
				server->cfg_width, server->cfg_height);
		} else {
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, 0, 0);
		}
	}

	struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
	if (surface->current.width != toplevel->last_surface_width ||
			surface->current.height != toplevel->last_surface_height) {
		toplevel->last_surface_width = surface->current.width;
		toplevel->last_surface_height = surface->current.height;
		wlr_log(WLR_DEBUG, "toplevel surface is now %dx%d",
			surface->current.width, surface->current.height);
	}

	/* The scene-graph reset the destination size of the buffer when the new
	 * state was committed, re-apply our scaling and position. */
	toplevel_update_layout(toplevel);
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
	/* Called when the xdg_toplevel is destroyed. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, destroy);

	wl_list_remove(&toplevel->map.link);
	wl_list_remove(&toplevel->unmap.link);
	wl_list_remove(&toplevel->commit.link);
	wl_list_remove(&toplevel->destroy.link);
	wl_list_remove(&toplevel->request_move.link);
	wl_list_remove(&toplevel->request_resize.link);
	wl_list_remove(&toplevel->request_maximize.link);
	wl_list_remove(&toplevel->request_fullscreen.link);

	free(toplevel);
}

static void begin_interactive(struct tinywl_toplevel *toplevel,
		enum tinywl_cursor_mode mode, uint32_t edges) {
	/* This function sets up an interactive move or resize operation, where the
	 * compositor stops propagating pointer events to clients and instead
	 * consumes them itself, to move or resize windows. */
	struct tinywl_server *server = toplevel->server;

	server->grabbed_toplevel = toplevel;
	server->cursor_mode = mode;

	if (mode == TINYWL_CURSOR_MOVE) {
		server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
		server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
	} else {
		struct wlr_box *geo_box = &toplevel->xdg_toplevel->base->geometry;

		double border_x = (toplevel->scene_tree->node.x + geo_box->x) +
			((edges & WLR_EDGE_RIGHT) ? geo_box->width : 0);
		double border_y = (toplevel->scene_tree->node.y + geo_box->y) +
			((edges & WLR_EDGE_BOTTOM) ? geo_box->height : 0);
		server->grab_x = server->cursor->x - border_x;
		server->grab_y = server->cursor->y - border_y;

		server->grab_geobox = *geo_box;
		server->grab_geobox.x += toplevel->scene_tree->node.x;
		server->grab_geobox.y += toplevel->scene_tree->node.y;

		server->resize_edges = edges;
	}
}

static void xdg_toplevel_request_move(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to begin an interactive
	 * move, typically because the user clicked on their client-side
	 * decorations. Note that a more sophisticated compositor should check the
	 * provided serial against a list of button press serials sent to this
	 * client, to prevent the client from requesting this whenever they want. */
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, request_move);
	begin_interactive(toplevel, TINYWL_CURSOR_MOVE, 0);
}

static void xdg_toplevel_request_resize(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to begin an interactive
	 * resize, typically because the user clicked on their client-side
	 * decorations. Note that a more sophisticated compositor should check the
	 * provided serial against a list of button press serials sent to this
	 * client, to prevent the client from requesting this whenever they want. */
	struct wlr_xdg_toplevel_resize_event *event = data;
	struct tinywl_toplevel *toplevel = wl_container_of(listener, toplevel, request_resize);
	if (toplevel->server->cfg_width > 0 && toplevel->server->cfg_height > 0) {
		/* The client resolution is fixed; resizing it is pointless. */
		return;
	}
	begin_interactive(toplevel, TINYWL_CURSOR_RESIZE, event->edges);
}

static void xdg_toplevel_request_maximize(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to maximize itself,
	 * typically because the user clicked on the maximize button on client-side
	 * decorations. tinywl doesn't support maximization, but to conform to
	 * xdg-shell protocol we still must send a configure.
	 * wlr_xdg_surface_schedule_configure() is used to send an empty reply.
	 * However, if the request was sent before an initial commit, we don't do
	 * anything and let the client finish the initial surface setup. */
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_maximize);
	if (toplevel->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
	}
}

static void xdg_toplevel_request_fullscreen(
		struct wl_listener *listener, void *data) {
	/* Just as with request_maximize, we must send a configure here. */
	struct tinywl_toplevel *toplevel =
		wl_container_of(listener, toplevel, request_fullscreen);
	if (toplevel->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
	}
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
	/* This event is raised when a client creates a new toplevel (application window). */
	struct tinywl_server *server = wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *xdg_toplevel = data;

	/* Allocate a tinywl_toplevel for this surface */
	struct tinywl_toplevel *toplevel = calloc(1, sizeof(*toplevel));
	toplevel->server = server;
	toplevel->serial = ++server->next_toplevel_serial;
	toplevel->xdg_toplevel = xdg_toplevel;
	toplevel->scene_tree =
		wlr_scene_xdg_surface_create(&toplevel->server->scene->tree, xdg_toplevel->base);
	toplevel->scene_tree->node.data = toplevel;
	xdg_toplevel->base->data = toplevel->scene_tree;

	/* Listen to the various events it can emit */
	toplevel->map.notify = xdg_toplevel_map;
	wl_signal_add(&xdg_toplevel->base->surface->events.map, &toplevel->map);
	toplevel->unmap.notify = xdg_toplevel_unmap;
	wl_signal_add(&xdg_toplevel->base->surface->events.unmap, &toplevel->unmap);
	toplevel->commit.notify = xdg_toplevel_commit;
	wl_signal_add(&xdg_toplevel->base->surface->events.commit, &toplevel->commit);

	toplevel->destroy.notify = xdg_toplevel_destroy;
	wl_signal_add(&xdg_toplevel->events.destroy, &toplevel->destroy);

	/* cotd */
	toplevel->request_move.notify = xdg_toplevel_request_move;
	wl_signal_add(&xdg_toplevel->events.request_move, &toplevel->request_move);
	toplevel->request_resize.notify = xdg_toplevel_request_resize;
	wl_signal_add(&xdg_toplevel->events.request_resize, &toplevel->request_resize);
	toplevel->request_maximize.notify = xdg_toplevel_request_maximize;
	wl_signal_add(&xdg_toplevel->events.request_maximize, &toplevel->request_maximize);
	toplevel->request_fullscreen.notify = xdg_toplevel_request_fullscreen;
	wl_signal_add(&xdg_toplevel->events.request_fullscreen, &toplevel->request_fullscreen);
}

static void xdg_popup_commit(struct wl_listener *listener, void *data) {
	/* Called when a new surface state is committed. */
	struct tinywl_popup *popup = wl_container_of(listener, popup, commit);

	if (popup->xdg_popup->base->initial_commit) {
		/* When an xdg_surface performs an initial commit, the compositor must
		 * reply with a configure so the client can map the surface.
		 * tinywl sends an empty configure. A more sophisticated compositor
		 * might change an xdg_popup's geometry to ensure it's not positioned
		 * off-screen, for example. */
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

static void xdg_popup_destroy(struct wl_listener *listener, void *data) {
	/* Called when the xdg_popup is destroyed. */
	struct tinywl_popup *popup = wl_container_of(listener, popup, destroy);

	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);

	free(popup);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data) {
	/* This event is raised when a client creates a new popup. */
	struct wlr_xdg_popup *xdg_popup = data;

	struct tinywl_popup *popup = calloc(1, sizeof(*popup));
	popup->xdg_popup = xdg_popup;

	/* We must add xdg popups to the scene graph so they get rendered. The
	 * wlroots scene graph provides a helper for this, but to use it we must
	 * provide the proper parent scene node of the xdg popup. To enable this,
	 * we always set the user data field of xdg_surfaces to the corresponding
	 * scene node. */
	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
	assert(parent != NULL);
	struct wlr_scene_tree *parent_tree = parent->data;
	xdg_popup->base->data = wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);

	popup->commit.notify = xdg_popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);

	popup->destroy.notify = xdg_popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

static void usage(FILE *f, const char *argv0) {
	fprintf(f,
		"Usage: %s [OPTIONS]\n"
		"\n"
		"A nested wlroots compositor for Waydroid, with per-app touch keymaps.\n"
		"\n"
		"Options:\n"
		"  -w, --width PX          Logical resolution Android renders at (default 1920)\n"
		"  -h, --height PX         Logical resolution Android renders at (default 1080)\n"
		"  -r, --refresh MHZ       Refresh in mHz for DRM outputs (default 60000)\n"
		"  -k, --keymap-dir DIR    Directory of keymap profiles\n"
		"      --scheme NAME       Scheme name to pick inside each app (e.g. 牛杰)\n"
		"  -s, --startup CMD       Command to run once the socket is up\n"
		"      --socket NAME       Socket name (default: auto, wayland-N)\n"
		"      --log-level LEVEL   quiet, error, info or debug (default info)\n"
		"      --hud               Start with the key hint HUD visible\n"
		"      --tiling            Tile every app window (Waydroid multi-window)\n"
		"      --control-socket P  Unix socket for GUI control commands\n"
		"      --import PATH       Import a MuMu keymap file or directory\n"
		"      --list-schemes      List keymap app/scheme entries and exit\n"
		"      --no-keys           Do not load any keymap, forward every key\n"
		"      --check-keymaps     Validate profiles in --keymap-dir and exit\n"
		"  -V, --version           Print version and exit\n"
		"      --help              Print this help and exit\n",
		argv0);
}

/* XDG search order for keymaps when --keymap-dir is not given. */
static const char *default_keymap_dir(void) {
	static char buf[4096];
	const char *env = getenv("MIYU_WL_KEYMAPS");
	if (env != NULL && env[0] != '\0') return env;
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg != NULL && xdg[0] != '\0') {
		snprintf(buf, sizeof(buf), "%s/miyu-wl/keymaps", xdg);
		return buf;
	}
	if (home != NULL && home[0] != '\0') {
		snprintf(buf, sizeof(buf), "%s/.config/miyu-wl/keymaps", home);
		DIR *d = opendir(buf);
		if (d != NULL) { closedir(d); return buf; }
	}
	snprintf(buf, sizeof(buf), "/usr/share/miyu-wl/keymaps");
	return buf;
}

static int parse_log_level(const char *s) {
	if (strcmp(s, "quiet") == 0) return WLR_SILENT;
	if (strcmp(s, "error") == 0) return WLR_ERROR;
	if (strcmp(s, "info") == 0) return WLR_INFO;
	if (strcmp(s, "debug") == 0) return WLR_DEBUG;
	return -1;
}

int main(int argc, char *argv[]) {
	char *startup_cmd = NULL;
	int cfg_w = 1920, cfg_h = 1080, cfg_r = 60000;
	const char *keymap_dir = NULL;
	const char *socket_name = NULL;
	const char *schema_opt = NULL;
	const char *ctl_path = NULL;
	const char *log_level = "info";
	bool no_keys = false, check_keymaps = false, hud_start = false;
	bool tiling_start = false;
	const char *import_src = NULL;
	bool list_schemes = false;

	static const struct option long_opts[] = {
		{ "width", required_argument, NULL, 'w' },
		{ "height", required_argument, NULL, 'h' },
		{ "refresh", required_argument, NULL, 'r' },
		{ "keymap-dir", required_argument, NULL, 'k' },
		{ "startup", required_argument, NULL, 's' },
		{ "socket", required_argument, NULL, 1001 },
		{ "log-level", required_argument, NULL, 1002 },
		{ "scheme", required_argument, NULL, 1006 },
		{ "control-socket", required_argument, NULL, 1008 },
		{ "import", required_argument, NULL, 1009 },
		{ "list-schemes", no_argument, NULL, 1010 },
		{ "no-keys", no_argument, NULL, 1003 },
		{ "hud", no_argument, NULL, 1007 },
		{ "tiling", no_argument, NULL, 1011 },
		{ "check-keymaps", no_argument, NULL, 1004 },
		{ "version", no_argument, NULL, 'V' },
		{ "help", no_argument, NULL, 1005 },
		{ NULL, 0, NULL, 0 },
	};

	int c;
	while ((c = getopt_long(argc, argv, "w:h:r:k:s:V", long_opts, NULL)) != -1) {
		switch (c) {
		case 's':
			startup_cmd = optarg;
			break;
		case 'w':
			cfg_w = atoi(optarg);
			break;
		case 'h':
			cfg_h = atoi(optarg);
			break;
		case 'r':
			cfg_r = atoi(optarg);
			break;
		case 'k':
			keymap_dir = optarg;
			break;
		case 1001:
			socket_name = optarg;
			break;
		case 1002:
			log_level = optarg;
			break;
		case 1006:
			schema_opt = optarg;
			break;
		case 1007:
			hud_start = true;
			break;
		case 1011:
			tiling_start = true;
			break;
		case 1008:
			ctl_path = optarg;
			break;
		case 1009:
			import_src = optarg;
			break;
		case 1010:
			list_schemes = true;
			break;
		case 1003:
			no_keys = true;
			break;
		case 1004:
			check_keymaps = true;
			break;
		case 'V':
			printf("miyu-wl %s\n", MIYU_WL_VERSION);
			return 0;
		case 1005:
			usage(stdout, argv[0]);
			return 0;
		default:
			usage(stderr, argv[0]);
			return 2;
		}
	}

	if (cfg_w <= 0 || cfg_h <= 0) {
		fprintf(stderr, "miyu-wl: width and height must be positive\n");
		return 2;
	}
	int level = parse_log_level(log_level);
	if (level < 0) {
		fprintf(stderr, "miyu-wl: unknown log level '%s'\n", log_level);
		return 2;
	}
	wlr_log_init(level, NULL);

	if (keymap_dir == NULL && !no_keys)
		keymap_dir = default_keymap_dir();

	if (import_src != NULL) {
		int n = km_import(keymap_dir, import_src);
		if (n < 0) {
			fprintf(stderr, "miyu-wl: cannot import %s\n", import_src);
			return 1;
		}
		printf("miyu-wl: imported %d file(s)\n", n);
		return 0;
	}
	if (list_schemes) {
		char out[8192];
		int n = km_list_schemes(keymap_dir, out, sizeof(out));
		fputs(out, stdout);
		(void)n;
		return 0;
	}
	if (check_keymaps) {
		struct km_ops ops = {0};
		struct km *km = km_load(keymap_dir, schema_opt, &ops);
		int n = km_dump(km);
		km_destroy(km);
		if (n == 0) {
			fprintf(stderr, "miyu-wl: no usable keymap in %s\n", keymap_dir);
			return 1;
		}
		printf("miyu-wl: %d bindings valid\n", n);
		return 0;
	}

	struct tinywl_server server = {0};
	server.ctl_fd = -1;
	server.tiling = tiling_start;
	server.cfg_width = cfg_w;
	server.cfg_height = cfg_h;
	server.cfg_refresh = cfg_r;
	/* The Wayland display is managed by libwayland. It handles accepting
	 * clients from the Unix socket, managing Wayland globals, and so on. */
	server.wl_display = wl_display_create();
	server.snap_timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(server.wl_display), output_snap_cb, &server);
	/* The backend is a wlroots feature which abstracts the underlying input and
	 * output hardware. The autocreate option will choose the most suitable
	 * backend based on the current environment, such as opening an X11 window
	 * if an X11 server is running. */
	server.backend = wlr_backend_autocreate(wl_display_get_event_loop(server.wl_display), NULL);
	if (server.backend == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_backend");
		return 1;
	}

	/* Autocreates a renderer, either Pixman, GLES2 or Vulkan for us. The user
	 * can also specify a renderer using the WLR_RENDERER env var.
	 * The renderer is responsible for defining the various pixel formats it
	 * supports for shared memory, this configures that for clients. */
	server.renderer = wlr_renderer_autocreate(server.backend);
	if (server.renderer == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_renderer");
		return 1;
	}

	wlr_renderer_init_wl_display(server.renderer, server.wl_display);

	/* Autocreates an allocator for us.
	 * The allocator is the bridge between the renderer and the backend. It
	 * handles the buffer creation, allowing wlroots to render onto the
	 * screen */
	server.allocator = wlr_allocator_autocreate(server.backend,
		server.renderer);
	if (server.allocator == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_allocator");
		return 1;
	}

	/* This creates some hands-off wlroots interfaces. The compositor is
	 * necessary for clients to allocate surfaces, the subcompositor allows to
	 * assign the role of subsurfaces to surfaces and the data device manager
	 * handles the clipboard. Each of these wlroots interfaces has room for you
	 * to dig your fingers in and play with their behavior if you want. Note that
	 * the clients cannot set the selection directly without compositor approval,
	 * see the handling of the request_set_selection event below.*/
	wlr_compositor_create(server.wl_display, 5, server.renderer);
	wlr_subcompositor_create(server.wl_display);
	wlr_viewporter_create(server.wl_display);
	wlr_data_device_manager_create(server.wl_display);
	wlr_screencopy_manager_v1_create(server.wl_display);

	/* Creates an output layout, which a wlroots utility for working with an
	 * arrangement of screens in a physical layout. */
	server.output_layout = wlr_output_layout_create(server.wl_display);
	wlr_xdg_output_manager_v1_create(server.wl_display, server.output_layout);

	/* Configure a listener to be notified when new outputs are available on the
	 * backend. */
	wl_list_init(&server.outputs);
	server.new_output.notify = server_new_output;
	wl_signal_add(&server.backend->events.new_output, &server.new_output);

	/* Create a scene graph. This is a wlroots abstraction that handles all
	 * rendering and damage tracking. All the compositor author needs to do
	 * is add things that should be rendered to the scene graph at the proper
	 * positions and then call wlr_scene_output_commit() to render a frame if
	 * necessary.
	 */
	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(server.scene, server.output_layout);

	/* Set up xdg-shell version 3. The xdg-shell is a Wayland protocol which is
	 * used for application windows. For more detail on shells, refer to
	 * https://drewdevault.com/2018/07/29/Wayland-shells.html.
	 */
	wl_list_init(&server.toplevels);
	wl_list_init(&server.touches_list);
	server.xdg_shell = wlr_xdg_shell_create(server.wl_display, 3);
	server.new_xdg_toplevel.notify = server_new_xdg_toplevel;
	wl_signal_add(&server.xdg_shell->events.new_toplevel, &server.new_xdg_toplevel);
	server.new_xdg_popup.notify = server_new_xdg_popup;
	wl_signal_add(&server.xdg_shell->events.new_popup, &server.new_xdg_popup);

	/*
	 * Creates a cursor, which is a wlroots utility for tracking the cursor
	 * image shown on screen.
	 */
	server.cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server.cursor, server.output_layout);

	/* Creates an xcursor manager, another wlroots utility which loads up
	 * Xcursor themes to source cursor images from and makes sure that cursor
	 * images are available at all scale factors on the screen (necessary for
	 * HiDPI support). */
	server.cursor_mgr = wlr_xcursor_manager_create(NULL, 24);

	/*
	 * wlr_cursor *only* displays an image on screen. It does not move around
	 * when the pointer moves. However, we can attach input devices to it, and
	 * it will generate aggregate events for all of them. In these events, we
	 * can choose how we want to process them, forwarding them to clients and
	 * moving the cursor around. More detail on this process is described in
	 * https://drewdevault.com/2018/07/17/Input-handling-in-wlroots.html.
	 *
	 * And more comments are sprinkled throughout the notify functions above.
	 */
	server.cursor_mode = TINYWL_CURSOR_PASSTHROUGH;
	server.cursor_motion.notify = server_cursor_motion;
	wl_signal_add(&server.cursor->events.motion, &server.cursor_motion);
	server.cursor_motion_absolute.notify = server_cursor_motion_absolute;
	wl_signal_add(&server.cursor->events.motion_absolute,
			&server.cursor_motion_absolute);
	server.cursor_button.notify = server_cursor_button;
	wl_signal_add(&server.cursor->events.button, &server.cursor_button);
	server.cursor_axis.notify = server_cursor_axis;
	wl_signal_add(&server.cursor->events.axis, &server.cursor_axis);
	server.cursor_frame.notify = server_cursor_frame;
	wl_signal_add(&server.cursor->events.frame, &server.cursor_frame);

	/*
	 * Configures a seat, which is a single "seat" at which a user sits and
	 * operates the computer. This conceptually includes up to one keyboard,
	 * pointer, touch, and drawing tablet device. We also rig up a listener to
	 * let us know when new input devices are available on the backend.
	 */
	wl_list_init(&server.keyboards);
	server.new_input.notify = server_new_input;
	wl_signal_add(&server.backend->events.new_input, &server.new_input);
	server.seat = wlr_seat_create(server.wl_display, "seat0");
	server.request_cursor.notify = seat_request_cursor;
	wl_signal_add(&server.seat->events.request_set_cursor,
			&server.request_cursor);
	server.pointer_focus_change.notify = seat_pointer_focus_change;
	wl_signal_add(&server.seat->pointer_state.events.focus_change,
			&server.pointer_focus_change);
	server.request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&server.seat->events.request_set_selection,
			&server.request_set_selection);

	/* Add a Unix socket to the Wayland display. */
	const char *socket;
	if (socket_name != NULL) {
		socket = wl_display_add_socket(server.wl_display, socket_name) == 0
			? socket_name : NULL;
	} else {
		socket = wl_display_add_socket_auto(server.wl_display);
	}
	if (!socket) {
		wlr_log(WLR_ERROR, "cannot create Wayland socket");
		wlr_backend_destroy(server.backend);
		return 1;
	}

	/* Start the backend. This will enumerate outputs and inputs, become the DRM
	 * master, etc */
	if (!wlr_backend_start(server.backend)) {
		wlr_backend_destroy(server.backend);
		wl_display_destroy(server.wl_display);
		return 1;
	}

	/* Set the WAYLAND_DISPLAY environment variable to our socket and run the
	 * startup command if requested. */
	if (keymap_dir != NULL) {
		struct km_ops ops = km_ops_for_server(&server);
		server.keymap = km_load(keymap_dir, NULL, &ops);
		server.keymap_dir = keymap_dir;
		if (server.keymap == NULL) {
			wlr_log(WLR_ERROR, "no usable keymap profile in %s", keymap_dir);
		} else {
			km_dump(server.keymap);
			server.km_timer = wl_event_loop_add_timer(
				wl_display_get_event_loop(server.wl_display),
				km_timer_cb, &server);
		}
	}
	server.hud_visible = hud_start;
	server.overlay = overlay_create(&server.scene->tree, cfg_w, cfg_h,
		wl_display_get_event_loop(server.wl_display));
	if (server.overlay != NULL && server.keymap != NULL)
		overlay_sync(&server);
	if (schema_opt != NULL)
		snprintf(server.scheme, sizeof(server.scheme), "%s", schema_opt);
	if (ctl_path != NULL && ctl_init(&server, ctl_path) == 0)
		wlr_log(WLR_INFO, "control socket at %s", ctl_path);

	setenv("WAYLAND_DISPLAY", socket, true);
	if (startup_cmd) {
		if (fork() == 0) {
			execl("/bin/sh", "/bin/sh", "-c", startup_cmd, (void *)NULL);
		}
	}
	/* Run the Wayland event loop. This does not return until you exit the
	 * compositor. Starting the backend rigged up all of the necessary event
	 * loop configuration to listen to libinput events, DRM events, generate
	 * frame events at the refresh rate, and so on. */
	wlr_log(WLR_INFO, "Running Wayland compositor on WAYLAND_DISPLAY=%s",
			socket);
	wl_display_run(server.wl_display);


	/* Once wl_display_run returns, we destroy all clients then shut down the
	 * server. */
	wl_display_destroy_clients(server.wl_display);

	if (server.ctl_src != NULL) wl_event_source_remove(server.ctl_src);
	if (server.ctl_fd >= 0) close(server.ctl_fd);
	if (ctl_path != NULL) unlink(ctl_path);
	overlay_destroy(server.overlay);
	km_destroy(server.keymap);
	if (server.km_timer != NULL)
		wl_event_source_remove(server.km_timer);
	wl_list_remove(&server.new_xdg_toplevel.link);
	wl_list_remove(&server.new_xdg_popup.link);

	wl_list_remove(&server.cursor_motion.link);
	wl_list_remove(&server.cursor_motion_absolute.link);
	wl_list_remove(&server.cursor_button.link);
	wl_list_remove(&server.cursor_axis.link);
	wl_list_remove(&server.cursor_frame.link);

	wl_list_remove(&server.new_input.link);
	wl_list_remove(&server.request_cursor.link);
	wl_list_remove(&server.pointer_focus_change.link);
	wl_list_remove(&server.request_set_selection.link);

	wl_list_remove(&server.new_output.link);

	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_xcursor_manager_destroy(server.cursor_mgr);
	wlr_cursor_destroy(server.cursor);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	wlr_backend_destroy(server.backend);
	wl_display_destroy(server.wl_display);
	return 0;
}
