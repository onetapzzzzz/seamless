#include "mouse_geometry.h"
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include <stdatomic.h>
#import "paint_mac.h"
#include "MagneticMorphRenderer.h"

static int portalEdge;
static NSPanel *portal;
static atomic_int wanted;

static Magnet spring;
static MorphPlacement placement;
static NSPoint iconOffset;
static NSSize sourceSize;
unsigned drag_icon_tint(const char *path) {
    seamless_set_icon(NULL);
    NSImage *icon = [NSWorkspace.sharedWorkspace iconForFile:@(path)];
    NSRect rect = NSMakeRect(0, 0, 32, 32);
    CGImageRef image = [icon CGImageForProposedRect:&rect context:nil hints:nil];
    if (!image)
        return SEAM_DEFAULT_COLOR;
    uint8_t pixels[32 * 32 * 4] = {0};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        pixels, 32, 32, 8, 128, space, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(space);
    if (!ctx)
        return SEAM_DEFAULT_COLOR;
    CGContextDrawImage(ctx, CGRectMake(0, 0, 32, 32), image);
    CGContextRelease(ctx);
    seamless_set_icon(pixels);
    return icon_tint(pixels, 1024, 0);
}
void drag_set_tint(unsigned rgb) {
    dispatch_async(dispatch_get_main_queue(), ^{
      ui_drag_tint(rgb);
    });
}
@interface SeamEdgeView : NSView <NSDraggingDestination>
@property BOOL offered;
@property(copy) NSArray<NSURL *> *files;
@property unsigned tint;
@end
@implementation SeamEdgeView
- (BOOL)tryOffer:(id<NSDraggingInfo>)sender {
    if (self.offered)
        return YES;
    NSArray<NSURL *> *urls = self.files;
    if (!urls.count || urls.count > 64)
        return NO;
    const char *paths[64];
    for (NSUInteger i = 0; i < urls.count; i++)
        paths[i] = urls[i].fileSystemRepresentation;
    NSPoint pos = [self.window convertPointToScreen:sender.draggingLocation];
    int w, h;
    mouse_dimensions(&w, &h);
    int along = edge_fraction(portalEdge, (int)pos.x, h - 1 - (int)pos.y, w, h);
    int distance = edge_distance(portalEdge, pos.x, h - 1 - pos.y, w, h);
    if (distance > 11) {
        drag_badge(pos.x, h - 1 - pos.y, 4);
        return NO;
    }
    self.offered =
        seamless_drag_offer(paths, urls.count, MAX(0, MIN(65535, along)), self.tint, (int)MAX(sourceSize.width,sourceSize.height)) != 0;
    if (self.offered) {
        drag_badge_name(urls.firstObject.lastPathComponent.UTF8String);
        drag_badge((int)pos.x, h - 1 - (int)pos.y, 3);
    }
    return self.offered;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    self.offered = NO;
    self.files = [sender.draggingPasteboard
        readObjectsForClasses:@[ NSURL.class ]
                      options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    if (self.files.count) {
        iconOffset = NSZeroPoint;
        sourceSize = NSMakeSize(32,32);
        NSPoint pointer = [self convertPoint:sender.draggingLocation fromView:nil];
        [sender enumerateDraggingItemsWithOptions:0 forView:self classes:@[NSURL.class]
            searchOptions:@{} usingBlock:^(NSDraggingItem *item, NSInteger index, BOOL *stop) {
                for (NSDraggingImageComponent *part in item.imageComponents) {
                    if ([part.key isEqual:NSDraggingImageComponentIconKey]) {
                        NSRect frame = NSOffsetRect(part.frame, item.draggingFrame.origin.x,
                                                    item.draggingFrame.origin.y);
                        iconOffset = NSMakePoint(NSMidX(frame)-pointer.x, pointer.y-NSMidY(frame));
                        sourceSize = frame.size;
                        break;
                    }
                }
                *stop = YES;
            }];
        self.tint = drag_icon_tint(self.files.firstObject.fileSystemRepresentation);
        drag_set_tint(self.tint);
        drag_badge_name(self.files.firstObject.lastPathComponent.UTF8String);
    }
    [self tryOffer:sender];
    return self.files.count && self.files.count <= 64 ? NSDragOperationCopy : NSDragOperationNone;
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
    [self tryOffer:sender];
    return self.files.count && self.files.count <= 64 ? NSDragOperationCopy : NSDragOperationNone;
}
- (BOOL)wantsPeriodicDraggingUpdates { return YES; }
- (void)endOffer {
    if (!self.offered && self.files.count)
        drag_badge(0, 0, 0);
    self.files = nil;
    self.offered = NO;
    if (!atomic_load(&wanted))
        [self.window orderOut:nil];
}
- (void)draggingExited:(id<NSDraggingInfo>)sender {
    [self endOffer];
}
- (void)draggingEnded:(id<NSDraggingInfo>)sender {
    [self endOffer];
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    [self endOffer];
    return NO;
}
@end

void drag_portal(int edge, int visible) {
    int side = visible ? edge : 0;
    if (atomic_exchange(&wanted, side) == side)
        return;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (atomic_load(&wanted) != side)
          return;
      if (!side) {
          // Keep the drop target under the native drag until it consumes mouse-up.
          if (![(SeamEdgeView *)portal.contentView offered])
              [portal orderOut:nil];
          return;
      }
      int w, h;
      mouse_dimensions(&w, &h);
      NSRect rect = NSMakeRect(0, 0, w, h);
      if (side <= EDGE_RIGHT) {
          rect.size.width = 60;
          if (side == EDGE_RIGHT)
              rect.origin.x = w - 60;
      } else {
          rect.size.height = 60;
          if (side == EDGE_TOP)
              rect.origin.y = h - 60;
      }
      if (!portal) {
          portal = [[NSPanel alloc]
              initWithContentRect:rect
                        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                          backing:NSBackingStoreBuffered
                            defer:NO];
          portal.hidesOnDeactivate = NO;
          portal.releasedWhenClosed = NO;
          portal.hasShadow = NO;
          portal.opaque = NO;
          // WindowServer excludes fully clear pixels from drag hit testing.
          portal.backgroundColor = [NSColor colorWithWhite:0 alpha:1.0/255.0];
          portal.level = NSStatusWindowLevel + 1;
          portal.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                      NSWindowCollectionBehaviorFullScreenAuxiliary;
          SeamEdgeView *v = [[SeamEdgeView alloc]
              initWithFrame:NSMakeRect(0, 0, rect.size.width, rect.size.height)];
          [v registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
          portal.contentView = v;
      }
      portalEdge = side;
      [portal setFrame:rect display:YES];
      [portal orderFrontRegardless];
    });
}

static id attribute(AXUIElementRef element, CFStringRef key) {
    CFTypeRef value = NULL;
    if (AXUIElementCopyAttributeValue(element, key, &value) != kAXErrorSuccess)
        return nil;
    return CFBridgingRelease(value);
}
static NSURL *directory(id value) {
    NSURL *url = [value isKindOfClass:NSURL.class]      ? value
                 : [value isKindOfClass:NSString.class] ? [NSURL URLWithString:value]
                                                        : nil;
    if (!url.isFileURL)
        return nil;
    BOOL folder = NO;
    return [[NSFileManager defaultManager] fileExistsAtPath:url.path isDirectory:&folder] && folder
               ? url
               : nil;
}
static BOOL desktopAt(CGPoint p) {
    NSArray *stack = CFBridgingRelease(
        CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    for (NSDictionary *item in stack) {
        if ([item[(id)kCGWindowOwnerPID] intValue] == NSProcessInfo.processInfo.processIdentifier &&
            [item[(id)kCGWindowLayer] intValue] > 0)
            continue;
        CGRect bounds;
        if (!CGRectMakeWithDictionaryRepresentation(
                (__bridge CFDictionaryRef)item[(id)kCGWindowBounds], &bounds) ||
            !CGRectContainsPoint(bounds, p))
            continue;
        if ([item[(id)kCGWindowAlpha] doubleValue] <= 0)
            continue;
        int layer = [item[(id)kCGWindowLayer] intValue];
        if (layer >= 0)
            return NO;
        return layer == CGWindowLevelForKey(kCGDesktopIconWindowLevelKey) ||
               layer == CGWindowLevelForKey(kCGDesktopWindowLevelKey);
    }
    return NO;
}
int drop_directory(int x, int y, char *out, size_t cap) {
    @autoreleasepool {
        AXUIElementRef sys = AXUIElementCreateSystemWide(), hit = NULL;
        AXUIElementCopyElementAtPosition(sys, x, y, &hit);
        CFRelease(sys);
        NSURL *dest = nil;
        BOOL blocked = NO, content = NO;
        if (hit) {
            pid_t pid = 0;
            AXUIElementGetPid(hit, &pid);
            NSRunningApplication *app =
                [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
            if ([app.bundleIdentifier isEqualToString:@"com.apple.finder"]) {
                id node = CFBridgingRelease(hit);
                hit = NULL;
                for (int i = 0; node && i < 32; i++) {
                    AXUIElementRef el = (__bridge AXUIElementRef)node;
                    NSString *role = attribute(el, kAXRoleAttribute);
                    if ([role isEqual:@"AXToolbar"] || [role isEqual:@"AXMenuBar"] ||
                        [role isEqual:@"AXButton"]) {
                        blocked = YES;
                        break;
                    }
                    if ([@[ @"AXScrollArea", @"AXBrowser", @"AXList", @"AXOutline", @"AXGroup" ]
                            containsObject:role])
                        content = YES;
                    id url = attribute(el, kAXURLAttribute);
                    if (url) {
                        dest = directory(url);
                        blocked = !dest;
                        break;
                    }
                    if ([role isEqual:@"AXWindow"]) {
                        if (content)
                            dest = directory(attribute(el, kAXDocumentAttribute));
                        break;
                    }
                    node = attribute(el, kAXParentAttribute);
                }
            }
            if (hit)
                CFRelease(hit);
        }
        if (!dest && !blocked && desktopAt(CGPointMake(x, y)))
            dest = [NSFileManager.defaultManager URLsForDirectory:NSDesktopDirectory
                                                        inDomains:NSUserDomainMask]
                       .firstObject;
        const char *path = dest.fileSystemRepresentation;
        if (!path || strlen(path) >= cap)
            return 0;
        strcpy(out, path);
        return 1;
    }
}

static NSString *badgeName;
static double badgeStart;
static int badgeMode;
static int badgeEdge;
static NSPanel *badge;
static NSTimer *badgeTimer;
@interface FileBadge : NSView
@end
@implementation FileBadge
- (BOOL)isFlipped {
    return YES;
}
- (void)drawRect:(NSRect)dirty {
    BOOL reduced = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    magnet_step(&spring, NSProcessInfo.processInfo.systemUptime);
    desktop_handoff(macCanvas(), badgeMode, badgeEdge, NSProcessInfo.processInfo.systemUptime-badgeStart,
                    reduced, &spring, placement);
}
@end
void drag_badge_name(const char *name) {
    NSString *v = @(name);
    dispatch_async(dispatch_get_main_queue(), ^{
      badgeName = v;
      [badge.contentView setNeedsDisplay:YES];
    });
}
void drag_badge(int x, int y, int visible) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (!visible) {
          if (badgeMode == 1 || badgeMode == 4) {
              [badge orderOut:nil];
              [badgeTimer invalidate];
              badgeTimer = nil;
          }
          return;
      }
      if (!badge) {
          badge = [[NSPanel alloc]
              initWithContentRect:NSMakeRect(0, 0, 240, 102)
                        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                          backing:NSBackingStoreBuffered
                            defer:NO];
          badge.ignoresMouseEvents = YES;
          badge.hidesOnDeactivate = NO;
          badge.opaque = NO;
          badge.hasShadow = NO;
          badge.backgroundColor = NSColor.clearColor;
          badge.level = NSStatusWindowLevel + 2;
          badge.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                     NSWindowCollectionBehaviorFullScreenAuxiliary;
          badge.contentView = [[FileBadge alloc] initWithFrame:badge.contentView.bounds];
      }
      BOOL begin = !badge.visible || badgeMode != visible;
      int previous = badgeMode;
      badgeMode = visible;
      if (begin) {
          int side = 0, along = 0;
          int mode = seamless_mouse_state(&side, &along);
          badgeEdge = (visible == 3 || visible == 4) ? portalEdge
                      : mode == POINTER_RECEIVING    ? (side % 2 ? side + 1 : side - 1)
                                                     : side;
      }
      int w, h;
      mouse_dimensions(&w, &h);
      BOOL source = visible == 3 || visible == 4;
      double ix = x + (source ? iconOffset.x : 0), iy = y + (source ? iconOffset.y : 0);
      double distance = badgeEdge == 1 ? ix : badgeEdge == 2 ? w-ix : badgeEdge == 3 ? iy : h-iy;
      double left = MAX(0, MIN(w-240, ix-120)), top = MAX(0, MIN(h-102, iy-51));
      placement = (MorphPlacement){ix-left, iy-top, distance,
          source ? MAX(1,(badgeEdge<=2 ? sourceSize.width : sourceSize.height)/2) : 16};
      magnet_sample(&spring, distance, badgeEdge <= 2 ? iy : ix, NSProcessInfo.processInfo.systemUptime,
                    visible, begin && !(previous == 4 && visible == 3));
      [badge setFrameOrigin:NSMakePoint(left, h-102-top)];
      if (begin || !badgeTimer) {
          if (begin) badgeStart = NSProcessInfo.processInfo.systemUptime;
          [badge orderFrontRegardless];
          [badgeTimer invalidate];
          NSInteger fps = 60;
          if (@available(macOS 12.0, *))
              fps = MAX(60, MIN(120, badge.screen.maximumFramesPerSecond));
          badgeTimer =
              [NSTimer timerWithTimeInterval:1. / fps
                                     repeats:YES
                                       block:^(NSTimer *timer) {
                                         [badge.contentView setNeedsDisplay:YES];
                                         if (NSProcessInfo.processInfo.systemUptime -
                                                 fmax(badgeStart, (badgeMode == 1 || badgeMode == 4)
                                                                      ? spring.lastSample
                                                                      : 0) >
                                             (badgeMode == 2   ? .28
                                              : badgeMode == 3 ? .49
                                                               : .41)) {
                                             [timer invalidate];
                                             badgeTimer = nil;
                                             if (badgeMode != 1 && badgeMode != 4) {
                                                 badgeMode = 0;
                                                 [badge orderOut:nil];
                                             }
                                         }
                                       }];
          [[NSRunLoop mainRunLoop] addTimer:badgeTimer forMode:NSRunLoopCommonModes];
      }
    });
}
