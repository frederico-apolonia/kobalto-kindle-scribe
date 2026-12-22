#include "hosts/shared/canvas.h"
#include "hosts/shared/library_progress.h"
#include "hosts/shared/library_sleep_frame.h"
#include "hosts/shared/reader_lifecycle_controller.h"
#include "hosts/shared/start_screen.h"
#include "lifecycle.h"
#include "light_device.h"
#include "services.h"
#include "sleep_screen.h"
#include "assets/assets.h"
#include "assets/bundled_fonts.h"
#include "app/library/library_view.h"
#include "ui/style/fonts.h"
#include "library/library_store.h"
#include "library/scanner.h"
#include "support/reading_density.h"
#include "model/sleep_settings.h"
#include "render/sleep_paint.h"
#include "storage/reader_storage.h"
#include "app/reader/annotations/annotation_exporter.h"
#include "support/diagnostics.h"
#include "support/strings.h"
#include <QAbstractButton>
#include <QApplication>
#include <QCloseEvent>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QEvent>
#include <QJsonObject>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QStackedLayout>
#include <QTimer>
#include <execinfo.h>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unistd.h>
#include <utility>
#include <iterator>

using namespace kobalt;
namespace {
// Everything Kobalt owns lives under one folder on the user volume. Books are only read, from /mnt/us/documents.
QString homeFolder() {
    return qEnvironmentVariable("KOBALT_HOME", QStringLiteral("/mnt/us/kobalt"));
}
QString libraryFolder() {
    return qEnvironmentVariable("KOBALT_LIBRARY", QStringLiteral("/mnt/us/documents"));
}

// Test hook (KOBALT_KINDLE_TRACE=1): log every touch and mouse event the application receives.
class Trace final : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject *object, QEvent *event) override {
        switch (event->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::TabletPress:
        case QEvent::TabletRelease:
            if (++count <= 3000)
                qInfo() << "trace:" << event->type() << object->metaObject()->className()
                        << (object->objectName().isEmpty() ? "" : object->objectName());
            break;
        default:
            break;
        }
        return false;
    }

private:
    int count = 0;
};

class Window : public QWidget {
public:
    Window(EngineFontInputs fonts, QString placeholder, std::shared_ptr<kindle::LightDevice> light)
        : sleepScreen(new kindle::SleepScreen(this)),
          controller(storage::Paths{homeFolder() + "/state/config"}, std::move(fonts), std::move(placeholder),
                     [this, light] { return kindle::readerServices(light, sleepScreen, configFolder()); },
                     [](Qt::ScreenOrientation) {}),
          store(configFolder(), std::make_shared<library::LocalSource>()) {
        setWindowTitle("Kobalto");
        QPalette colors;
        colors.setColor(QPalette::Window, Qt::white);
        colors.setColor(QPalette::WindowText, Qt::black);
        colors.setColor(QPalette::Base, Qt::white);
        colors.setColor(QPalette::Text, Qt::black);
        setPalette(colors);
        setAutoFillBackground(true);
        layout = new QStackedLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        controller.setDocumentCacheDirectory(storage::Paths{configFolder()}.documentCache());
        controller.setUserDictionaryDirectory(QDir::cleanPath(QDir(configFolder()).absoluteFilePath("../dictionaries")));
        const auto host = kindle::readerServices(light, sleepScreen, configFolder());
        // Books come from the documents folder only: no document pickers, so the library offers a rescan instead.
        // There is no back key: the library's More sheet offers Exit.
        start = new shell::StartScreen(host.display.presentation, store, {}, this, libraryFolder(), QGraphicsItem::NoCache);
        start->setKeyboardFactory(host.integrations.keyboard);
        start->applyLibraryTheme(controller.preferences(), controller.fontSources());
        start->setLibraryExitAction([this] { close(); });
        installLibrarySettings(light);
        canvas = new shell::WidgetCanvas(this, QGraphicsItem::NoCache);
        layout->addWidget(start);
        layout->addWidget(canvas);
        canvas->viewportResized = [this] { canvas->fitContent(); };
        if (qEnvironmentVariableIntValue("KOBALT_KINDLE_TRACE")) {
            const auto battery = host.hardware.battery();
            qInfo() << "kindle battery" << battery.percent << "charging" << battery.charging << "full" << battery.fullyCharged;
        }
        // Tells the display plugin that this process paints the sleep picture: it waits for it before pausing.
        qApp->setProperty("kindlefb_sleep_screen", true);
        qApp->installEventFilter(this);
        connect(start, &shell::StartScreen::bookRequested, this, [this](const QString &key) { openBook(key); });
        connect(start, &shell::StartScreen::passageRequested, this, [this](const QString &key) { openBook(key); });
        start->bindOpening(controller, [this] { controller.close(); });
        connect(&controller, &ReaderLifecycleController::exitRequested, this, [this] { controller.close(); });
        connect(start, &shell::StartScreen::markUnreadRequested, this, [this](const QString &key) {
            if (controller.resetBook(key))
                store.setMark(key, library::Book::Mark::Unread);
            else
                start->showLibraryError(tr("The book's reading settings and position could not be reset."));
        });
        // Books stay where they are: removing one only forgets it, and folders are fixed to the documents folder.
        connect(start, &shell::StartScreen::removeBookRequested, this, [this](const QString &key) {
            store.removeBook(key);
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
            layout->setCurrentWidget(canvas);
            canvas->fitContent();
            start->releaseOpening();
            reader->show();
            setUpdatesEnabled(true);
            reader->checkpoint();
            qInfo() << "Kobalt frame ready";
        });
        connect(&controller, &ReaderLifecycleController::failed, this, [this](const QString &error) {
            failed = true;
            setPalette(start->palette());
            start->showLibraryError(error);
            layout->setCurrentWidget(start);
            qWarning() << "Kobalt reader error:" << error;
        });
        connect(&controller, &ReaderLifecycleController::closed, this, [this] {
            shell::recordLibraryProgress(controller, store, openedKey);
            setPalette(start->palette());
            start->applyLibraryTheme(controller.preferences(), controller.fontSources());
            const auto recent = controller.takeRecentBook(store);
            if (!closing && !recent.isEmpty()) {
                openBook(recent);
                return;
            }
            if (!closing)
                controller.prepareReaderControls(pixels());
            if (!failed)
                start->showLibrary();
            layout->setCurrentWidget(start);
            if (closing) {
                QCoreApplication::quit();
            }
        });
        connect(&lifecycle, &kindle::Lifecycle::goingToSleep, this, [this](int) { enterSleep(); });
        connect(&lifecycle, &kindle::Lifecycle::wokeUp, this, [this](int) { leaveSleep(); });
        connect(&lifecycle, &kindle::Lifecycle::resumed, this, [this](int) { refreshSleepBattery(); });
        // The gauge needs a moment to follow the charger, and a loose cable can plug and unplug several times.
        auto *chargerSettled = new QTimer(this);
        chargerSettled->setSingleShot(true);
        chargerSettled->setInterval(1500);
        connect(chargerSettled, &QTimer::timeout, this, [this] { refreshSleepBattery(); });
        connect(&lifecycle, &kindle::Lifecycle::chargerChanged, chargerSettled, [chargerSettled] { chargerSettled->start(); });
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive && controller.window())
                controller.window()->checkpoint();
        });
        // Start scanning before the first paint, so the library never shows "Add your first book" while the folder
        // still has unread entries.
        const QFileInfo documents(libraryFolder());
        if (documents.isDir()) {
            if (!store.index().hasFolder(libraryFolder()))
                store.addFolder({libraryFolder(), documents.fileName()});
            else if (store.index().settings.checkAtStart)
                store.scan();
        }
        QTimer::singleShot(0, this, [this] { controller.prepareReaderControls(pixels()); });
        // Test hook: KOBALT_KINDLE_TLSCHECK=<url> fetches the URL once, logs the TLS library, the CA count, the result and
        // any certificate errors, then exits.
        if (const auto url = qEnvironmentVariable("KOBALT_KINDLE_TLSCHECK"); !url.isEmpty())
            QTimer::singleShot(1500, this, [url] {
                qInfo() << "tls: supported" << QSslSocket::supportsSsl() << QSslSocket::sslLibraryVersionString()
                        << "system CAs" << QSslConfiguration::defaultConfiguration().systemCaCertificates().size();
                auto *network = new QNetworkAccessManager;
                auto *reply = network->get(QNetworkRequest(QUrl(url)));
                QObject::connect(reply, &QNetworkReply::sslErrors, reply, [](const QList<QSslError> &errors) {
                    for (const auto &error : errors)
                        qInfo() << "tls: certificate error" << error.errorString();
                });
                QObject::connect(reply, &QNetworkReply::finished, reply, [reply] {
                    qInfo() << "tls: finished" << reply->error() << reply->errorString() << "http"
                            << reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() << "bytes"
                            << reply->bytesAvailable();
                    QCoreApplication::exit(0);
                });
            });
        // Test hook: KOBALT_KINDLE_CLICK="<ms>:<object name>[,<ms>:<object name>...]" taps the visible button with that
        // object name at each time, as a finger would. Names are the ones the widgets carry, such as libraryMore. A
        // name that starts with * is clicked even while hidden (the reader's toolbar is hidden until a tap opens it).
        for (const auto &step : qEnvironmentVariable("KOBALT_KINDLE_CLICK").split(',', Qt::SkipEmptyParts)) {
            const auto parts = step.split(':');
            if (parts.size() != 2)
                continue;
            QTimer::singleShot(parts[0].toInt(), this, [target = parts[1]] {
                const bool hidden = target.startsWith('*');
                const QString name = hidden ? target.mid(1) : target;
                for (auto *widget : QApplication::allWidgets())
                    if (auto *button = qobject_cast<QAbstractButton *>(widget);
                        button && button->objectName() == name && (hidden || button->isVisible()))
                        button->click();
            });
        }
        // Test hook: KOBALT_KINDLE_CLOSE=<ms> closes the open book that long after start, as the back button does.
        if (const int closeAfter = qEnvironmentVariableIntValue("KOBALT_KINDLE_CLOSE"); closeAfter > 0)
            QTimer::singleShot(closeAfter, this, [this] {
                if (auto *reader = controller.window())
                    reader->close();
            });
        // Test hook: KOBALT_KINDLE_SLEEP="<ms>[,<ms>]" runs the sleep path that long after start, and the wake path at
        // the second time, without a power event.
        const auto sleepTimes = qEnvironmentVariable("KOBALT_KINDLE_SLEEP").split(',', Qt::SkipEmptyParts);
        if (!sleepTimes.isEmpty())
            QTimer::singleShot(sleepTimes[0].toInt(), this, [this] { enterSleep(); });
        if (sleepTimes.size() > 1)
            QTimer::singleShot(sleepTimes[1].toInt(), this, [this] { leaveSleep(); });
        const auto autoOpen = qEnvironmentVariable("KOBALT_KINDLE_OPEN");
        if (!autoOpen.isEmpty())
            QTimer::singleShot(3000, this, [this, autoOpen] { openBook(autoOpen); });
    }

private:
    // Declared first: the reader's services are built from it, and a reader may be opened at any time.
    kindle::SleepScreen *sleepScreen = nullptr;
    ReaderLifecycleController controller;
    library::Store store;
    kindle::Lifecycle lifecycle;
    QStackedLayout *layout;
    shell::StartScreen *start;
    shell::WidgetCanvas *canvas;
    QString openedKey;
    bool closing = false, failed = false, layoutRepairPending = false, asleep = false;
    // The battery state the library's sleep screen shows.
    BatteryStatus sleepBattery;
    static QString configFolder() {
        return homeFolder() + "/state/config";
    }
    // A change to the file that every book's settings share. The rest of the file stays as it was.
    void editPreferences(const std::function<void(QJsonObject &)> &edit) {
        const auto path = storage::Paths{homeFolder() + "/state/config"}.preferences();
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
    void installLibrarySettings(const std::shared_ptr<kindle::LightDevice> &light) {
        const auto host = kindle::readerServices(light, sleepScreen, configFolder());
        const library::LibraryView::HeaderStatusSource status = [clock = host.lifecycle.clock, battery = host.hardware.battery] {
            const auto level = battery();
            return library::LibraryView::HeaderStatus{clock(), level.percent, level.charging};
        };
        using Option = library::LibraryView::HostOption;
        QVector<Option> options;
        options.append({"dark", strings::get("settings.dark_mode"), strings::get("settings.dark_mode_subtitle"), {}, {},
                        [this] { return controller.preferences().value("dark_mode").toBool(false) ? 1 : 0; },
                        [this](int on) {
                            editPreferences([on](QJsonObject &preferences) { preferences["dark_mode"] = on != 0; });
                            start->applyLibraryTheme(controller.preferences(), controller.fontSources());
                        }});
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
                            : strings::get(QStringLiteral("sleep.design_%1").arg(sleep::value(design)).toLatin1().constData()));
            details << (stock ? tr("The page stays on the screen while the device sleeps.") : QString());
        }
        options.append({"sleep", strings::get("settings.sleep_screen"),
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
                        }});
        // The hook runs for every library view the start screen builds, so a rebuild at a new text size keeps these.
        start->setLibraryHook([status, options, light = host.hardware.light](library::LibraryView &view) {
            view.setStatus(status);
            view.setHostSettings(options, light);
        });
    }
    QSize pixels() const {
        if (canvas->isVisible())
            return canvas->pixelSize();
        const auto area = contentsRect().size();
        return {qRound(area.width() * devicePixelRatioF()), qRound(area.height() * devicePixelRatioF())};
    }
    // The kernel resumed for a moment while the sleep screen is up, for a timer or because the charger was plugged in
    // or removed. The screen saver stays, but its battery status must follow: charging shows the level.
    void refreshSleepBattery() {
        if (!asleep)
            return;
        if (controller.window()) {
            kindle::notifyBatteryObservers();
            return;
        }
        const auto battery = kindle::batteryStatus();
        const bool charging = battery.charging || battery.fullyCharged;
        if (battery.charging == sleepBattery.charging && battery.fullyCharged == sleepBattery.fullyCharged &&
            (!charging || battery.percent == sleepBattery.percent))
            return;
        sleepBattery = battery;
        sleepScreen->refresh(libraryPicture(battery), rect());
    }
    // The reader saves its place and builds its sleep image (cover or dimmed page, with progress and battery), then
    // hands the screen to it. The first choice, or any state the reader will not capture (a dialog open, a preview),
    // leaves the page as it is.
    void enterSleep() {
        auto *reader = controller.window();
        if (asleep)
            return;
        if (!reader) {
            // No book open: the library is showing. Opening or closing a book leaves the screen as it is.
            const auto preferences = controller.preferences();
            const auto mode = sleep::mode(preferences);
            const auto battery = kindle::batteryStatus();
            if (mode != sleep::Mode::Stock && start->isVisible() && !closing &&
                sleepScreen->present(libraryPicture(battery))) {
                sleepBattery = battery;
                asleep = true;
            }
            return;
        }
        const auto mode = sleep::mode(controller.preferences());
        if (!reader->isVisible())
            return;
        reader->checkpoint();
        if (mode == sleep::Mode::Stock)
            return;
        reader->sleepReader();
        reader->sleepViewReady();
        if (sleepScreen->presented()) {
            asleep = true;
            return;
        }
        // No image: put the reader back as it was.
        reader->wakeReader();
    }
    void leaveSleep() {
        auto *reader = controller.window();
        // The clock the library shows stopped while the device slept.
        start->library()->refreshStatus();
        if (!asleep)
            return;
        asleep = false;
        if (!reader) {
            sleepScreen->clear();
            return;
        }
        reader->prepareWake();
        reader->wakeReader();
    }
    // The last read book's sleep screen in the chosen design with the current battery, as the Kobo home screen
    // shows it; null when the design is the page as it is.
    QImage libraryPicture(const BatteryStatus &battery) const {
        return shell::librarySleepFrame(controller, store, size(), battery, QTime::currentTime().toString("HH:mm"),
                                        false);
    }
    void openBook(const QString &path) {
        if (closing || !controller.idle())
            return;
        const auto key = QFileInfo(path).absoluteFilePath();
        if (!store.index().books.contains(key))
            store.addBook(key);
        failed = false;
        start->showOpening(key, shell::StartScreen::Origin::Library);
        layout->setCurrentWidget(start);
        controller.open(key, pixels());
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        auto *reader = controller.window();
        if (reader && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
            auto *widget = qobject_cast<QWidget *>(watched);
            if (widget && (widget == reader || reader->isAncestorOf(widget)) && !layoutRepairPending) {
                layoutRepairPending = true;
                QTimer::singleShot(0, this, [this] {
                    layoutRepairPending = false;
                    auto *reader = controller.window();
                    if (!reader)
                        return;
                    // Proxy resize can leave newly created children with an inherited disabled-update flag, which
                    // keeps them from ever painting (search results showed only their last row). Explicit disables stay.
                    for (auto *child : reader->findChildren<QWidget *>())
                        if (!child->updatesEnabled() && !child->testAttribute(Qt::WA_ForceUpdatesDisabled) &&
                            child->parentWidget() && child->parentWidget()->updatesEnabled())
                            child->setUpdatesEnabled(true);
                });
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    void closeEvent(QCloseEvent *event) override {
        if (closing && controller.idle()) {
            event->accept();
            return;
        }
        event->ignore();
        if (closing)
            return;
        if (start->dismissModal())
            return;
        if (auto *reader = controller.window()) {
            reader->close();
            return;
        }
        if (!controller.idle()) {
            controller.close();
            return;
        }
        closing = true;
        controller.close();
        QCoreApplication::quit();
    }
};
}
// A crash on the device leaves nothing but an exit code. Print the faulting address and the raw stack, with the
// module map so the frames can be resolved against the unstripped build. Runs on its own stack so an overflow reports too.
static void crashHandler(int signal, siginfo_t *info, void *) {
    char head[96];
    const int length = snprintf(head, sizeof head, "kobalt: fatal signal %d at %p\n", signal, info->si_addr);
    if (length > 0)
        (void)!write(2, head, size_t(length));
    void *frames[48];
    backtrace_symbols_fd(frames, backtrace(frames, 48), 2);
    FILE *maps = fopen("/proc/self/maps", "r");
    char line[256];
    while (maps && fgets(line, sizeof line, maps))
        if (strstr(line, "kobalt") || strstr(line, "lib"))
            (void)!write(2, line, strlen(line));
    _exit(128 + signal);
}
static void installCrashHandler() {
    static char stack[64 * 1024];
    stack_t alternate{stack, 0, sizeof stack};
    sigaltstack(&alternate, nullptr);
    struct sigaction action {};
    action.sa_sigaction = crashHandler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (const int signal : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT})
        sigaction(signal, &action, nullptr);
}

int main(int argc, char **argv) {
    FontCopies copies;
    installCrashHandler();
    QApplication app(argc, argv);
    app.setApplicationName("Kobalt");
    app.setOrganizationName("Kobalt");
    app.setQuitOnLastWindowClosed(false);
    AssetBundle assets(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("assets"),
                       QStringLiteral(KOBALT_VERSION));
    if (!assets.available() || !ui::initializeInterfaceFonts(assets)) {
        qCritical() << "Kobalt bundled assets are unavailable";
        return 2;
    }
    for (const auto &file : bundledFontFiles(assets))
        if (QFontDatabase::addApplicationFont(file) < 0) {
            qCritical() << "Cannot register font" << file;
            return 2;
        }
    // The panel is 300 ppi. KOBALT_KINDLE_DPI scales the interface and book text together; larger is bigger.
    const int density = qBound(150, qEnvironmentVariableIntValue("KOBALT_KINDLE_DPI") ? qEnvironmentVariableIntValue("KOBALT_KINDLE_DPI") : 390, 600);
    readingPpi.store(density);
    // Books size images in CSS pixels, at 96 per inch: a 736 pixel figure is 7.7 inches. On this 10.2 inch panel at
    // the interface density that is the whole page, so CSS lengths use a lower density (KOReader's 160 by default).
    cssPpi.store(qBound(48, qEnvironmentVariableIntValue("KOBALT_KINDLE_CSS_DPI") ? qEnvironmentVariableIntValue("KOBALT_KINDLE_CSS_DPI") : 160, 600));
    // The Scribe's page is 4.6 million pixels, a little above the default cap of the sleep screens.
    sleep::maxSleepPixels.store(6 * 1024 * 1024);
    ui::setDensity(density);
    if (qEnvironmentVariableIntValue("KOBALT_KINDLE_TRACE"))
        app.installEventFilter(new Trace(&app));
    QApplication::setFont(ui::interfaceFont());
    initializeDiagnostics(homeFolder() + "/state/diagnostics");
    auto light = std::make_shared<kindle::LightDevice>();
    Window window(engineFontInputs(assets, {}, homeFolder() + "/fonts"), placeholderFontFamily(assets, copies), light);
    window.showFullScreen();
    // Test hook: leave cleanly after a number of seconds so a dry run can dump its last frame.
    const int exitAfter = qEnvironmentVariableIntValue("KOBALT_KINDLE_EXIT_AFTER");
    if (exitAfter > 0)
        QTimer::singleShot(exitAfter * 1000, &app, [] { QCoreApplication::exit(0); });
    qInfo() << "Kobalt Kindle ready";
    return app.exec();
}
