#include "platform/api/display_refresh.h"
#include <QWidget>
#include <QWindow>

namespace kobalt::platform {
// The kindlefb QPA plugin submits every flush's final damage as a partial update on its own. The only intent it
// cannot infer is a clean redraw: the window is marked, and the plugin's next flush repaints the whole panel with a
// flashing refresh (the property is consumed there).
void prepareImagePaint(QWidget *, QPainter &, ImageSurface) { }

void requestRefresh(QWidget *widget, RefreshIntent intent)
{
    if (intent != RefreshIntent::CleanPage || !widget)
        return;
    if (auto *window = widget->window()->windowHandle())
        window->setProperty("kindlefb_full_refresh", true);
}

void setReaderRefreshWindow(QWidget *) { }

QWidget *readerRefreshWindow()
{
    return nullptr;
}
} // namespace kobalt::platform
