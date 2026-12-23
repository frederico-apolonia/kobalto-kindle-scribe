// Derived from Qt's minimal QPA plugin; LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only.
#include "framebuffer.h"

#include <QtCore/QDebug>
#include <QtCore/QElapsedTimer>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace {
[[noreturn]] void fail(const char *operation)
{
    qFatal("kindle: %s failed: %s", operation, std::strerror(errno));
}

double milliseconds(const QElapsedTimer &timer)
{
    return double(timer.nsecsElapsed()) / 1e6;
}
} // namespace

KindleFramebuffer::KindleFramebuffer()
{
    partial.is_quiet = true;
    flashing = partial;
    flashing.is_flashing = true;
    descriptor = fbink_open();
    if (descriptor < 0)
        fail("fbink_open");
    if (fbink_init(descriptor, &partial) != 0)
        qFatal("kindle: fbink_init failed");
    fbink_get_state(&partial, &state);
    if (ioctl(descriptor, FBIOGET_FSCREENINFO, &fixed) < 0)
        fail("FBIOGET_FSCREENINFO");
    if (ioctl(descriptor, FBIOGET_VSCREENINFO, &variable) < 0)
        fail("FBIOGET_VSCREENINFO");
    if (state.pixel_format != FBINK_PXFMT_Y8 || state.bpp != 8 || variable.bits_per_pixel != 8)
        qFatal("kindle: requires Y8/8bpp, got pixel_format=%u state_bpp=%u fb_bpp=%u",
               unsigned(state.pixel_format), unsigned(state.bpp),
               unsigned(variable.bits_per_pixel));
    if (!state.screen_width || !state.screen_height || fixed.line_length < state.screen_width)
        qFatal("kindle: invalid geometry %ux%u stride=%u", state.screen_width, state.screen_height,
               fixed.line_length);
    const std::size_t visibleEnd =
            std::size_t(variable.yoffset + state.screen_height) * fixed.line_length
            + variable.xoffset + state.screen_width;
    if (visibleEnd > fixed.smem_len)
        qFatal("kindle: visible buffer exceeds mapping (%zu > %u)", visibleEnd, fixed.smem_len);
    memorySize = fixed.smem_len;
    // KOBALT_KINDLEFB_DRYRUN=<file>: render into private memory, never touch the panel, and write the
    // framebuffer image (same layout as fbguard snapshot) to <file> on exit.
    const char *dryRunPath = std::getenv("KOBALT_KINDLEFB_DRYRUN");
    dryRun = dryRunPath && *dryRunPath;
    void *mapping = dryRun
            ? mmap(nullptr, memorySize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)
            : mmap(nullptr, memorySize, PROT_READ | PROT_WRITE, MAP_SHARED, descriptor, 0);
    if (mapping == MAP_FAILED)
        fail("mmap");
    memory = static_cast<std::uint8_t *>(mapping);
    if (dryRun) {
        dumpPath = dryRunPath;
        qWarning("kindle: DRY RUN - panel untouched, framebuffer image goes to %s", dryRunPath);
    }
    qInfo().nospace() << "kindle: ready size=" << state.screen_width << 'x' << state.screen_height
                      << " stride=" << fixed.line_length << " yoffset=" << variable.yoffset
                      << " dpi=" << state.screen_dpi << " rotation=" << unsigned(state.current_rota)
                      << " inverted=" << (state.inverted_grayscale ? 1 : 0)
                      << " fbink=" << fbink_version();
}

KindleFramebuffer::~KindleFramebuffer()
{
    if (!dryRun && flushCount > 0 && fbink_wait_for_complete(descriptor, LAST_MARKER) != 0)
        qWarning("kindle: final refresh wait failed");
    if (memory) {
        if (dryRun)
            writeDump();
        munmap(memory, memorySize);
    }
    fbink_close(descriptor);
}

void KindleFramebuffer::writeDump() const
{
    const int file = open(dumpPath.constData(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (file < 0) {
        qWarning("kindle: cannot open dump %s: %s", dumpPath.constData(), std::strerror(errno));
        return;
    }
    std::size_t offset = 0;
    while (offset < memorySize) {
        const ssize_t count = write(file, memory + offset, memorySize - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            qWarning("kindle: dump stopped at %zu/%zu: %s", offset, memorySize,
                     std::strerror(errno));
            break;
        }
        offset += std::size_t(count);
    }
    fsync(file);
    close(file);
    qInfo("kindle: dump wrote %zu/%zu bytes to %s", offset, memorySize, dumpPath.constData());
}

void KindleFramebuffer::present(const QImage &source, const QRegion &damage,
                                const QPoint &windowPosition, const QPoint &sourceOffset,
                                bool waitForPanel)
{
    const QRect screenRect(QPoint(), size());
    // Screen-space rectangle backed by valid pixels: nothing outside it is ever read from `source`.
    const QRect covered =
            QRect(windowPosition - sourceOffset, source.size()).intersected(screenRect);
    if (covered.isEmpty())
        return;
    if (firstFrame && covered != screenRect)
        qWarning().nospace() << "kindle: window covers " << covered.width() << 'x'
                             << covered.height() << " of " << screenRect.width() << 'x'
                             << screenRect.height()
                             << "; the rest of the panel is cleared to white";
    const QRegion destinationDamage = damage.translated(windowPosition).intersected(covered);
    if (destinationDamage.isEmpty() && !fullRefreshPending)
        return;
    // `destination` is in logical screen coordinates (what Qt draws); `native` is the same pixels on the panel.
    const QRect destination = fullRefreshPending ? covered : destinationDamage.boundingRect();
    const QRect native = rotated ? QRect(screenRect.width() - destination.right() - 1,
                                         screenRect.height() - destination.bottom() - 1,
                                         destination.width(), destination.height())
                                 : destination;
    const QRect refresh = fullRefreshPending ? screenRect : native;
    const QPoint sourceOrigin = destination.topLeft() - windowPosition + sourceOffset;
    const QRect sourceRect(sourceOrigin, destination.size());
    if (!source.rect().contains(sourceRect)) {
        qWarning("kindle: dropping flush, source rectangle outside backing store");
        return;
    }

    QElapsedTimer timer;
    timer.start();
    const std::uint8_t white = state.inverted_grayscale ? 0 : 255;
    if (fullRefreshPending) {
        for (int row = 0; row < screenRect.height(); ++row)
            std::memset(memory + std::size_t(variable.yoffset + row) * fixed.line_length
                                + variable.xoffset,
                        white, std::size_t(screenRect.width()));
    }
    const auto toPanel = [this](QRgb pixel) {
        const int gray = std::min(qGray(pixel) + 255 - qAlpha(pixel), 255);
        return state.inverted_grayscale ? std::uint8_t(255 - gray) : std::uint8_t(gray);
    };
    const int width = destination.width();
    for (int row = 0; row < destination.height(); ++row) {
        const QRgb *input =
                reinterpret_cast<const QRgb *>(source.constScanLine(sourceRect.top() + row))
                + sourceRect.left();
        // A 180 degree turn mirrors rows and columns of the destination rectangle.
        const int panelRow =
                rotated ? native.top() + destination.height() - 1 - row : native.top() + row;
        std::uint8_t *output = memory + std::size_t(variable.yoffset + panelRow) * fixed.line_length
                + variable.xoffset + native.left();
        if (rotated) {
            for (int column = 0; column < width; ++column)
                output[width - 1 - column] = toPanel(input[column]);
        } else {
            for (int column = 0; column < width; ++column)
                output[column] = toPanel(input[column]);
        }
    }
    __sync_synchronize();
    const double convertMs = milliseconds(timer);
    double submitMs = 0;
    double waitMs = 0;
    if (!dryRun) {
        timer.restart();
        FBInkConfig *configuration = fullRefreshPending ? &flashing : &partial;
        if (fbink_refresh(descriptor, unsigned(refresh.top()), unsigned(refresh.left()),
                          unsigned(refresh.width()), unsigned(refresh.height()), configuration)
            != 0)
            qFatal("kindle: fbink_refresh failed");
        submitMs = milliseconds(timer);
        if (waitForPanel) {
            timer.restart();
            if (fbink_wait_for_complete(descriptor, LAST_MARKER) != 0)
                qWarning("kindle: refresh wait failed");
            waitMs = milliseconds(timer);
        }
    }
    ++flushCount;
    // A line per flush is a storage write on every page turn.
    static const bool trace = qEnvironmentVariableIntValue("KOBALT_KINDLE_TRACE") != 0;
    if (trace)
        qInfo().nospace() << "kindle: flush=" << flushCount
                          << " rects=" << destinationDamage.rectCount()
                          << " blit=" << destination.x() << ',' << destination.y() << ' '
                          << destination.width() << 'x' << destination.height()
                          << " refresh=" << refresh.x() << ',' << refresh.y() << ' '
                          << refresh.width() << 'x' << refresh.height()
                          << " rot=" << (rotated ? 180 : 0) << " mode=" << (dryRun ? "dry-" : "")
                          << (fullRefreshPending ? "full" : "partial")
                          << " convert_ms=" << convertMs << " submit_ms=" << submitMs
                          << " wait_ms=" << waitMs;
    firstFrame = false;
    fullRefreshPending = false;
}
