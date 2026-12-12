#include "window_stream.h"
#import "client.h"
#import "mouse.h"
#import "paint_mac.h"
#import <QuartzCore/QuartzCore.h>

static NSWindow *window;
static NSTextField *statusLabel, *neighbor, *heading;
static NSView *surface;
static Gesture gesture;
void ui_drag_tint(unsigned tint) {
    gesture.tint = tint;
    gesture.hasTint = 1;
}
static BOOL online, sourceMac = YES, windowDrag;
static NSTimer *clockTimer;
static double now(void) { return NSProcessInfo.processInfo.systemUptime; }
static BOOL motion(void) {
    return !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}
static void animate(void) {
    [surface setNeedsDisplay:YES];
    if (clockTimer)
        return;
    clockTimer = [NSTimer
        timerWithTimeInterval:1. / 60
                      repeats:YES
                        block:^(NSTimer *timer) {
                          double age = now() - gesture.start;
                          if (windowDrag && gesture.tracking && age > .15 &&
                              gesture.phase == VIS_LIFT)
                              phase(&gesture, VIS_EDGE, NULL, now());
                          else if (windowDrag && gesture.tracking && age > .19 &&
                                   gesture.phase == VIS_EDGE)
                              phase(&gesture, VIS_PULL, NULL, now());
                          else if (age > .34 && gesture.phase == VIS_PULL)
                              phase(&gesture, VIS_HOVER, NULL, now());
                          [surface setNeedsDisplayInRect:NSMakeRect(12, 74, 636, 145)];
                          if (((now() - gesture.start > .48 &&
                                !(gesture.phase == VIS_WAIT && now() - gesture.pickup < .85)) ||
                               gesture.phase == VIS_IDLE) &&
                              !(windowDrag && gesture.tracking && gesture.phase <= VIS_PULL)) {
                              [timer invalidate];
                              clockTimer = nil;
                          }
                        }];
    [[NSRunLoop mainRunLoop] addTimer:clockTimer forMode:NSRunLoopCommonModes];
}
void ui_gesture(int p, const char *name, int mac) {
    NSString *file = name ? @(name) : nil;
    dispatch_async(dispatch_get_main_queue(), ^{
      sourceMac = mac;
      phase(&gesture, p, file.UTF8String, now());
      if (p == VIS_WAIT)
          heading.stringValue = @"Передача файла";
      if (p == VIS_DONE || p == VIS_CANCEL)
          heading.stringValue = @"Перетащите файл";
      animate();
    });
}
static void fade(NSView *v) {
    if (!motion())
        return;
    v.alphaValue = .52;
    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext *ctx) {
          ctx.duration = .18;
          v.animator.alphaValue = 1;
        }
        completionHandler:nil];
}
void ui_status(const char *text) {
    NSString *s = @(text);
    dispatch_async(dispatch_get_main_queue(), ^{
      statusLabel.stringValue = s;
      statusLabel.toolTip = s;
      fade(statusLabel);
    });
}
void ui_transfer(const char *text, int percent) {
    NSString *message = text ? @(text) : nil;
    dispatch_async(dispatch_get_main_queue(), ^{
        static NSPanel *panel;
        static NSProgressIndicator *bar;
        static NSTextField *caption;
        if (!message) {
            [bar stopAnimation:nil];
            [panel orderOut:nil];
            return;
        }
        if (!panel) {
            panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,320,78)
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                backing:NSBackingStoreBuffered defer:NO];
            panel.level = NSFloatingWindowLevel;
            panel.ignoresMouseEvents = YES;
            panel.hidesOnDeactivate = NO;
            panel.opaque = NO;
            panel.backgroundColor = NSColor.clearColor;
            NSView *v = panel.contentView;
            v.wantsLayer = YES;
            v.layer.cornerRadius = 12;
            v.layer.backgroundColor = scColor(0xffeff4ff).CGColor;
            caption = [NSTextField labelWithString:@""];
            caption.frame = NSMakeRect(16, 29, 288, 37);
            caption.maximumNumberOfLines = 2;
            caption.lineBreakMode = NSLineBreakByTruncatingMiddle;
            caption.textColor = scColor(0xff172332);
            [v addSubview:caption];
            bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(16,12,288,12)];
            bar.style = NSProgressIndicatorStyleBar;
            bar.maxValue = 100;
            [v addSubview:bar];
        }
        caption.stringValue = message;
        if (bar.indeterminate != (percent < 0))
            bar.indeterminate = percent < 0;
        if (percent < 0) [bar startAnimation:nil];
        else bar.doubleValue = percent;
        if (!panel.visible) {
            NSRect screen = NSScreen.mainScreen.visibleFrame;
            [panel setFrameOrigin:NSMakePoint(NSMaxX(screen)-336,NSMinY(screen)+16)];
            [panel orderFrontRegardless];
        }
    });
}
void ui_neighbor(const char *text, int active) {
    NSString *s = @(text);
    dispatch_async(dispatch_get_main_queue(), ^{
      online = active;
      neighbor.stringValue = s;
      fade(neighbor);
      [surface setNeedsDisplay:YES];
    });
}
void ui_open_directory(const char *path) {
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:@(path) isDirectory:YES]];
}
@interface SoftButton : NSButton
@end
@implementation SoftButton
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea *a in self.trackingAreas)
        if (a.owner == self)
            [self removeTrackingArea:a];
    [self addTrackingArea:[[NSTrackingArea alloc]
                              initWithRect:NSZeroRect
                                   options:NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect |
                                           NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved
                                     owner:self
                                  userInfo:nil]];
}
- (void)tilt:(NSEvent *)e {
    NSPoint p = e ? [self convertPoint:e.locationInWindow fromView:nil]
                  : NSMakePoint(NSMidX(self.bounds), NSMidY(self.bounds));
    [CATransaction begin];
    [CATransaction setAnimationDuration:motion() ? .15 : 0];
    self.layer.sublayerTransform =
        CATransform3DMakeTranslation(motion() ? (p.x - NSMidX(self.bounds)) * .035 : 0,
                                     motion() ? (p.y - NSMidY(self.bounds)) * .045 : 0, 0);
    self.layer.backgroundColor = scColor(e                        ? 0xffcfdefc
                                         : self.tag == OPEN_INBOX ? 0xffdfe9ff
                                                                  : 0xffe9edf7)
                                     .CGColor;
    [CATransaction commit];
}
- (void)mouseEntered:(NSEvent *)e {
    [self tilt:e];
}
- (void)mouseMoved:(NSEvent *)e {
    [self tilt:e];
}
- (void)mouseExited:(NSEvent *)e {
    [self tilt:nil];
}
- (void)highlight:(BOOL)h {
    [super highlight:h];
    self.alphaValue = h ? .73 : 1;
}
@end
@interface Surface : NSView <NSDraggingDestination>
@end
@implementation Surface
- (BOOL)isFlipped {
    return YES;
}
- (void)drawRect:(NSRect)dirty {
    [[NSGraphicsContext currentContext] saveGraphicsState];
    NSGradient *bg = [[NSGradient alloc] initWithStartingColor:scColor(0xfffbfcff)
                                                   endingColor:scColor(0xffeef2fb)];
    [bg drawInRect:self.bounds angle:35];
    hero(macCanvas(), &gesture, now(), motion(), sourceMac);
    [scColor(0xffd6deef) setFill];
    NSRectFill(NSMakeRect(32, 331, 596, 1));
    ellipse(macCanvas(), 34, 368, 8, 8, online ? SOLID(0x3974dc) : SOLID(0xa0aec5), 0, 0);
    [[NSGraphicsContext currentContext] restoreGraphicsState];
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea *a in self.trackingAreas)
        if (a.owner == self)
            [self removeTrackingArea:a];
    [self addTrackingArea:[[NSTrackingArea alloc]
                              initWithRect:NSMakeRect(24, 76, 612, 234)
                                   options:NSTrackingActiveInKeyWindow | NSTrackingMouseMoved |
                                           NSTrackingMouseEnteredAndExited
                                     owner:self
                                  userInfo:nil]];
}
- (void)track:(NSPoint)p {
    gesture.x = motion() ? fmax(-1, fmin(1, (p.x - 330) / 225)) : 0;
    gesture.y = motion() ? fmax(-1, fmin(1, (p.y - 145) / 110)) : 0;
    [self setNeedsDisplayInRect:NSMakeRect(32, 80, 596, 140)];
}
- (void)mouseMoved:(NSEvent *)e {
    [self track:[self convertPoint:e.locationInWindow fromView:nil]];
}
- (void)mouseExited:(NSEvent *)e {
    [self track:NSMakePoint(330, 145)];
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)s {
    if (!windowDrag)
        return NSDragOperationNone;
    NSPoint p = [self convertPoint:s.draggingLocation fromView:nil];
    [self track:p];
    track_window(&gesture, p.x, p.y, now());
    gesture.tracking = NSPointInRect(p, NSInsetRect(self.bounds, 15, 15));
    animate();
    return NSDragOperationCopy;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)s {
    NSArray<NSURL *> *files = [s.draggingPasteboard
        readObjectsForClasses:@[ NSURL.class ]
                      options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    if (!files.count)
        return NSDragOperationNone;
    ui_drag_tint(drag_icon_tint(files.firstObject.fileSystemRepresentation));
    windowDrag = YES;
    sourceMac = YES;
    phase(&gesture, VIS_LIFT, files.firstObject.lastPathComponent.UTF8String, now());
    heading.stringValue = @"Отпустите файл";
    fade(heading);
    return [self draggingUpdated:s];
}
- (void)draggingExited:(id<NSDraggingInfo>)s {
    if (!windowDrag)
        return;
    windowDrag = NO;
    heading.stringValue = @"Перетащите файл";
    phase(&gesture, VIS_CANCEL, NULL, now());
    animate();
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)s {
    NSArray<NSURL *> *files = [s.draggingPasteboard
        readObjectsForClasses:@[ NSURL.class ]
                      options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    windowDrag = NO;
    heading.stringValue = @"Перетащите файл";
    phase(&gesture, VIS_WAIT, NULL, now());
    animate();
    for (NSURL *f in files)
        seamless_action(SEND_FILE, f.path.UTF8String);
    return files.count > 0;
}
- (void)menuAction:(NSMenuItem *)m {
    if (m.representedObject) {
        seamless_select([m.representedObject bytes]);
        return;
    }
    if (m.tag == FORGET) {
        NSAlert *a = [NSAlert new];
        a.messageText = @"Забыть связанное устройство?";
        [a addButtonWithTitle:@"Отмена"];
        [a addButtonWithTitle:@"Забыть"];
        if ([a runModal] == NSAlertSecondButtonReturn)
            seamless_action(FORGET, NULL);
    } else
        seamless_addresses();
}
- (void)action:(NSButton *)b {
    if (b.tag == OPEN_INBOX) {
        seamless_action(OPEN_INBOX, NULL);
        return;
    }
    NSMenu *m = [NSMenu new];
    char name[256];
    unsigned char key[32];
    for (size_t i = 0; seamless_candidate(i, name, sizeof(name), key); i++) {
        NSMenuItem *it = [m addItemWithTitle:@(name)
                                      action:@selector(menuAction:)
                               keyEquivalent:@""];
        it.target = self;
        it.representedObject = [NSData dataWithBytes:key length:32];
    }
    if (m.numberOfItems)
        [m addItem:NSMenuItem.separatorItem];
    NSMenuItem *ip = [m addItemWithTitle:@"Адрес этого компьютера"
                                  action:@selector(menuAction:)
                           keyEquivalent:@""];
    ip.target = self;
    NSMenuItem *forget = [m addItemWithTitle:@"Забыть устройство…"
                                      action:@selector(menuAction:)
                               keyEquivalent:@""];
    forget.target = self;
    forget.tag = FORGET;
    [m popUpMenuPositioningItem:nil
                     atLocation:NSMakePoint(NSMinX(b.frame), NSMaxY(b.frame) + 4)
                         inView:self];
}
- (void)selectEdge:(NSPopUpButton *)b {
    int i = (int)b.indexOfSelectedItem;
    if (!mouse_setup(i)) {
        [b selectItemAtIndex:0];
        return;
    }
    ui_status(i ? "Подведите мышь к выбранному краю · Esc для возврата" : "Общая мышь выключена");
}
@end
static NSTextField *label(Surface *v, NSString *text, NSRect r, double z, CGFloat weight,
                          BOOL center) {
    NSTextField *f = [NSTextField labelWithString:text];
    f.frame = r;
    f.font = [NSFont systemFontOfSize:z weight:weight];
    f.textColor = scColor(0xff172032);
    f.alignment = center ? NSTextAlignmentCenter : NSTextAlignmentLeft;
    [v addSubview:f];
    return f;
}
static NSButton *button(Surface *v, NSString *text, int tag, NSRect r) {
    SoftButton *b = [SoftButton buttonWithTitle:text target:v action:@selector(action:)];
    b.tag = tag;
    b.frame = r;
    b.bordered = NO;
    b.wantsLayer = YES;
    b.font = [NSFont systemFontOfSize:15 weight:NSFontWeightMedium];
    b.layer.cornerRadius = 11;
    b.contentTintColor = scColor(0xff1746a2);
    [b tilt:nil];
    [v addSubview:b];
    return b;
}
@interface Delegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@end
@implementation Delegate
- (BOOL)windowShouldClose:(NSWindow *)w {
    int e, a;
    if (seamless_mouse_state(&e, &a)) {
        seamless_mouse_cancel();
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{
                         [w performClose:nil];
                       });
        return NO;
    }
    return YES;
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a {
    return YES;
}
@end
void ui_run(void) {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        Delegate *__attribute__((objc_precise_lifetime)) d = [Delegate new];
        app.delegate = d;
        window = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, 660, 414)
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                NSWindowStyleMaskMiniaturizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        window.title = @"Seamless";
        window.titleVisibility = NSWindowTitleHidden;
        window.titlebarAppearsTransparent = YES;
        window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
        window.backgroundColor = scColor(0xfff8faff);
        window.delegate = d;
        Surface *v = [[Surface alloc] initWithFrame:window.contentView.bounds];
        surface = v;
        window.contentView = v;
        [v registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        label(v, @"Seamless", NSMakeRect(30, 21, 186, 38), 27, NSFontWeightSemibold, NO);
        NSPopUpButton *edge = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(267, 22, 169, 33)
                                                         pullsDown:NO];
        [edge addItemsWithTitles:@[
            @"Мышь выключена", @"Сосед слева", @"Сосед справа", @"Сосед сверху", @"Сосед снизу"
        ]];
        edge.target = v;
        edge.action = @selector(selectEdge:);
        edge.toolTip = @"Расположение соседнего экрана";
        [v addSubview:edge];
        button(v, @"Входящие ↗", OPEN_INBOX, NSMakeRect(447, 21, 127, 34));
        NSButton *gear = button(v, @"⚙", SETTINGS, NSMakeRect(585, 21, 42, 34));
        if (@available(macOS 11, *)) {
            gear.image = [NSImage imageWithSystemSymbolName:@"gearshape"
                                   accessibilityDescription:@"Настройки"];
            gear.imagePosition = NSImageOnly;
        }
        gear.toolTip = @"Настройки";
        [gear setAccessibilityLabel:@"Настройки"];
        heading = label(v, @"Перетащите файл", NSMakeRect(16, 216, 628, 48), 36,
                        NSFontWeightSemibold, YES);
        statusLabel = label(v, @"", NSMakeRect(36, 270, 588, 50), 15, NSFontWeightRegular, YES);
        statusLabel.textColor = scColor(0xff63708a);
        statusLabel.maximumNumberOfLines = 2;
        statusLabel.lineBreakMode = NSLineBreakByWordWrapping;
        neighbor = label(v, @"Ищем устройство в локальной сети", NSMakeRect(54, 361, 573, 24), 14,
                         NSFontWeightMedium, NO);
        neighbor.textColor = scColor(0xff56657e);
        [window center];
        [window makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];
        seamless_start();
    stream_watch();
        int saved = seamless_mouse_preference();
        if (saved && mouse_setup(saved))
            [edge selectItemAtIndex:saved];
        [app run];
    }
}
