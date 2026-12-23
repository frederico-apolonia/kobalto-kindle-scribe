// Derived from Qt's minimal QPA plugin; LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only.
#pragma once

#include <QtCore/QByteArray>
#include <QtGui/QImage>
#include <QtGui/QRegion>
#include <linux/fb.h>
#include <cstddef>
#include <cstdint>

#include "fbink.h"

class KindleFramebuffer final
{
public:
    KindleFramebuffer();
    ~KindleFramebuffer();
    KindleFramebuffer(const KindleFramebuffer &) = delete;
    KindleFramebuffer &operator=(const KindleFramebuffer &) = delete;

    QSize size() const { return QSize(int(state.screen_width), int(state.screen_height)); }

    int dpi() const { return int(state.screen_dpi); }

    // The turn (FBInk's 0 to 3) the framebuffer had when Kobalt started: the Amazon UI follows the device with it.
    int hardwareRotation() const { return int(state.current_rota); }

    // Submits the damage and returns without waiting for the panel, so a flashing page turn does
    // not hold up input. `waitForPanel` blocks until the picture is on it, for one the device
    // suspends behind.
    void present(const QImage &image, const QRegion &region, const QPoint &windowPosition,
                 const QPoint &sourceOffset, bool waitForPanel);

    // Logical screen turned 180 degrees from the panel (inverted portrait): flushes write mirrored.
    void setRotated(bool value) { rotated = value; }

    // Next flush repaints the whole panel with a flashing refresh (first frame, rotation).
    void requestFullRefresh() { fullRefreshPending = true; }

private:
    void writeDump() const;
    int descriptor = -1;
    std::uint8_t *memory = nullptr;
    std::size_t memorySize = 0;
    fb_fix_screeninfo fixed{};
    fb_var_screeninfo variable{};
    FBInkConfig partial{};
    FBInkConfig flashing{};
    FBInkState state{};
    bool firstFrame = true;
    bool fullRefreshPending = true;
    bool rotated = false;
    unsigned flushCount = 0;
    bool dryRun = false;
    QByteArray dumpPath;
};
