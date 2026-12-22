/*
 * qemu_cocoa_fix.m — macOS Cocoa fullscreen & HiDPI resize fix for QEMU 11.x.
 *
 * Root causes in upstream QEMU ui/cocoa.m on macOS 26/27:
 *   1. Without zoom-to-fit=on (NSWindowStyleMaskResizable off), resizeWindow
 *      checks `!(styleMask & NSWindowStyleMaskResizable)` BEFORE checking
 *      `NSWindowStyleMaskFullScreen`, breaking fullscreen on resolution switches
 *      and allowing AppKit to keep the 32 pt windowed titlebar inset.
 *   2. Even WITH zoom-to-fit=on, upstream resizeWindow calls
 *      `[win setContentSize:safeAreaSize]` on a fullscreen window whose
 *      styleMask has NSWindowStyleMaskTitled WITHOUT
 *      NSWindowStyleMaskFullSizeContentView. On macOS 26/27 AppKit adds a
 *      32 pt (64 px @2x) titlebar height to the frame (e.g. 1260x2800 on a
 *      1260x2736 screen), pushing QemuCocoaView down by 64 px and leaving a
 *      64 px dead/stale strip (duplicate menubar) at the very top!
 *   3. With zoom-to-fit=on alone in windowed mode, resizeWindow uses
 *      `[self frame].size`, trapping the window at the 640x480 (320x240 pt)
 *      placeholder size when EwokOS switches ramfb to 2752x2064.
 *
 * Fix:
 *   - Keep NSWindowStyleMaskResizable enabled at all times.
 *   - In fullscreen: enable NSWindowStyleMaskFullSizeContentView and position
 *     with [win setFrame:display:] (never setContentSize:), so the content view
 *     fills the exact safe area from y=0 with zero 32 pt titlebar offset.
 *   - In windowed mode: remove NSWindowStyleMaskFullSizeContentView so the
 *     normal macOS titlebar sits cleanly above the guest display, and auto-size
 *     to exact 1:1 Retina logical points clamped to the screen visibleFrame.
 */

#import <Cocoa/Cocoa.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <math.h>

static void (*g_orig_resizeWindow)(id, SEL) = NULL;

static void sync_cocoa_view_bounds(NSWindow *win) {
    NSView *v = [win contentView];
    if (!v) return;
    SEL upd = sel_registerName("updateBounds");
    if ([v respondsToSelector:upd]) {
        ((void (*)(id, SEL))objc_msgSend)(v, upd);
    }
}

static void apply_fullscreen_frame(NSWindow *win, NSSize guest) {
    NSWindowStyleMask mask = [win styleMask];
    NSWindowStyleMask want = mask | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView;
    if (mask != want) {
        [win setStyleMask:want];
    }

    NSScreen *scr = [win screen] ?: [NSScreen mainScreen];
    if (!scr) return;

    NSRect area = scr.frame;
    if (@available(macOS 12.0, *)) {
        NSEdgeInsets ins = scr.safeAreaInsets;
        area.origin.x    += ins.left;
        area.origin.y    += ins.bottom;
        area.size.width  -= (ins.left + ins.right);
        area.size.height -= (ins.top + ins.bottom);
    }
    if (area.size.width <= 0.0 || area.size.height <= 0.0) return;

    NSRect target = area;
    if (guest.width >= 64.0 && guest.height >= 64.0) {
        CGFloat s = fmin(area.size.width / guest.width, area.size.height / guest.height);
        CGFloat w = floor(guest.width * s + 0.5);
        CGFloat h = floor(guest.height * s + 0.5);
        if (w > area.size.width) w = area.size.width;
        if (h > area.size.height) h = area.size.height;
        target = NSMakeRect(
            floor(area.origin.x + (area.size.width - w) * 0.5),
            floor(area.origin.y + (area.size.height - h) * 0.5),
            w, h);
    }

    [win setFrame:target display:YES];
    NSView *cv = [win contentView];
    if (cv) {
        [cv setFrame:NSMakeRect(0, 0, target.size.width, target.size.height)];
    }
    sync_cocoa_view_bounds(win);
}

static void qemu_fix_resizeWindow(id self, SEL _cmd) {
    NSWindow *win = [(NSView *)self window];
    if (!win) {
        if (g_orig_resizeWindow) {
            g_orig_resizeWindow(self, _cmd);
        }
        return;
    }

    /* Let QEMU update contentAspectRatio = (screen.width, screen.height). */
    if (g_orig_resizeWindow) {
        g_orig_resizeWindow(self, _cmd);
    }

    NSSize guest = [win contentAspectRatio];
    if (guest.width < 64.0 || guest.height < 64.0) {
        return;
    }

    NSWindowStyleMask mask = [win styleMask];
    if ((mask & NSWindowStyleMaskFullScreen) != 0) {
        apply_fullscreen_frame(win, guest);
        return;
    }

    NSWindowStyleMask want = (mask | NSWindowStyleMaskResizable) & ~NSWindowStyleMaskFullSizeContentView;
    if (mask != want) {
        [win setStyleMask:want];
    }

    CGFloat scale = [win backingScaleFactor];
    if (scale < 1.0) scale = 1.0;
    CGFloat wantW = guest.width / scale;
    CGFloat wantH = guest.height / scale;

    NSScreen *scr = [win screen] ?: [NSScreen mainScreen];
    if (scr) {
        NSRect vis = [scr visibleFrame];
        NSRect probe = [win frameRectForContentRect:NSMakeRect(0, 0, 100, 100)];
        CGFloat chromeW = probe.size.width  - 100.0;
        CGFloat chromeH = probe.size.height - 100.0;
        CGFloat maxW = fmax(200.0, vis.size.width  - chromeW);
        CGFloat maxH = fmax(200.0, vis.size.height - chromeH);
        if (wantW > maxW || wantH > maxH) {
            CGFloat k = fmin(maxW / wantW, maxH / wantH);
            wantW = floor(wantW * k);
            wantH = floor(wantH * k);
        }
    }

    [win setContentSize:NSMakeSize(wantW, wantH)];
    [win center];
    sync_cocoa_view_bounds(win);
}

__attribute__((constructor))
static void qemu_cocoa_fix_init(void) {
    Class cls = objc_getClass("QemuCocoaView");
    if (cls) {
        SEL sel = sel_registerName("resizeWindow");
        Method m = class_getInstanceMethod(cls, sel);
        if (m) {
            g_orig_resizeWindow = (void (*)(id, SEL))method_getImplementation(m);
            method_setImplementation(m, (IMP)qemu_fix_resizeWindow);
        }
    }

    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];

    [nc addObserverForName:NSWindowWillEnterFullScreenNotification
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                    NSWindow *w = note.object;
                    if ([w isKindOfClass:[NSWindow class]]) {
                        NSWindowStyleMask m = [w styleMask];
                        NSWindowStyleMask want = m | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView;
                        if (m != want) {
                            [w setStyleMask:want];
                        }
                    }
                }];

    [nc addObserverForName:NSWindowDidEnterFullScreenNotification
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                    NSWindow *w = note.object;
                    if ([w isKindOfClass:[NSWindow class]]) {
                        apply_fullscreen_frame(w, [w contentAspectRatio]);
                    }
                }];

    [nc addObserverForName:NSWindowWillExitFullScreenNotification
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *note) {
                    NSWindow *w = note.object;
                    if ([w isKindOfClass:[NSWindow class]]) {
                        NSWindowStyleMask m = [w styleMask];
                        if (m & NSWindowStyleMaskFullSizeContentView) {
                            [w setStyleMask:(m & ~NSWindowStyleMaskFullSizeContentView)];
                        }
                    }
                }];
}
