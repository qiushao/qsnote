#ifndef QSNOTE_MACWINDOW_H
#define QSNOTE_MACWINDOW_H

#include <QtGlobal>

#if defined(Q_OS_MACOS)
#include <functional>

class QWidget;

namespace MacWindow {
// Reads the real NSWindow state, which Qt's window state can lag behind.
bool isFullScreen(const QWidget *widget);
// Toggles the native full screen space directly, because Qt's showNormal()
// short-circuits when the requested state already matches the Qt side state.
void setFullScreen(QWidget *widget, bool fullScreen);
// Reports the start and end of native full screen transitions on the widget's window.
void observeFullScreenTransition(QWidget *widget, std::function<void(bool)> onTransition);
// Hides the native traffic lights so the custom header stays the only window
// controls; Qt shows them again for frameless windows.
void hideTitleBarButtons(QWidget *widget);
}// namespace MacWindow
#endif

#endif// QSNOTE_MACWINDOW_H
