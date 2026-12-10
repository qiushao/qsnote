#ifndef QSNOTE_MACFULLSCREEN_H
#define QSNOTE_MACFULLSCREEN_H

namespace MacFullScreen {
// Hides the macOS menu bar and Dock so a maximized window can cover the whole
// screen, and restores the presentation options that were active before.
void setSystemBarsHidden(bool hidden);
}// namespace MacFullScreen

#endif
