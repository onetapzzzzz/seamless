#pragma once
#include <stddef.h>
// Edge is the location of the peer relative to this screen.
enum { EDGE_OFF, EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM };
enum { POINTER_IDLE, POINTER_CONNECTING, POINTER_SENDING, POINTER_RECEIVING };
enum { POINTER_MOVE, POINTER_BUTTON, POINTER_SCROLL };
int seamless_mouse_state(int *edge, int *along);
void seamless_mouse_cancel(void);
void seamless_mouse_enter(int along);
int seamless_mouse_input(int kind, int a, int b);
void seamless_mouse_side(int side);
int seamless_mouse_preference(void);
int mouse_setup(int side);
void mouse_changed(void);
void mouse_dimensions(int *w, int *h);
int mouse_inject(int x, int y, int old, int buttons, int vertical, int horizontal);
int seamless_drag_offer(const char *const *paths, size_t count, int along, unsigned tint, int iconSize);
int seamless_capture_drag(void);
void seamless_captured(void);
int seamless_landing(void);
void seamless_local_drop(int x, int y);
void seamless_drag_cancel(void);
void drag_portal(int edge, int visible);
int drop_directory(int x, int y, char *out, size_t capacity);
void drag_badge(int x, int y, int visible);

void drag_badge_name(const char *name);

unsigned drag_icon_tint(const char *path);
void drag_set_tint(unsigned tint);
void ui_drag_tint(unsigned tint);
