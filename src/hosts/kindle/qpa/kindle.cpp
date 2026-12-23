// Derived from Qt's minimal QPA plugin; LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only.
#include "framebuffer.h"
#include "input.h"
#include "sleep_frame.h"

#include <QtCore/QDebug>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>
#include <QtGui/private/qfreetypefontdatabase_p.h>
#include <QtGui/private/qgenericunixeventdispatcher_p.h>
#include <qpa/qplatformbackingstore.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qwindowsysteminterface.h>
#include <memory>

namespace {
// Mirrors QOffscreenWindow: a platform window owns its geometry, and the
// fullscreen/maximized states are the plugin's responsibility. Without
// setWindowState() Qt keeps the widget's default size and the first flush
// would not cover the panel.
class KindleWindow final : public QPlatformWindow
{
public:
    explicit KindleWindow(QWindow *window)
        : QPlatformWindow(window), normalGeometry(window->geometry())
    {
        if (window->windowStates() == Qt::WindowNoState)
            setGeometry(window->geometry());
        else
            setWindowState(window->windowStates());
    }

    void setGeometry(const QRect &rect) override
    {
        if (window()->windowStates() != Qt::WindowNoState)
            return;
        applyGeometry(rect);
        normalGeometry = geometry();
    }

    void setWindowState(Qt::WindowStates state) override
    {
        if (state & Qt::WindowMinimized) {
            // nothing to resize
        } else if (state & (Qt::WindowFullScreen | Qt::WindowMaximized)) {
            applyGeometry(screen()->geometry());
        } else {
            applyGeometry(normalGeometry);
        }
        QWindowSystemInterface::handleWindowStateChanged(window(), state);
    }

    void setVisible(bool visible) override
    {
        if (visible == shown)
            return;
        if (visible) {
            if (pendingGeometry) {
                pendingGeometry = false;
                QWindowSystemInterface::handleGeometryChange(window(), geometry());
            }
            QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), geometry().size()));
            QWindowSystemInterface::handleFocusWindowChanged(window(), Qt::ActiveWindowFocusReason);
        } else {
            QWindowSystemInterface::handleExposeEvent(window(), QRegion());
        }
        shown = visible;
    }

    void requestActivateWindow() override
    {
        if (shown)
            QWindowSystemInterface::handleFocusWindowChanged(window(), Qt::ActiveWindowFocusReason);
    }

private:
    void applyGeometry(const QRect &rect)
    {
        QPlatformWindow::setGeometry(rect);
        if (shown) {
            QWindowSystemInterface::handleGeometryChange(window(), rect);
            QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), rect.size()));
        } else {
            pendingGeometry = true;
        }
        qInfo().nospace() << "kindle: window geometry=" << rect.x() << ',' << rect.y() << ' '
                          << rect.width() << 'x' << rect.height();
    }

    QRect normalGeometry;
    bool shown = false;
    bool pendingGeometry = true;
};

class KindleScreen final : public QPlatformScreen
{
public:
    explicit KindleScreen(const KindleFramebuffer &framebuffer)
        : bounds(QPoint(), framebuffer.size()),
          dotsPerInch(framebuffer.dpi() > 0 ? framebuffer.dpi() : 300)
    {
        millimeters =
                QSizeF(bounds.width() * 25.4 / dotsPerInch, bounds.height() * 25.4 / dotsPerInch);
    }

    QRect geometry() const override { return bounds; }

    int depth() const override { return 32; }

    QImage::Format format() const override { return QImage::Format_ARGB32_Premultiplied; }

    QSizeF physicalSize() const override { return millimeters; }

    QDpi logicalDpi() const override { return { dotsPerInch, dotsPerInch }; }

    QDpi logicalBaseDpi() const override { return { dotsPerInch, dotsPerInch }; }

    QString name() const override { return QStringLiteral("Kindle Scribe"); }

    Qt::ScreenOrientation orientation() const override { return Qt::PortraitOrientation; }

    Qt::ScreenOrientation nativeOrientation() const override { return Qt::PortraitOrientation; }

private:
    QRect bounds;
    QSizeF millimeters;
    qreal dotsPerInch;
};

class KindleBackingStore final : public QPlatformBackingStore
{
public:
    KindleBackingStore(QWindow *window, KindleFramebuffer &framebuffer)
        : QPlatformBackingStore(window), framebuffer(framebuffer)
    {
    }

    QPaintDevice *paintDevice() override { return &image; }

    void flush(QWindow *window, const QRegion &region, const QPoint &offset) override
    {
        // The application keeps one picture on the panel while the device sleeps (sleep_frame.h). A native dialog
        // has its own backing store; it must not draw over a sleeping root surface either.
        for (auto *surface : QGuiApplication::topLevelWindows())
            if (!kindle::displayFlushAllowed(*window, surface))
                return;
        if (!kindle::displayFlushAllowed(*window))
            return;
        // The application marks the window when it wants a clean redraw. A sleep frame is always one.
        const bool sleeping = window->property("kobalt.displaySleeping").toBool();
        if (window->property("kobalt.fullRefresh").toBool() || sleeping) {
            window->setProperty("kobalt.fullRefresh", false);
            framebuffer.requestFullRefresh();
        }
        const auto sleepFrame = window->property("kobalt.sleepRequested").toULongLong();
        framebuffer.present(image, region, window->geometry().topLeft(), offset, sleeping);
        // present() waited for the panel, so the sleep picture is on it before the device suspends.
        kindle::sleepFramePresented(*window, sleepFrame);
    }

    void resize(const QSize &size, const QRegion &) override
    {
        if (image.size() != size) {
            image = QImage(size, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            qInfo().nospace() << "kindle: backing store " << size.width() << 'x' << size.height();
        }
    }

private:
    KindleFramebuffer &framebuffer;
    QImage image;
};

class KindleIntegration final : public QPlatformIntegration
{
public:
    KindleIntegration()
    {
        primary = new KindleScreen(output);
        QWindowSystemInterface::handleScreenAdded(primary);
    }

    ~KindleIntegration() override
    {
        input.reset();
        QWindowSystemInterface::handleScreenRemoved(primary);
        delete fonts;
    }

    // Qt's screen orientation is the one source of truth for pixel and input rotation: whoever turns the QScreen
    // (the application's reader-orientation policy, or the accelerometer when KOBALT_KINDLE_AUTOROTATE=1) makes the
    // plugin mirror the panel output and the pen/touch coordinates, then repaint with a flashing refresh.
    //
    // The Amazon UI turns the framebuffer (`fb0/rotate`: 3 with the device upright, 1 upside down) and the scanout turns
    // with it, so the picture must be flipped when the device is upside down at rotation 3 and when it is upright at
    // rotation 1. The touch controller does not follow: it reports in the device's own frame, so touch is flipped
    // exactly when the device is upside down. Measured on the Scribe: with the picture right for the pose, a flipped
    // touch worked at rotation 3 in both poses, and an unflipped one failed at rotation 1 with the device upside down.
    void initialize() override
    {
        QScreen *screen = primary->screen();
        const bool touchTurned = output.hardwareRotation() == 1;
        QObject::connect(screen, &QScreen::orientationChanged, screen,
                         [this, touchTurned](Qt::ScreenOrientation orientation) {
                             const bool inverted = orientation == Qt::InvertedPortraitOrientation;
                             if (!inverted && orientation != Qt::PortraitOrientation)
                                 qWarning(
                                         "kindle: orientation %d is not supported; staying upright",
                                         int(orientation));
                             output.setRotated(inverted);
                             if (input) {
                                 input->releaseAll();
                                 input->setRotated(inverted != touchTurned);
                             }
                             output.requestFullRefresh();
                             for (QWindow *window : QGuiApplication::allWindows()) {
                                 if (window->isVisible())
                                     QWindowSystemInterface::handleExposeEvent(
                                             window, QRect(QPoint(), window->size()));
                             }
                             qInfo("kindle: orientation %s, panel rotation %d",
                                   inverted ? "inverted portrait" : "portrait", inverted ? 180 : 0);
                         });
        const bool autoRotate = qEnvironmentVariableIntValue("KOBALT_KINDLE_AUTOROTATE") != 0;
        input = std::make_unique<KindleInput>(
                output.size(), [screen, autoRotate](Qt::ScreenOrientation orientation) {
                    if (autoRotate)
                        QWindowSystemInterface::handleScreenOrientationChange(screen, orientation);
                });
        input->setBaseFlip(touchTurned);
        const Qt::ScreenOrientation initial = input->startingOrientation();
        if (autoRotate && (initial == Qt::InvertedPortraitOrientation || touchTurned)) {
            const bool inverted = initial == Qt::InvertedPortraitOrientation;
            output.setRotated(inverted);
            input->setRotated(inverted != touchTurned);
            QWindowSystemInterface::handleScreenOrientationChange(screen, initial);
        }
    }

    bool hasCapability(Capability capability) const override
    {
        switch (capability) {
        case ThreadedPixmaps:
            return true;
        case MultipleWindows:
            return false;
        case RhiBasedRendering:
            return false;
        default:
            return QPlatformIntegration::hasCapability(capability);
        }
    }

    QPlatformFontDatabase *fontDatabase() const override
    {
        if (!fonts)
            fonts = new QFreeTypeFontDatabase;
        return fonts;
    }

    QPlatformWindow *createPlatformWindow(QWindow *window) const override
    {
        return new KindleWindow(window);
    }

    QPlatformBackingStore *createPlatformBackingStore(QWindow *window) const override
    {
        return new KindleBackingStore(window, output);
    }

    QAbstractEventDispatcher *createEventDispatcher() const override
    {
        return createUnixEventDispatcher();
    }

private:
    // Painting is const for Qt; the framebuffer is what it paints into.
    mutable KindleFramebuffer output;
    KindleScreen *primary = nullptr;
    std::unique_ptr<KindleInput> input;
    mutable QPlatformFontDatabase *fonts = nullptr;
};

class KindlePlugin final : public QPlatformIntegrationPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "kindle.json")
public:
    QPlatformIntegration *create(const QString &key, const QStringList &) override
    {
        return key.compare(QStringLiteral("kindle"), Qt::CaseInsensitive) == 0
                ? new KindleIntegration
                : nullptr;
    }
};

} // namespace

#include "kindle.moc"
