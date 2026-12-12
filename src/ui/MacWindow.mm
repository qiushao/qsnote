#include "MacWindow.h"

#if defined(Q_OS_MACOS)

#include <QWidget>
#include <QWindow>
#import <AppKit/AppKit.h>

namespace {
NSWindow *nativeWindow(const QWidget *widget) {
    if (!widget) return nil;
    const QWindow *handle = widget->windowHandle();
    if (!handle) return nil;
    NSView *view = reinterpret_cast<NSView *>(handle->winId());
    if (!view) return nil;
    return [view window];
}
}// namespace

bool MacWindow::isFullScreen(const QWidget *widget) {
    NSWindow *window = nativeWindow(widget);
    return window && (window.styleMask & NSWindowStyleMaskFullScreen);
}

void MacWindow::setFullScreen(QWidget *widget, bool fullScreen) {
    NSWindow *window = nativeWindow(widget);
    if (!window) return;
    const bool current = (window.styleMask & NSWindowStyleMaskFullScreen) != 0;
    if (current == fullScreen) return;
    // macOS ignores the toggle unless the window opts into full screen; Qt resets
    // the collection behavior again when the transition finishes.
    window.collectionBehavior |= NSWindowCollectionBehaviorFullScreenPrimary;
    // A window that is not key cannot change spaces reliably.
    [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
    [window toggleFullScreen:nil];
}

void MacWindow::observeFullScreenTransition(QWidget *widget, std::function<void(bool)> onTransition) {
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
    for (NSNotificationName name in @[NSWindowWillEnterFullScreenNotification, NSWindowDidEnterFullScreenNotification,
                                      NSWindowWillExitFullScreenNotification, NSWindowDidExitFullScreenNotification]) {
        const bool active = [name isEqualToString:NSWindowWillEnterFullScreenNotification]
                            || [name isEqualToString:NSWindowWillExitFullScreenNotification];
        id observer = [center addObserverForName:name object:nil queue:nil usingBlock:^(NSNotification *notification) {
            if (notification.object == nativeWindow(widget)) onTransition(active);
        }];
        QObject::connect(widget, &QObject::destroyed, [center, observer] { [center removeObserver:observer]; });
    }
}

void MacWindow::hideTitleBarButtons(QWidget *widget) {
    NSWindow *window = nativeWindow(widget);
    if (!window) return;
    for (NSWindowButton button: {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton})
        [window standardWindowButton:button].hidden = YES;
}

#endif// Q_OS_MACOS
