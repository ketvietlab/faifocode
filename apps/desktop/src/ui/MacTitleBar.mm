#include "ui/MacTitleBar.h"

#include <QGuiApplication>
#include <QObject>
#include <QWindow>

#import <AppKit/AppKit.h>

#include <cmath>

namespace faifocode::mac_title_bar {
namespace {

constexpr CGFloat kButtonsLeft = 20;
constexpr CGFloat kButtonsGap = 8;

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

    // The container and every view between it and the buttons span the band, so the buttons
    // are not clipped to the system title bar height.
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

} // namespace

bool supported() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    return QGuiApplication::platformName() == QStringLiteral("cocoa");
#else
    return false;
#endif
}

double windowButtonsRight() {
    if (!supported())
        return 0;
    const NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                   NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    CGFloat x = kButtonsLeft;
    for (NSWindowButton kind : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton})
        x += [NSWindow standardWindowButton:kind forStyleMask:mask].frame.size.width + kButtonsGap;
    return x - kButtonsGap;
}

void placeWindowButtons(QWindow* qwindow, const double bandHeight) {
    if (!supported() || qwindow == nullptr)
        return;
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(qwindow->winId());
    NSWindow* window = view.window;
    if (!window)
        return;
    window.titleVisibility = NSWindowTitleHidden;
    place(window, bandHeight);
    // AppKit also lays the buttons out again without a resize, as when the window first shows,
    // and without telling: they are checked after each window update and when the window shows.
    // Placing them again only when they moved keeps the check cheap.
    NSMutableArray<id>* observers = [NSMutableArray array];
    NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
    [observers addObject:[center addObserverForName:NSWindowDidUpdateNotification
                                             object:window
                                              queue:[NSOperationQueue mainQueue]
                                         usingBlock:^(NSNotification*) {
                                           if (!placed(window, bandHeight))
                                               place(window, bandHeight);
                                         }]];
    for (NSNotificationName name :
         {NSWindowDidResizeNotification, NSWindowDidExitFullScreenNotification,
          NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification}) {
        [observers addObject:[center addObserverForName:name
                                                 object:window
                                                  queue:[NSOperationQueue mainQueue]
                                             usingBlock:^(NSNotification*) {
                                               place(window, bandHeight);
                                             }]];
    }
    QObject::connect(qwindow, &QWindow::visibleChanged, qwindow, [window, bandHeight](bool shown) {
        if (shown)
            dispatch_async(dispatch_get_main_queue(), ^{
              place(window, bandHeight);
            });
    });
    // The observers end with the window.
    QObject::connect(qwindow, &QObject::destroyed, [observers] {
        for (id observer in observers)
            [[NSNotificationCenter defaultCenter] removeObserver:observer];
    });
}

void doubleClicked(QWindow* qwindow) {
    if (!supported() || qwindow == nullptr)
        return;
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(qwindow->winId());
    NSWindow* window = view.window;
    if (!window)
        return;
    NSString* action =
        [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleActionOnDoubleClick"];
    if ([action isEqualToString:@"Minimize"])
        [window performMiniaturize:nil];
    else if (![action isEqualToString:@"None"])
        [window performZoom:nil];
}

} // namespace faifocode::mac_title_bar
