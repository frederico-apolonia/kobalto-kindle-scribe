#include "window.h"
#include "services.h"
#include "device.h"
#include "pointer_cancellation.h"
#include "qpa/sleep_frame.h"
#include "hosts/shared/canvas.h"
#include "hosts/shared/library_sleep_frame.h"
#include "hosts/shared/library_progress.h"
#include "hosts/shared/start_screen.h"
#include "app/library/library_view.h"
#include "app/reader/annotations/annotation_exporter.h"
#include "library/scanner.h"
#include "model/sleep_settings.h"
#include "platform/api/reader_refresh.h"
#include "storage/reader_storage.h"
#include "support/strings.h"
#include <QApplication>
#include <QCloseEvent>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QLabel>
#include <QStackedWidget>
#include <QTime>
#include <QVBoxLayout>
#include <QWindow>
#include <utility>

namespace kobalt::kindle {
namespace {
class SleepView final : public QLabel
{
public:
    explicit SleepView(QWidget *parent) : QLabel(parent) { }

    void paintEvent(QPaintEvent *event) override
    {
        auto *surface = parentWidget()->windowHandle();
        const auto generation =
                surface ? surface->property("kobalt.sleepRequested").toULongLong() : 0;
        QLabel::paintEvent(event);
        if (surface)
            ::kindle::sleepFramePainted(*surface, generation);
    }
};
} // namespace

Window::Window(storage::Paths paths, EngineFontInputs fonts, QString placeholder, QString root)
    : device(makeDevice()),
      paths(paths),
      controller(
              paths, std::move(fonts), std::move(placeholder),
              [host = readerServices(device, paths.directory),
               exports = paths.directory + QStringLiteral("/exports")] {
                  auto services = host;
                  services.integrations.annotationExporter = [exports](QWidget *widget) {
                      return reader::directoryAnnotationExporter(widget, exports);
                  };
                  return services;
              },
              [](Qt::ScreenOrientation) {}),
      store(paths.directory, std::make_shared<library::LocalSource>()),
      libraryRoot(QFileInfo(root).absoluteFilePath())
{
    setWindowTitle(QStringLiteral("Kobalto"));
    QPalette colors;
    colors.setColor(QPalette::Window, Qt::white);
    colors.setColor(QPalette::WindowText, Qt::black);
    colors.setColor(QPalette::Base, Qt::white);
    colors.setColor(QPalette::Text, Qt::black);
    setPalette(colors);
    setAutoFillBackground(true);
    controller.setDocumentCacheDirectory(paths.documentCache());
    controller.setUserDictionaryDirectory(userDictionaries(paths.directory));
    new PointerCancellation(this);
    // platform::requestRefresh() and the display plugin find the window by this name.
    setObjectName("kindleWindow");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    stack = new QStackedWidget(this);
    layout->addWidget(stack, 1);
    sleepView = new SleepView(this);
    sleepView->setObjectName("kindleSleepView");
    sleepView->setScaledContents(true);
    sleepView->hide();
    retirementView = new QLabel(this);
    retirementView->setObjectName("kindleRetirementView");
    retirementView->setScaledContents(true);
    retirementView->hide();
    connect(device.get(), &Device::sleepingChanged, this, &Window::sleepingChanged);
    connect(device.get(), &Device::sleepFrameChanged, this, &Window::updateSleepView);
    connect(device.get(), &Device::batteryChanged, this, &Window::refreshLibrarySleepBattery);
    qApp->installEventFilter(this);
    // Start scanning before the first paint to avoid showing "Add your first
    // book" while the documents folder still has unread entries.
    const QFileInfo folder(libraryRoot);
    const bool available = folder.isDir();
    if (available) {
        if (!store.index().hasFolder(libraryRoot))
            store.addFolder({ libraryRoot, folder.fileName() });
        else if (store.index().settings.checkAtStart)
            store.scan();
    }
    const auto host = readerServices(device, paths.directory);
    // Books come from the documents folder only: no document pickers, so the library offers a rescan instead.
    // There is no back key: the library's More sheet offers Exit.
    start = new shell::StartScreen(host.display.presentation, store, {}, stack, libraryRoot,
                                   QGraphicsItem::NoCache);
    start->setLibraryExitAction([this] { close(); });
    start->setKeyboardFactory(host.integrations.keyboard);
    start->applyLibraryTheme(controller.preferences(), controller.fontSources());
    installLibrarySettings();
    canvas = new shell::WidgetCanvas(stack, QGraphicsItem::NoCache);
    canvas->setObjectName("kindleReaderCanvas");
    stack->addWidget(start);
    stack->addWidget(canvas);
    platform::setReaderRefreshWindow(this);
    canvas->viewportResized = [this] { canvas->fitContent(); };
    canvas->framePainted = [this](const QRegion &) {
        // The reader asks for a cleanup of the frame just painted; the plugin's flush of it consumes the mark.
        auto *reader = controller.window();
        if (reader && windowHandle() && platform::takeReaderRefresh(reader).clean)
            windowHandle()->setProperty("kobalt.fullRefresh", true);
    };
    if (qEnvironmentVariableIntValue("KOBALT_KINDLE_TRACE")) {
        const auto battery = device->battery();
        qInfo() << "kindle battery" << battery.percent << "charging" << battery.charging << "full"
                << battery.fullyCharged;
    }
    connect(start, &shell::StartScreen::bookRequested, this,
            [this](const QString &key) { openBook(key); });
    connect(start, &shell::StartScreen::passageRequested, this, &Window::openBook);
    start->bindOpening(controller, [this] { closeBook(); });
    // Books stay where they are: removing one only forgets it.
    connect(start, &shell::StartScreen::removeBookRequested, &store, &library::Store::removeBook);
    connect(start, &shell::StartScreen::markUnreadRequested, this, [this](const QString &key) {
        if (controller.resetBook(key))
            store.setMark(key, library::Book::Mark::Unread);
        else
            start->showLibraryError(
                    tr("The book's reading settings and position could not be reset."));
    });
    connect(&controller, &ReaderLifecycleController::exitRequested, this, &Window::closeBook);
    connect(start, &shell::StartScreen::openingPresented, this, [this] {
        retirementView->hide();
        retirementView->clear();
    });
    connect(&controller, &ReaderLifecycleController::opened, this, [this] {
        const auto &path = controller.path();
        if (store.index().books.contains(path)) {
            openedKey = path;
            store.setOpened(openedKey);
        }
        controller.enableRecentBooks(store);
        auto *reader = controller.window();
        canvas->setContent(reader, true, 1.0);
        setPalette(reader->palette());
        stack->setCurrentWidget(canvas);
        canvas->fitContent();
        start->releaseOpening();
        reader->show();
        setUpdatesEnabled(true);
        retirementView->hide();
        retirementView->clear();
        reader->checkpoint();
        if (device->sleeping())
            sleepReader();
        platform::requestRefresh(this, platform::RefreshIntent::CleanPage);
        qInfo() << "Kobalt frame ready";
        emit bookOpened();
    });
    connect(&controller, &ReaderLifecycleController::failed, this, [this](const QString &error) {
        failed = true;
        retirementView->hide();
        retirementView->clear();
        setPalette(start->palette());
        start->showLibraryError(error);
        stack->setCurrentWidget(start);
        qWarning() << "Kobalt reader error:" << error;
        emit bookFailed(error);
    });
    connect(&controller, &ReaderLifecycleController::retiring, this, [this] {
        if (stack->currentWidget() != canvas || !controller.window())
            return;
        // Reader destruction precedes asynchronous engine/resource cleanup.
        // Retain its visible frame until the Library can replace it.
        retirementView->setPixmap(grab());
        retirementView->setGeometry(rect());
        retirementView->show();
        retirementView->raise();
        if (device->sleeping())
            sleepView->raise();
    });
    connect(&controller, &ReaderLifecycleController::closed, this, [this] {
        shell::recordLibraryProgress(controller, store, openedKey);
        setPalette(start->palette());
        start->applyLibraryTheme(controller.preferences(), controller.fontSources());
        const auto recent = controller.takeRecentBook(store);
        if (!closing && !device->sleeping() && !recent.isEmpty()) {
            openBook(recent);
            return;
        }
        if (!closing)
            controller.prepareReaderControls(readerPixels());
        if (!failed)
            start->showLibrary();
        stack->setCurrentWidget(start);
        this->layout()->activate();
        retirementView->hide();
        retirementView->setPixmap({});
        if (device->sleeping())
            updateSleepView();
        platform::requestRefresh(this, platform::RefreshIntent::CleanPage);
        repaint();
        emit bookClosed();
        if (closing)
            close();
    });
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state != Qt::ApplicationActive && controller.window())
                    controller.window()->checkpoint();
            });
    QTimer::singleShot(0, this, [this, available] {
        controller.prepareReaderControls(readerPixels());
        if (!available)
            start->showLibraryError(tr("Library folder %1 does not exist.").arg(libraryRoot));
    });
}

Window::~Window()
{
    qApp->removeEventFilter(this);
    platform::setReaderRefreshWindow(nullptr);
    // The start screen's destructor disconnects Store callbacks.
    delete stack;
}

void Window::startDeviceLifecycle()
{
    device->startLifecycle();
}

void Window::simulatePowerEvent(const QByteArray &line)
{
    device->simulatePowerEvent(line);
}
#ifdef KOBALT_KINDLE_NATIVE_TESTING
void Window::simulateBattery(int percent, bool charging)
{
    device->simulateBattery(percent, charging);
}
#endif

void Window::editPreferences(const std::function<void(QJsonObject &)> &edit)
{
    const auto path = paths.preferences();
    const auto saved = storage::readPreferences(path);
    if (saved.status != storage::ReadStatus::Ok && saved.status != storage::ReadStatus::Missing) {
        qWarning() << "Kobalt: the preferences file is unreadable, so a setting was not changed";
        return;
    }
    auto next = saved.object;
    edit(next);
    if (!storage::writePreferences(path, next))
        qWarning() << "Kobalt: could not save a setting";
}

// The library's header shows the clock and battery. Its Settings page shows the front light, and the choices that
// every book follows and a book's own settings also offer: dark mode and the sleep screen.
void Window::installLibrarySettings()
{
    const auto host = readerServices(device, paths.directory);
    const library::LibraryView::HeaderStatusSource status = [clock = host.lifecycle.clock,
                                                             battery = host.hardware.battery] {
        const auto level = battery();
        return library::LibraryView::HeaderStatus{ clock(), level.percent, level.charging };
    };
    using Option = library::LibraryView::HostOption;
    QVector<Option> options;
    options.append(
            { "dark",
              strings::get("settings.dark_mode"),
              strings::get("settings.dark_mode_subtitle"),
              {},
              {},
              [this] { return controller.preferences().value("dark_mode").toBool(false) ? 1 : 0; },
              [this](int on) {
                  editPreferences(
                          [on](QJsonObject &preferences) { preferences["dark_mode"] = on != 0; });
                  start->applyLibraryTheme(controller.preferences(), controller.fontSources());
              } });
    // The design decides the backdrop and the status as well. Every design but Overlay is offered: that one needs
    // PNG folders the Kindle host does not provide. The reader's own settings show previews.
    QVector<sleep::Design> designs;
    QStringList names, details;
    for (const auto design : sleep::designs) {
        if (design == sleep::Design::Overlay)
            continue;
        const bool stock = design == sleep::Design::Stock;
        designs.append(design);
        names << (stock ? tr("Page as it is")
                        : strings::get(QStringLiteral("sleep.design_%1")
                                               .arg(sleep::value(design))
                                               .toLatin1()
                                               .constData()));
        details << (stock ? tr("The page stays on the screen while the device sleeps.")
                          : QString());
    }
    options.append(
            { "sleep", strings::get("settings.sleep_screen"),
              tr("What the screen shows while the device sleeps. A book's settings preview the designs."),
              names, details,
              [this, designs] {
                  const int index = designs.indexOf(sleep::design(controller.preferences()));
                  return index < 0 ? 0 : index;
              },
              [this, designs](int index) {
                  if (index < 0 || index >= designs.size())
                      return;
                  editPreferences([design = designs[index]](QJsonObject &preferences) {
                      sleep::setDesign(preferences, design);
                      preferences.remove("kobalt_sleep_screen");
                  });
              } });
    // The hook runs for every library view the start screen builds, so a rebuild at a new text size keeps these.
    start->setLibraryHook(
            [status, options, light = host.hardware.light](library::LibraryView &view) {
                view.setStatus(status);
                view.setHostSettings(options, light);
            });
}

// The last read book's sleep screen in the chosen design with the current battery; null when the design is the
// page as it is.
QImage Window::librarySleepFrame(const BatteryStatus &battery) const
{
    return shell::librarySleepFrame(controller, store, size(), battery,
                                    QTime::currentTime().toString("HH:mm"), false);
}

// The frame is painted and flushed before this returns: the device may suspend right after.
void Window::updateSleepView()
{
    if (!device->sleeping() || !windowHandle())
        return;
    QImage frame;
    if (stack->currentWidget() != start) {
        frame = device->sleepFrame();
    } else if (!closing && sleep::mode(controller.preferences()) != sleep::Mode::Stock) {
        sleepBattery = device->battery();
        frame = librarySleepFrame(sleepBattery);
    }
    // Without a picture the panel keeps the page it shows.
    if (frame.isNull())
        return;
    ::kindle::requestSleepFrame(*windowHandle());
    sleepView->setGeometry(rect());
    sleepView->setPixmap(QPixmap::fromImage(frame));
    sleepView->show();
    sleepView->raise();
    repaint();
}

// The library's sleep screen follows the charger: charging shows the level. An open book redraws its own.
void Window::refreshLibrarySleepBattery()
{
    if (!device->sleeping() || controller.window() || sleepView->isHidden())
        return;
    const auto battery = device->battery();
    const bool charging = battery.charging || battery.fullyCharged;
    if (battery.charging == sleepBattery.charging
        && battery.fullyCharged == sleepBattery.fullyCharged
        && (!charging || battery.percent == sleepBattery.percent))
        return;
    updateSleepView();
}

// The reader saves its place, syncs and builds its sleep image (cover or dimmed page, with progress and battery),
// then hands the screen to it. "Page as it is" skips only the handoff; so does any state the reader will not
// capture (a dialog open, a preview), which leaves the page as it is.
void Window::sleepReader()
{
    auto *reader = controller.window();
    // A book still opening has a reader that is not in the canvas yet. Waking it would show it
    // as a window of its own.
    if (!reader || !reader->isVisible())
        return;
    sleptReader = reader;
    reader->sleepReader();
    if (sleep::mode(controller.preferences()) != sleep::Mode::Stock)
        reader->sleepViewReady();
}

void Window::sleepingChanged(bool sleeping)
{
    if (windowHandle()) {
        windowHandle()->setProperty("kobalt.inputBlocked", sleeping);
        QEvent cancel(QEvent::UngrabMouse);
        QCoreApplication::sendEvent(windowHandle(), &cancel);
    }
    if (sleeping) {
        // Freeze the panel first: only the sleep picture may reach it now.
        if (windowHandle())
            ::kindle::requestSleepFrame(*windowHandle());
        if (controller.window())
            sleepReader();
        else
            updateSleepView();
        return;
    }
    if (windowHandle())
        ::kindle::wakeDisplay(*windowHandle());
    // The clock the library shows stopped while the device slept.
    start->library()->refreshStatus();
    sleepView->hide();
    sleepView->clear();
    device->setSleepFrame({});
    // Only wake the reader that was put to sleep.
    auto *reader = std::exchange(sleptReader, nullptr).data();
    if (reader && reader == controller.window()) {
        reader->prepareWake();
        reader->wakeReader();
    }
    platform::requestRefresh(this, platform::RefreshIntent::CleanPage);
    update();
}

bool Window::libraryContains(const QString &path) const
{
    return store.index().books.contains(QFileInfo(path).absoluteFilePath());
}

QSize Window::readerPixels() const
{
    // The hidden canvas has not received its first resize yet. Open at the
    // space allocated to it, rather than paginating at its default size.
    const auto size = stack->contentsRect().size();
    const auto dpr = canvas->devicePixelRatioF();
    return { qRound(size.width() * dpr), qRound(size.height() * dpr) };
}

void Window::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    retirementView->setGeometry(rect());
    updateSleepView();
}

void Window::openBook(const QString &path, const QString &position, const QString &fingerprint)
{
    if (closing || !controller.idle())
        return;
    const auto absolute = QFileInfo(path).absoluteFilePath();
    if (!store.index().books.contains(absolute))
        store.addBook(absolute);
    failed = false;
    using Origin = shell::StartScreen::Origin;
    start->showOpening(absolute, retirementView->isVisible() ? Origin::HeldFrame : Origin::Library);
    stack->setCurrentWidget(start);
    // Use the allocated reading area before the hidden canvas is first shown.
    layout()->activate();
    controller.open(absolute, readerPixels(), {}, false, position, start->openingThumbnail(),
                    fingerprint);
}

void Window::closeBook()
{
    controller.close();
}

void Window::closeEvent(QCloseEvent *event)
{
    if (controller.idle()) {
        closing = true;
        store.save();
        event->accept();
        return;
    }
    event->ignore();
    if (!std::exchange(closing, true))
        controller.close();
}

bool Window::eventFilter(QObject *object, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick
        || event->type() == QEvent::MouseMove || event->type() == QEvent::TouchBegin
        || event->type() == QEvent::TouchUpdate || event->type() == QEvent::TouchEnd) {
        if (device->sleeping())
            return true;
    }
    auto *reader = controller.window();
    if (reader && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        auto *widget = qobject_cast<QWidget *>(object);
        // Proxy resize can leave newly created children with an inherited disabled-update flag, which keeps them
        // from ever painting (search results showed only their last row).
        if (widget && (widget == reader || reader->isAncestorOf(widget)))
            shell::deferChildUpdateRepair(this, layoutRepairPending,
                                          [this]() -> QWidget * { return controller.window(); });
    }
    return QWidget::eventFilter(object, event);
}
} // namespace kobalt::kindle
