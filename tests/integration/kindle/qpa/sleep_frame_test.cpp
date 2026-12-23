#include "sleep_frame.h"

#include <QCoreApplication>
#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QObject surface;
    const auto first = kindle::requestSleepFrame(surface);
    if (kindle::displayFlushAllowed(surface)) {
        std::fputs("A pending ordinary flush can overwrite the sleep frame.\n", stderr);
        return 1;
    }
    kindle::sleepFramePainted(surface, first);
    QObject dialog;
    if (kindle::displayFlushAllowed(dialog, &surface)) {
        std::fputs("A native dialog can overwrite the pending sleep frame.\n", stderr);
        return 1;
    }
    if (!kindle::displayFlushAllowed(surface))
        return 1;
    kindle::sleepFramePresented(surface, first);
    if (kindle::displayFlushAllowed(dialog, &surface))
        return 1;
    if (kindle::displayFlushAllowed(surface)) {
        std::fputs("Display did not freeze after submitting the sleep frame.\n", stderr);
        return 1;
    }
    const auto cover = kindle::requestSleepFrame(surface);
    kindle::sleepFramePainted(surface, first);
    if (kindle::displayFlushAllowed(surface))
        return 1;
    kindle::sleepFramePainted(surface, cover);
    if (!kindle::displayFlushAllowed(surface))
        return 1;
    kindle::sleepFramePresented(surface, cover);
    kindle::wakeDisplay(surface);
    if (!kindle::displayFlushAllowed(surface) || !kindle::displayFlushAllowed(dialog, &surface))
        return 1;
    const auto next = kindle::requestSleepFrame(surface);
    kindle::sleepFramePainted(surface, cover);
    if (kindle::displayFlushAllowed(surface)) {
        std::fputs("A stale sleep paint survived wake and a new sleep cycle.\n", stderr);
        return 1;
    }
    kindle::sleepFramePainted(surface, next);
    if (!kindle::displayFlushAllowed(surface))
        return 1;
    kindle::sleepFramePresented(surface, cover);
    if (!kindle::displayFlushAllowed(surface)) {
        std::fputs("A late completion acknowledged a different sleep frame.\n", stderr);
        return 1;
    }
    kindle::sleepFramePresented(surface, next);
    if (kindle::displayFlushAllowed(surface))
        return 1;
    std::puts("Sleep frame handshake passed.");
    return 0;
}
