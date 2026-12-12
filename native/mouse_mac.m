#include "client.h"
#include "mouse_geometry.h"
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include <math.h>

#define INPUT_MARK 0x534d4f55
static CFMachPortRef tap;
static CFRunLoopSourceRef tap_source;
static int physical_left;
static int edge, captured, armed, escape_down;

static CGPoint parked;
static BOOL hidden, disassociated;
static double wheel_remainder[2];

void mouse_dimensions(int *w, int *h) {
    CGRect primary = CGDisplayBounds(CGMainDisplayID());
    *w = (int)primary.size.width;
    *h = (int)primary.size.height;
}
static CGPoint current_position(void) {
    CGEventRef e = CGEventCreate(NULL);
    if (!e)
        return CGPointMake(-1, -1);
    CGPoint p = CGEventGetLocation(e);
    CFRelease(e);
    return p;
}
static BOOL held(void) {
    for (int i = 0; i < 5; i++)
        if (CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState, (CGMouseButton)i))
            return YES;
    return NO;
}
static BOOL external_edge(int side, CGPoint p) {
    if (side == EDGE_LEFT)
        p.x -= 3;
    else if (side == EDGE_RIGHT)
        p.x += 3;
    else if (side == EDGE_TOP)
        p.y -= 3;
    else
        p.y += 3;
    CGDirectDisplayID display;
    uint32_t count = 0;
    return CGGetDisplaysWithPoint(p, 1, &display, &count) == kCGErrorSuccess && !count;
}
static void sync_capture(void) {
    int side, along, mode = seamless_mouse_state(&side, &along), w, h;
    mouse_dimensions(&w, &h);
    if (mode == POINTER_SENDING && !captured) {
        CGPoint p = current_position();
        BOOL files = seamless_capture_drag();
        if (!edge || (files ? !physical_left : held()) ||
            abs(edge_distance(side, (int)p.x, (int)p.y, w, h)) > (files ? 18 : 3)) {
            seamless_mouse_cancel();
            return;
        }
        if (files) {
            CGEventRef up =
                CGEventCreateMouseEvent(NULL, kCGEventLeftMouseUp, p, kCGMouseButtonLeft);
            if (!up) {
                seamless_mouse_cancel();
                return;
            }
            CGEventSetIntegerValueField(up, kCGEventSourceUserData, INPUT_MARK);
            CGEventPost(kCGHIDEventTap, up);
            CFRelease(up);
        }
        // Quartz disassociation only controls the foreground application's mouse.
        // Background capture pins the cursor independently of application focus.
        parked = p;
        disassociated =
            NSApp.active && CGAssociateMouseAndMouseCursorPosition(false) == kCGErrorSuccess;
        hidden = CGDisplayHideCursor(CGMainDisplayID()) == kCGErrorSuccess;
        if (!hidden || CGWarpMouseCursorPosition(parked) != kCGErrorSuccess) {
            if (hidden)
                CGDisplayShowCursor(CGMainDisplayID());
            if (disassociated)
                CGAssociateMouseAndMouseCursorPosition(true);
            hidden = disassociated = NO;
            seamless_mouse_cancel();
            return;
        }
        captured = 1;
        wheel_remainder[0] = wheel_remainder[1] = 0;
        seamless_captured();
    } else if (mode != POINTER_SENDING && captured) {
        int x, y;
        edge_return(side, along, w, h, &x, &y);
        captured = 0;
        armed = 0;
        if (disassociated)
            CGAssociateMouseAndMouseCursorPosition(true);
        CGWarpMouseCursorPosition(CGPointMake(x, y));
        if (hidden)
            CGDisplayShowCursor(CGMainDisplayID());
        disassociated = hidden = NO;
        drag_portal(edge, 0);
        if (seamless_landing()) {
            if (physical_left)
                drag_badge(x, y, 1);
            else {
                seamless_drag_cancel();
                ui_status("Удерживайте кнопку до перехода на второй экран");
            }
        }
    }
}
void mouse_changed(void) {
    dispatch_async(dispatch_get_main_queue(), ^{
      sync_capture();
    });
}
static int wheel(CGEventRef e, int axis) {
    CGEventField line =
        axis ? kCGScrollWheelEventFixedPtDeltaAxis2 : kCGScrollWheelEventFixedPtDeltaAxis1;
    CGEventField pixels =
        axis ? kCGScrollWheelEventPointDeltaAxis2 : kCGScrollWheelEventPointDeltaAxis1;
    double steps = CGEventGetIntegerValueField(e, kCGScrollWheelEventIsContinuous)
                       ? CGEventGetDoubleValueField(e, pixels) / 12.
                       : CGEventGetDoubleValueField(e, line);
    wheel_remainder[axis] += steps * 120.;
    int out = (int)wheel_remainder[axis];
    wheel_remainder[axis] -= out;
    return out;
}
static CGEventRef intercept(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *context) {
    (void)proxy;
    (void)context;
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        seamless_mouse_cancel();
        if (tap)
            CGEventTapEnable(tap, true);
        return e;
    }
    if (!e || !edge || CGEventGetIntegerValueField(e, kCGEventSourceUserData) == INPUT_MARK)
        return e;
    if (type == kCGEventLeftMouseDown)
        physical_left = 1;
    if (type == kCGEventLeftMouseUp)
        physical_left = 0;
    int side, along, mode = seamless_mouse_state(&side, &along);
    if (type == kCGEventKeyDown || type == kCGEventKeyUp) {
        if (CGEventGetIntegerValueField(e, kCGKeyboardEventKeycode) != 53)
            return e;
        if (type == kCGEventKeyUp && escape_down) {
            escape_down = 0;
            return NULL;
        }
        if (type == kCGEventKeyDown && (mode != POINTER_IDLE || seamless_landing())) {
            escape_down = 1;
            drag_badge(0, 0, 0);
            seamless_mouse_cancel();
            sync_capture();
            return NULL;
        }
        return e;
    }
    CGPoint p = CGEventGetLocation(e);
    BOOL move = type == kCGEventMouseMoved || type == kCGEventLeftMouseDragged ||
                type == kCGEventRightMouseDragged || type == kCGEventOtherMouseDragged;
    if (seamless_landing() && mode == POINTER_IDLE) {
        if (move)
            drag_badge((int)p.x, (int)p.y, 1);
        if (type == kCGEventLeftMouseUp) {
            drag_badge(0, 0, 0);
            seamless_local_drop((int)p.x, (int)p.y);
            return NULL;
        }
        if (type == kCGEventLeftMouseDown || type == kCGEventRightMouseDown) {
            seamless_drag_cancel();
            drag_badge(0, 0, 0);
        }
    }
    if (mode == POINTER_SENDING && !captured) {
        sync_capture();
        if (!captured)
            return e;
    }
    if (mode == POINTER_SENDING && captured) {
        if (move) {
            int dx = (int)CGEventGetIntegerValueField(e, kCGMouseEventDeltaX),
                dy = (int)CGEventGetIntegerValueField(e, kCGMouseEventDeltaY);
            if (!CGPointEqualToPoint(p, parked)) {
                CGEventSetLocation(e, parked);
                if (CGWarpMouseCursorPosition(parked) != kCGErrorSuccess) {
                    seamless_mouse_cancel();
                    return NULL;
                }
            }
            if (dx || dy)
                seamless_mouse_input(POINTER_MOVE, dx, dy);
        } else if (type == kCGEventScrollWheel) {
            int vertical = wheel(e, 0), horizontal = -wheel(e, 1);
            if (vertical || horizontal)
                seamless_mouse_input(POINTER_SCROLL, vertical, horizontal);
        } else {
            int b = (int)CGEventGetIntegerValueField(e, kCGMouseEventButtonNumber);
            if (b < 3)
                seamless_mouse_input(POINTER_BUTTON, b,
                                     type == kCGEventLeftMouseDown ||
                                         type == kCGEventRightMouseDown ||
                                         type == kCGEventOtherMouseDown);
        }
        return NULL;
    }
    int w, h;
    mouse_dimensions(&w, &h);
    BOOL inside = p.x >= 0 && p.x < w && p.y >= 0 && p.y < h;
    int distance = edge_distance(edge, (int)p.x, (int)p.y, w, h);
    if (mode == POINTER_IDLE && !seamless_landing()) {
        if (type == kCGEventLeftMouseDragged)
            drag_portal(edge, inside && distance < 60 &&
                                  external_edge(edge, CGPointMake(edge == EDGE_LEFT    ? 0
                                                                  : edge == EDGE_RIGHT ? w - 1
                                                                                       : p.x,
                                                                  edge == EDGE_TOP      ? 0
                                                                  : edge == EDGE_BOTTOM ? h - 1
                                                                                        : p.y)));
        if (type == kCGEventLeftMouseUp)
            drag_portal(edge, 0);
    }
    if (mode == POINTER_CONNECTING &&
        (!move || !inside || distance > (seamless_capture_drag() ? 18 : 3))) {
        seamless_mouse_cancel();
        return e;
    }
    if (mode != POINTER_IDLE || !move || !inside)
        return e;
    if (distance >= 5)
        armed = 1;
    if (armed && distance <= 0 && !held() && external_edge(edge, p)) {
        armed = 0;
        seamless_mouse_enter(edge_fraction(edge, (int)p.x, (int)p.y, w, h));
    }
    return e;
}
int mouse_setup(int side) {
    if (side && !tap) {
        NSDictionary *opts = @{(__bridge NSString *)kAXTrustedCheckOptionPrompt : @YES};
        if (!AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts)) {
            ui_status("Разрешите Seamless управление в «Конфиденциальность и безопасность → "
                      "Универсальный доступ», затем выберите край снова");
            return 0;
        }
        CGEventMask mask = 0;
        CGEventType events[] = {kCGEventMouseMoved,
                                kCGEventLeftMouseDown,
                                kCGEventLeftMouseUp,
                                kCGEventRightMouseDown,
                                kCGEventRightMouseUp,
                                kCGEventOtherMouseDown,
                                kCGEventOtherMouseUp,
                                kCGEventLeftMouseDragged,
                                kCGEventRightMouseDragged,
                                kCGEventOtherMouseDragged,
                                kCGEventScrollWheel,
                                kCGEventKeyDown,
                                kCGEventKeyUp};
        for (size_t i = 0; i < sizeof(events) / sizeof(*events); i++)
            mask |= CGEventMaskBit(events[i]);
        tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault,
                               mask, intercept, NULL);
        if (!tap) {
            if (@available(macOS 10.15, *))
                CGRequestListenEventAccess();
            ui_status("Проверьте разрешения Seamless на управление и мониторинг ввода, затем "
                      "откройте клиент снова");
            return 0;
        }
        tap_source = CFMachPortCreateRunLoopSource(NULL, tap, 0);
        CFRunLoopAddSource(CFRunLoopGetMain(), tap_source, kCFRunLoopCommonModes);
        CGEventTapEnable(tap, true);
    }
    drag_badge(0, 0, 0);
    drag_portal(side, 0);
    seamless_mouse_side(side);
    sync_capture();
    edge = side;
    armed = 0;
    if (!side && tap) {
        CFMachPortInvalidate(tap);
        CFRunLoopRemoveSource(CFRunLoopGetMain(), tap_source, kCFRunLoopCommonModes);
        CFRelease(tap_source);
        CFRelease(tap);
        tap = NULL;
        tap_source = NULL;
    }
    return 1;
}

// The receiver worker is the sole writer until it has released all buttons.
static CGEventSourceRef source;
static int previous_x = -1, previous_y = -1;
static struct {
    double at;
    int x, y, count;
} clicks[3];
static bool post_mouse(CGEventType type, int button, int x, int y, int count) {
    CGEventRef e = CGEventCreateMouseEvent(source, type, CGPointMake(x, y), (CGMouseButton)button);
    if (!e)
        return false;
    CGEventSetIntegerValueField(e, kCGEventSourceUserData, INPUT_MARK);
    if (count)
        CGEventSetIntegerValueField(e, kCGMouseEventClickState, count);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
    return true;
}
int mouse_inject(int x, int y, int old, int next, int vertical, int horizontal) {
    @autoreleasepool {
        if (!AXIsProcessTrusted())
            return 0;
        if (!source) {
            source = CGEventSourceCreate(kCGEventSourceStatePrivate);
            if (!source)
                return 0;
            CGEventSourceSetLocalEventsSuppressionInterval(source, 0);
        }
        const CGEventType down[] = {kCGEventLeftMouseDown, kCGEventRightMouseDown,
                                    kCGEventOtherMouseDown};
        const CGEventType up[] = {kCGEventLeftMouseUp, kCGEventRightMouseUp, kCGEventOtherMouseUp};
        BOOL atDragEdge = NO;
        if ((next | old) & 1) {
            int w, h;
            mouse_dimensions(&w, &h);
            int side = 0, along = 0;
            seamless_mouse_state(&side, &along);
            // The receive session uses the opposite edge to the sender.
            int local = side % 2 ? side + 1 : side - 1;
            atDragEdge = (next & 1) && edge_distance(local, x, y, w, h) < 60;
            drag_portal(local, atDragEdge);
        }
        if (previous_x != x || previous_y != y || (old && atDragEdge) ||
            (!old && !next && !vertical && !horizontal)) {
            int b = (old & 1) ? 0 : (old & 2) ? 1 : 2;
            CGEventType move = old ? (b == 0   ? kCGEventLeftMouseDragged
                                      : b == 1 ? kCGEventRightMouseDragged
                                               : kCGEventOtherMouseDragged)
                                   : kCGEventMouseMoved;
            if (!post_mouse(move, old ? b : 0, x, y, 0))
                return 0;
            previous_x = x;
            previous_y = y;
        }
        for (int b = 0; b < 3; b++)
            if ((old ^ next) & (1 << b)) {
                BOOL press = next & (1 << b);
                if (press) {
                    double now = NSProcessInfo.processInfo.systemUptime;
                    BOOL repeat = now - clicks[b].at <= [NSEvent doubleClickInterval] &&
                                  abs(x - clicks[b].x) <= 4 && abs(y - clicks[b].y) <= 4;
                    clicks[b].count = repeat ? clicks[b].count + 1 : 1;
                    clicks[b].x = x;
                    clicks[b].y = y;
                    clicks[b].at = now;
                }
                if (!post_mouse(press ? down[b] : up[b], b, x, y, clicks[b].count))
                    return 0;
            }
        if (vertical || horizontal) {
            CGEventRef e = CGEventCreateScrollWheelEvent(
                source, kCGScrollEventUnitPixel, 2,
                (int)copysign(ceil(abs(vertical) / 3.), vertical),
                (int)-copysign(ceil(abs(horizontal) / 3.), horizontal));
            if (!e)
                return 0;
            CGEventSetIntegerValueField(e, kCGEventSourceUserData, INPUT_MARK);
            CGEventPost(kCGHIDEventTap, e);
            CFRelease(e);
        }
        return 1;
    }
}
