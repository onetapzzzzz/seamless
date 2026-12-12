#import <AppKit/AppKit.h>
#import <CoreImage/CoreImage.h>
#import <Carbon/Carbon.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <ImageIO/ImageIO.h>
#include "mouse_geometry.h"
#include "stream_events.h"
#include <dlfcn.h>

// Map physical macOS key codes to the protocol's Windows virtual-key identifiers.
static const uint8_t keys[128] = {
    [0] = 'A',   [1] = 'S',   [2] = 'D',  [3] = 'F',  [4] = 'H',   [5] = 'G',   [6] = 'Z',
    [7] = 'X',   [8] = 'C',   [9] = 'V',  [11] = 'B', [12] = 'Q',  [13] = 'W',  [14] = 'E',
    [15] = 'R',  [16] = 'Y',  [17] = 'T', [18] = '1', [19] = '2',  [20] = '3',  [21] = '4',
    [22] = '6',  [23] = '5',  [24] = 187, [25] = '9', [26] = '7',  [27] = 189,  [28] = '8',
    [29] = '0',  [30] = 221,  [31] = 'O', [32] = 'U', [33] = 219,  [34] = 'I',  [35] = 'P',
    [36] = 13,   [37] = 'L',  [38] = 'J', [39] = 222, [40] = 'K',  [41] = 186,  [42] = 220,
    [43] = 188,  [44] = 191,  [45] = 'N', [46] = 'M', [47] = 190,  [48] = 9,    [49] = 32,
    [50] = 192,  [51] = 8,    [53] = 27,  [55] = 91,  [54] = 92,   [56] = 160,  [60] = 161,
    [58] = 164,  [61] = 165,  [59] = 162, [62] = 163, [122] = 112, [120] = 113, [99] = 114,
    [118] = 115, [96] = 116,  [97] = 117, [98] = 118, [100] = 119, [101] = 120, [109] = 121,
    [103] = 122, [111] = 123, [115] = 36, [116] = 33, [117] = 46,  [119] = 35,  [121] = 34,
    [123] = 37,  [124] = 39,  [125] = 40, [126] = 38};
static NSDictionary *windowInfo(CGWindowID wid, pid_t pid, CGPoint *hit) {
    CGWindowListOption options =
        wid ? kCGWindowListOptionIncludingWindow
            : kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements;
    NSArray *windows = CFBridgingRelease(CGWindowListCopyWindowInfo(options, wid));
    for (NSDictionary *w in windows) {
        if ([w[(id)kCGWindowLayer] intValue] != 0)
            continue;
        pid_t owner = [w[(id)kCGWindowOwnerPID] intValue];
        if (owner == getpid() || (pid && pid != owner))
            continue;
        CGRect r;
        if (!CGRectMakeWithDictionaryRepresentation(
                (__bridge CFDictionaryRef)w[(id)kCGWindowBounds], &r))
            continue;
        if (!hit || CGRectContainsPoint(r, *hit))
            return w;
    }
    return nil;
}
static CGRect bounds(NSDictionary *w) {
    CGRect r = CGRectZero;
    if (w)
        CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)w[(id)kCGWindowBounds],
                                               &r);
    return r;
}
static OSStatus shareHotkey(EventHandlerCallRef handler, EventRef event, void *user) {
    if (seamless_stop_stream())
        return noErr;
    pid_t pid = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    NSDictionary *w = windowInfo(0, pid, NULL);
    if (w)
        seamless_share_window([w[(id)kCGWindowNumber] unsignedIntValue], pid);
    return noErr;
}
void stream_watch(void) {
    EventTypeSpec event = {kEventClassKeyboard, kEventHotKeyPressed};
    EventHotKeyID hotkeyID = {'SMLS', 1};
    static EventHotKeyRef key;
    InstallApplicationEventHandler(shareHotkey, 1, &event, NULL, NULL);
    RegisterEventHotKey(kVK_F10, optionKey | shiftKey, hotkeyID, GetApplicationEventTarget(), 0,
                        &key);
    static BOOL pressed;
    static CGRect initial;
    static pid_t pid;
    static CGWindowID candidate;
    static int edge;
    NSTimer *timer = [NSTimer
        timerWithTimeInterval:.045
                      repeats:YES
                        block:^(NSTimer *t) {
                          BOOL down = CGEventSourceButtonState(
                              kCGEventSourceStateCombinedSessionState, kCGMouseButtonLeft);
                          if (!down && !pressed)
                              return;
                          CGEventRef pos = CGEventCreate(NULL);
                          if (!pos)
                              return;
                          CGPoint p = CGEventGetLocation(pos);
                          CFRelease(pos);
                          if (down && !pressed) {
                              edge = seamless_mouse_preference();
                              if (!edge) {
                                  pressed = down;
                                  candidate = 0;
                                  return;
                              }
                              NSDictionary *w = windowInfo(0, 0, &p);
                              initial = bounds(w);
                              pid = [w[(id)kCGWindowOwnerPID] intValue];
                              candidate = [w[(id)kCGWindowNumber] unsignedIntValue];
                          }
                          if (candidate) {
                              int w, h;
                              mouse_dimensions(&w, &h);
                              if (edge && edge_distance(edge, p.x, p.y, w, h) <= 8) {
                                  CGRect current = bounds(windowInfo(candidate, pid, NULL));
                                  if (!CGRectIsEmpty(current) &&
                                      CGSizeEqualToSize(initial.size, current.size) &&
                                      hypot(current.origin.x - initial.origin.x,
                                            current.origin.y - initial.origin.y) > 8) {
                                      seamless_share_window(candidate, pid);
                                      candidate = 0;
                                  }
                              }
                          }
                          pressed = down;
                          if (!down)
                              candidate = 0;
                        }];
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
}

@interface StreamSource : NSObject <SCStreamOutput, SCStreamDelegate>
@property SCStream *stream;
@property NSData *frame;
@property BOOL ended;
@property pid_t pid;
@property CGWindowID wid;
@property unsigned buttons;
@property CGEventFlags flags;
@end
@implementation StreamSource
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    @synchronized(self) {
        self.ended = YES;
    }
}
- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sample
                   ofType:(SCStreamOutputType)type {
    @autoreleasepool {
        CVImageBufferRef buf = CMSampleBufferGetImageBuffer(sample);
        if (!buf || !CMSampleBufferIsValid(sample))
            return;
        CIImage *image = [CIImage imageWithCVPixelBuffer:buf];
        static CIContext *context;
        static dispatch_once_t once;
        dispatch_once(&once, ^{
          context = [CIContext contextWithOptions:@{kCIContextCacheIntermediates : @NO}];
        });
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        NSData *jpeg = [context
            JPEGRepresentationOfImage:image
                           colorSpace:space
                              options:@{(id)kCGImageDestinationLossyCompressionQuality : @.72}];
        CGColorSpaceRelease(space);
        if (jpeg.length)
            @synchronized(self) {
                self.frame = jpeg;
            }
    }
}
@end
void *stream_source(uint64_t wid, uint32_t pid) {
    @autoreleasepool {
        if (@available(macOS 13.0, *)) {
            if (!CGPreflightScreenCaptureAccess() && !CGRequestScreenCaptureAccess())
                return NULL;
            dispatch_semaphore_t ready = dispatch_semaphore_create(0);
            __block SCWindow *chosen = nil;
            [SCShareableContent
                getShareableContentExcludingDesktopWindows:YES
                                       onScreenWindowsOnly:NO
                                         completionHandler:^(SCShareableContent *content,
                                                             NSError *error) {
                                           for (SCWindow *w in content.windows)
                                               if (w.windowID == wid &&
                                                   w.owningApplication.processID == pid) {
                                                   chosen = w;
                                                   break;
                                               }
                                           dispatch_semaphore_signal(ready);
                                         }];
            if (dispatch_semaphore_wait(ready,
                                        dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) ||
                !chosen)
                return NULL;
            StreamSource *s = [StreamSource new];
            s.pid = pid;
            s.wid = (CGWindowID)wid;
            SCStreamConfiguration *cfg = [SCStreamConfiguration new];
            double scale =
                fmin(1, 1280. / fmax(1, fmax(chosen.frame.size.width, chosen.frame.size.height)));
            cfg.width = MAX(2, round(chosen.frame.size.width * scale));
            cfg.height = MAX(2, round(chosen.frame.size.height * scale));
            cfg.showsCursor = NO;
            cfg.queueDepth = 3;
            cfg.minimumFrameInterval = CMTimeMake(1, 25);
            if (@available(macOS 14.0, *))
                cfg.ignoreShadowsSingleWindow = YES;
            SCContentFilter *filter =
                [[SCContentFilter alloc] initWithDesktopIndependentWindow:chosen];
            s.stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:s];
            if (![s.stream addStreamOutput:s
                                      type:SCStreamOutputTypeScreen
                        sampleHandlerQueue:dispatch_queue_create("seamless.video",
                                                                 DISPATCH_QUEUE_SERIAL)
                                     error:nil])
                return NULL;
            __block NSError *failure = nil;
            [s.stream startCaptureWithCompletionHandler:^(NSError *err) {
              failure = err;
              dispatch_semaphore_signal(ready);
            }];
            if (dispatch_semaphore_wait(ready,
                                        dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) ||
                failure) {
                [s.stream stopCaptureWithCompletionHandler:nil];
                return NULL;
            }
            return (__bridge_retained void *)s;
        }
        return NULL;
    }
}
int stream_frame(void *raw, uint8_t *jpeg, int cap) {
    @autoreleasepool {
        StreamSource *s = (__bridge StreamSource *)raw;
        if (!windowInfo(s.wid, s.pid, NULL))
            return -1;
        @synchronized(s) {
            if (s.ended)
                return -1;
            NSData *frame = s.frame;
            s.frame = nil;
            if (frame.length > (NSUInteger)cap)
                return 0;
            if (frame.length)
                memcpy(jpeg, frame.bytes, frame.length);
            return (int)frame.length;
        }
    }
}
static CGEventFlags modifier(int vk) {
    if (vk == 160 || vk == 161)
        return kCGEventFlagMaskShift;
    if (vk == 162 || vk == 163)
        return kCGEventFlagMaskControl;
    if (vk == 164 || vk == 165)
        return kCGEventFlagMaskAlternate;
    if (vk == 91 || vk == 92)
        return kCGEventFlagMaskCommand;
    return 0;
}
void stream_control(void *raw, const StreamInput *e) {
    @autoreleasepool {
        StreamSource *s = (__bridge StreamSource *)raw;
        CGRect r = bounds(windowInfo(s.wid, s.pid, NULL));
        if (CGRectIsEmpty(r))
            return;
        CGPoint pt = CGPointMake(r.origin.x + (r.size.width - 1) * e->x / 65535.,
                                 r.origin.y + (r.size.height - 1) * e->y / 65535.);
        CGEventRef event = NULL;
        if (e->kind == 7) {
            s.flags = 0;
            s.buttons = 0;
            return;
        }
        if (e->kind >= 5) {
            if (!e->value)
                return;
            // Deliver keyboard events only while the shared window owns keyboard focus.
            NSArray *front = CFBridgingRelease(CGWindowListCopyWindowInfo(
                kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, 0));
            for (NSDictionary *w in front)
                if ([w[(id)kCGWindowLayer] intValue] == 0 &&
                    [w[(id)kCGWindowOwnerPID] intValue] == s.pid) {
                    if ([w[(id)kCGWindowNumber] unsignedIntValue] != s.wid)
                        return;
                    break;
                }
            for (int i = 0; i < 128; i++)
                if (keys[i] == e->value) {
                    CGEventFlags flag = modifier(e->value);
                    s.flags = e->kind == 5 ? s.flags | flag : s.flags & ~flag;
                    event = CGEventCreateKeyboardEvent(NULL, i, e->kind == 5);
                    break;
                }
        } else if (e->kind == 4) {
            event =
                CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitLine, 1, (int16_t)e->value);
            if (event)
                CGEventSetLocation(event, pt);
        } else {
            int b = e->value;
            if (e->kind == 1)
                b = (s.buttons & 1) ? 0 : (s.buttons & 2) ? 1 : 2;
            if (b > 2)
                return;
            const CGEventType dn[] = {kCGEventLeftMouseDown, kCGEventRightMouseDown,
                                      kCGEventOtherMouseDown};
            const CGEventType up[] = {kCGEventLeftMouseUp, kCGEventRightMouseUp,
                                      kCGEventOtherMouseUp};
            const CGEventType drag[] = {kCGEventLeftMouseDragged, kCGEventRightMouseDragged,
                                        kCGEventOtherMouseDragged};
            CGEventType type = e->kind == 1   ? (s.buttons ? drag[b] : kCGEventMouseMoved)
                               : e->kind == 2 ? dn[b]
                                              : up[b];
            if (e->kind == 2)
                s.buttons |= 1u << b;
            else if (e->kind == 3)
                s.buttons &= ~(1u << b);
            NSPoint local = NSMakePoint(pt.x - r.origin.x, NSHeight(r) - (pt.y - r.origin.y));
            NSEvent *addressed = [NSEvent mouseEventWithType:(NSEventType)type
                                                    location:local
                                               modifierFlags:(NSEventModifierFlags)s.flags
                                                   timestamp:NSProcessInfo.processInfo.systemUptime
                                                windowNumber:s.wid
                                                     context:nil
                                                 eventNumber:0
                                                  clickCount:e->kind == 1 ? 0 : 1
                                                    pressure:e->kind == 2 ? 1 : 0];
            if (addressed.CGEvent)
                event = CGEventCreateCopy(addressed.CGEvent);
            if (event) {
                CGEventSetLocation(event, pt);
                CGEventSetIntegerValueField(event, kCGMouseEventButtonNumber, b);
            }
            if (event) {
                CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointer, s.wid);
                CGEventSetIntegerValueField(
                    event, kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent, s.wid);
                if (e->kind != 1)
                    CGEventSetIntegerValueField(event, kCGMouseEventClickState, 1);
            }
        }
        if (event) {
            CGEventSetFlags(event, s.flags);
            if (e->kind <= 4) {
                // Process-targeted events carry both display and window-local points.
                // CoreGraphics exposes this optional SPI on current macOS releases.
                typedef void (*WindowLocation)(CGEventRef, CGPoint);
                static WindowLocation setLocal;
                static dispatch_once_t once;
                dispatch_once(&once, ^{
                  setLocal = (WindowLocation)dlsym(RTLD_DEFAULT, "CGEventSetWindowLocation");
                });
                if (setLocal)
                    setLocal(event, CGPointMake(pt.x - r.origin.x, pt.y - r.origin.y));
                CGEventSetIntegerValueField(event, kCGMouseEventWindowUnderMousePointer, s.wid);
                CGEventSetIntegerValueField(
                    event, kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent, s.wid);
            }
            CGEventPostToPid(s.pid, event);
            CFRelease(event);
        }
    }
}
void stream_source_close(void *raw) {
    @autoreleasepool {
        StreamSource *s = CFBridgingRelease(raw);
        [s.stream stopCaptureWithCompletionHandler:nil];
        [s.stream removeStreamOutput:s type:SCStreamOutputTypeScreen error:nil];
        s.stream = nil;
    }
}
@interface StreamView : NSView <NSWindowDelegate> {
  @public
    StreamEvents queue;
}
@property NSImage *image;
@property BOOL closed;
@property NSWindow *host;
@end
@implementation StreamView
- (BOOL)isFlipped {
    return YES;
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (NSRect)picture {
    NSSize size = self.image.size;
    if (size.width <= 0 || size.height <= 0)
        return NSZeroRect;
    NSRect b = self.bounds;
    double z = fmin(b.size.width / size.width, b.size.height / size.height);
    return NSMakeRect((b.size.width - z * size.width) / 2, (b.size.height - z * size.height) / 2,
                      z * size.width, z * size.height);
}
- (void)drawRect:(NSRect)dirty {
    [NSColor.blackColor setFill];
    NSRectFill(self.bounds);
    [self.image drawInRect:self.picture
                  fromRect:NSZeroRect
                 operation:NSCompositingOperationSourceOver
                  fraction:1
            respectFlipped:YES
                     hints:nil];
}
- (void)windowWillClose:(NSNotification *)n {
    self.closed = YES;
}
- (void)windowDidResignKey:(NSNotification *)n {
    stream_push(&queue, (StreamInput){7});
}
- (void)mouse:(NSEvent *)e kind:(int)kind {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    NSRect r = self.picture;
    if (NSIsEmptyRect(r) || (!NSPointInRect(p, r) && kind != 3))
        return;
    int x = fmin(65535, fmax(0, (p.x - r.origin.x) * 65535 / r.size.width));
    int y = fmin(65535, fmax(0, (p.y - r.origin.y) * 65535 / r.size.height));
    int value = kind == 4
                    ? (int)copysign(fmin(8, fmax(1, fabs(e.scrollingDeltaY))), e.scrollingDeltaY)
                    : e.buttonNumber;
    stream_push(&queue, (StreamInput){kind, x, y, value});
}
- (void)mouseMoved:(NSEvent *)e {
    [self mouse:e kind:1];
}
- (void)mouseDragged:(NSEvent *)e {
    [self mouse:e kind:1];
}
- (void)rightMouseDragged:(NSEvent *)e {
    [self mouse:e kind:1];
}
- (void)mouseDown:(NSEvent *)e {
    [self mouse:e kind:2];
}
- (void)rightMouseDown:(NSEvent *)e {
    [self mouse:e kind:2];
}
- (void)otherMouseDown:(NSEvent *)e {
    [self mouse:e kind:2];
}
- (void)mouseUp:(NSEvent *)e {
    [self mouse:e kind:3];
}
- (void)rightMouseUp:(NSEvent *)e {
    [self mouse:e kind:3];
}
- (void)otherMouseUp:(NSEvent *)e {
    [self mouse:e kind:3];
}
- (void)scrollWheel:(NSEvent *)e {
    if (e.scrollingDeltaY)
        [self mouse:e kind:4];
}
- (void)keyDown:(NSEvent *)e {
    if (e.keyCode < 128 && keys[e.keyCode])
        stream_push(&queue, (StreamInput){5, 0, 0, keys[e.keyCode]});
}
- (void)keyUp:(NSEvent *)e {
    if (e.keyCode < 128 && keys[e.keyCode])
        stream_push(&queue, (StreamInput){6, 0, 0, keys[e.keyCode]});
}
- (void)flagsChanged:(NSEvent *)e {
    if (e.keyCode < 128 && modifier(keys[e.keyCode]))
        stream_push(&queue, (StreamInput){(e.modifierFlags & modifier(keys[e.keyCode])) ? 5 : 6, 0,
                                          0, keys[e.keyCode]});
}
@end
void *stream_view(void) {
    __block void *result = NULL;
    dispatch_sync(dispatch_get_main_queue(), ^{
      NSWindow *w = [[NSWindow alloc]
          initWithContentRect:NSMakeRect(0, 0, 900, 570)
                    styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                      backing:NSBackingStoreBuffered
                        defer:NO];
      StreamView *v = [[StreamView alloc] initWithFrame:w.contentView.bounds];
      v.host = w;
      w.delegate = v;
      w.contentView = v;
      w.releasedWhenClosed = NO;
      w.acceptsMouseMovedEvents = YES;
      w.title = @"Seamless · Окно с соседнего компьютера";
      [w center];
      [w makeFirstResponder:v];
      [w makeKeyAndOrderFront:nil];
      [NSApp activateIgnoringOtherApps:YES];
      result = (__bridge_retained void *)v;
    });
    return result;
}
int stream_present(void *raw, const uint8_t *jpeg, int n, StreamInput *events, int cap) {
    @autoreleasepool {
        StreamView *v = (__bridge StreamView *)raw;
        NSImage *image = nil;
        if (n) {
            NSData *data = [NSData dataWithBytes:jpeg length:n];
            CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
            if (!src)
                return -1;
            NSDictionary *props =
                CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, 0, NULL));
            if ([props[(id)kCGImagePropertyPixelWidth] intValue] > 4096 ||
                [props[(id)kCGImagePropertyPixelHeight] intValue] > 4096) {
                CFRelease(src);
                return -1;
            }
            CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
            CFRelease(src);
            if (!img)
                return -1;
            image = [[NSImage alloc] initWithCGImage:img size:NSZeroSize];
            CGImageRelease(img);
        }
        __block int count = 0;
        dispatch_sync(dispatch_get_main_queue(), ^{
          if (v.closed) {
              count = -1;
              return;
          }
          if (image) {
              v.image = image;
              [v setNeedsDisplay:YES];
          }
          count = stream_drain(&v->queue, events, cap);
        });
        return count;
    }
}
void stream_view_close(void *raw) {
    dispatch_sync(dispatch_get_main_queue(), ^{
      StreamView *v = CFBridgingRelease(raw);
      [v.host close];
      v.host = nil;
    });
}
