#include "MacFullScreen.h"
#import <Cocoa/Cocoa.h>

namespace {
NSApplicationPresentationOptions previousOptions = NSApplicationPresentationDefault;
bool barsHidden = false;
}// namespace

void MacFullScreen::setSystemBarsHidden(bool hidden) {
    if (hidden) {
        // Presentation options only apply while the application is active, so
        // callers may repeat this request when the window is activated.
        if (!barsHidden) previousOptions = NSApp.presentationOptions;
        NSApplicationPresentationOptions options = previousOptions;
        options &= ~(NSApplicationPresentationAutoHideDock | NSApplicationPresentationAutoHideMenuBar);
        options |= NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar;
        [NSApp setPresentationOptions:options];
        barsHidden = true;
    } else if (barsHidden) {
        [NSApp setPresentationOptions:previousOptions];
        barsHidden = false;
    }
}
