// SPDX-License-Identifier: MPL-2.0
#include "MacTitleBar.h"

#include <QWindow>

#import <AppKit/AppKit.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// AppKit lays the buttons out again on resize, key changes and full screen, so they are
// placed each time. The view tree above the buttons differs between macOS releases, so the
// titlebar container is found as the buttons' ancestor directly under the window's frame view.
NSView* titlebarContainer(NSWindow* window) {
    NSView* frameView = window.contentView.superview;
    NSView* container = [window standardWindowButton:NSWindowCloseButton].superview;
    while (container && container.superview != frameView)
        container = container.superview;
    return container;
}

constexpr CGFloat kButtonsLeft = 20;
constexpr CGFloat kButtonsGap = 8;

// Whether the close button sits where place() puts it, in window coordinates.
bool placed(NSWindow* window, CGFloat bandHeight) {
    NSButton* close = [window standardWindowButton:NSWindowCloseButton];
    if (!close || (window.styleMask & NSWindowStyleMaskFullScreen))
        return true;
    const NSRect frame = [close convertRect:close.bounds toView:nil];
    const CGFloat top = NSHeight(window.contentView.superview.bounds);
    return std::abs(NSMinX(frame) - kButtonsLeft) < 0.5 &&
           std::abs(NSMidY(frame) - (top - bandHeight / 2)) < 0.5;
}

void place(NSWindow* window, CGFloat bandHeight) {
    NSButton* close = [window standardWindowButton:NSWindowCloseButton];
    NSView* container = titlebarContainer(window);
    if (!close || !container || (window.styleMask & NSWindowStyleMaskFullScreen))
        return;
    NSView* frameView = container.superview;

    // The container and every view between it and the buttons span the band, so the
    // buttons are not clipped to the system title bar height.
    const NSRect bounds = frameView.bounds;
    container.frame = NSMakeRect(0, frameView.isFlipped ? 0 : NSHeight(bounds) - bandHeight,
                                 NSWidth(bounds), bandHeight);
    for (NSView* view = close.superview; view != container; view = view.superview)
        view.frame = view.superview.bounds;

    const CGFloat centerY = NSHeight(bounds) - bandHeight / 2; // window coordinates
    CGFloat x = kButtonsLeft;
    for (NSWindowButton kind :
         {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
        NSButton* button = [window standardWindowButton:kind];
        const NSSize size = button.frame.size;
        const NSPoint center =
            [button.superview convertPoint:NSMakePoint(x + size.width / 2, centerY) fromView:nil];
        [button setFrameOrigin:NSMakePoint(center.x - size.width / 2, center.y - size.height / 2)];
        x += size.width + kButtonsGap;
    }
}

// The button frames, for FAIFOCODE_MOCK_TITLEBAR_DEBUG.
void report(NSWindow* window, const char* when) {
    NSButton* close = [window standardWindowButton:NSWindowCloseButton];
    std::fprintf(stderr, "titlebar %s: window=%s fullscreen=%d zoomed=%d container=%s\n", when,
                 NSStringFromRect(window.frame).UTF8String,
                 bool(window.styleMask & NSWindowStyleMaskFullScreen), window.isZoomed,
                 NSStringFromRect(close.superview.superview.frame).UTF8String);
    for (NSWindowButton kind :
         {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
        NSButton* button = [window standardWindowButton:kind];
        std::fprintf(stderr, "  button %s hidden=%d alpha=%.2f in %s (%s)\n",
                     NSStringFromRect(button.frame).UTF8String, button.hidden, button.alphaValue,
                     NSStringFromClass([button.superview class]).UTF8String,
                     NSStringFromRect(button.superview.frame).UTF8String);
    }
}

} // namespace

double macWindowButtonsRight() {
    const NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                   NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    CGFloat x = kButtonsLeft;
    for (NSWindowButton kind : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton})
        x += [NSWindow standardWindowButton:kind forStyleMask:mask].frame.size.width + kButtonsGap;
    return x - kButtonsGap;
}

void placeMacWindowButtons(QWindow* qwindow, double bandHeight) {
    NSView* view = reinterpret_cast<NSView*>(qwindow->winId());
    NSWindow* window = view.window;
    if (!window)
        return;
    window.titleVisibility = NSWindowTitleHidden;
    place(window, bandHeight);
    // AppKit also lays the buttons out again without a resize, as when the window first
    // shows, and without telling: they are checked after each window update and when the
    // window shows. Placing them again only when they moved keeps the check cheap.
    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidUpdateNotification
                                                      object:window
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification*) {
                                                    if (!placed(window, bandHeight))
                                                        place(window, bandHeight);
                                                  }];
    QObject::connect(qwindow, &QWindow::visibleChanged, qwindow, [window, bandHeight](bool shown) {
        if (shown)
            dispatch_async(dispatch_get_main_queue(), ^{
              place(window, bandHeight);
            });
    });
    for (NSNotificationName name :
         {NSWindowDidResizeNotification, NSWindowDidExitFullScreenNotification,
          NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification}) {
        [[NSNotificationCenter defaultCenter] addObserverForName:name
                                                          object:window
                                                           queue:[NSOperationQueue mainQueue]
                                                      usingBlock:^(NSNotification*) {
                                                        place(window, bandHeight);
                                                      }];
    }

    // FAIFOCODE_MOCK_TITLEBAR_DEBUG=zoom or =fullscreen goes there and back, and reports the
    // buttons at each step.
    const char* debug = std::getenv("FAIFOCODE_MOCK_TITLEBAR_DEBUG");
    if (!debug)
        return;
    const bool fullScreen = std::strcmp(debug, "fullscreen") == 0;
    auto after = [](double seconds, void (^block)()) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(seconds * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), block);
    };
    after(1.5, ^{
      report(window, "start");
      if (fullScreen)
          [window toggleFullScreen:nil];
      else
          titleBarDoubleClicked(qwindow);
    });
    after(4.5, ^{
      report(window, fullScreen ? "full screen" : "zoomed");
      if (fullScreen)
          [window toggleFullScreen:nil];
      else
          titleBarDoubleClicked(qwindow);
    });
    after(7.5, ^{
      report(window, "back");
    });
}

void titleBarDoubleClicked(QWindow* qwindow) {
    NSWindow* window = reinterpret_cast<NSView*>(qwindow->winId()).window;
    if (!window)
        return;
    NSString* action =
        [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleActionOnDoubleClick"];
    if ([action isEqualToString:@"Minimize"])
        [window performMiniaturize:nil];
    else if (![action isEqualToString:@"None"])
        [window performZoom:nil];
}
