#include "window.h"
#include "assets/assets.h"
#include "assets/bundled_fonts.h"
#include "app/about/about_page.h"
#include "render/sleep_paint.h"
#include "ui/style/fonts.h"
#include "ui/style/scale.h"
#include "app/reader_refresh_page.h"
#include "support/reading_density.h"
#include "support/diagnostics.h"
#include "support/strings.h"
#ifdef KOBALT_KINDLE_NATIVE_TESTING
#  include "tests/integration/kindle/input_checks.h"
#  include "services.h"
#  include "device.h"
#  include "engine/engine_worker.h"
#  include <QSemaphore>
#endif
#include <QAbstractButton>
#include <QApplication>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScreen>
#include <QSocketNotifier>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTimer>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <execinfo.h>
#include <fcntl.h>
#include <memory>
#include <unistd.h>
#include <utility>

namespace {
QByteArray pageImageHash(const QImage &image)
{
    if (image.isNull())
        return {};
    // Normalize the pixel format and omit scanline padding so the comparison
    // depends on rendered pixels rather than allocation details.
    const auto pixels = image.convertToFormat(QImage::Format_RGBA8888);
    if (pixels.isNull())
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(pixels.width()) + 'x' + QByteArray::number(pixels.height())
                 + ':' + QByteArray::number(int(pixels.format())) + ':');
    for (int row = 0; row < pixels.height(); ++row)
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(pixels.constScanLine(row)),
                                    pixels.width() * 4));
    return hash.result();
}

volatile std::sig_atomic_t terminationFd = -1;

void requestTermination(int)
{
    const int savedErrno = errno;
    const char request = 1;
    if (terminationFd >= 0) {
        const auto ignored = ::write(terminationFd, &request, 1);
        (void)ignored;
    }
    errno = savedErrno;
}

// Queue TERM onto Qt rather than performing reader shutdown from a signal
// handler, so engine work and checkpoints can drain.
class TerminationHandler
{
public:
    bool install(QWidget &window)
    {
        if (::pipe(descriptors) != 0)
            return false;
        for (int fd : descriptors) {
            if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || ::fcntl(fd, F_SETFL, O_NONBLOCK) != 0)
                return false;
        }
        notifier = std::make_unique<QSocketNotifier>(descriptors[0], QSocketNotifier::Read);
        QObject::connect(notifier.get(), &QSocketNotifier::activated, &window, [this, &window] {
            char buffer[64];
            while (::read(descriptors[0], buffer, sizeof(buffer)) > 0) { }
            window.close();
        });
        struct sigaction action{};
        action.sa_handler = requestTermination;
        sigemptyset(&action.sa_mask);
        terminationFd = descriptors[1];
        if (::sigaction(SIGTERM, &action, &previousTerm) != 0)
            return false;
        termInstalled = true;
        if (::sigaction(SIGINT, &action, &previousInt) != 0)
            return false;
        intInstalled = true;
        return true;
    }

    ~TerminationHandler()
    {
        if (termInstalled)
            ::sigaction(SIGTERM, &previousTerm, nullptr);
        if (intInstalled)
            ::sigaction(SIGINT, &previousInt, nullptr);
        terminationFd = -1;
        notifier.reset();
        for (int fd : descriptors)
            if (fd >= 0)
                ::close(fd);
    }

private:
    int descriptors[2]{ -1, -1 };
    struct sigaction previousTerm{}, previousInt{};
    bool termInstalled = false, intInstalled = false;
    std::unique_ptr<QSocketNotifier> notifier;
};

// A crash on the device leaves nothing but an exit code. Print the faulting address and the raw stack, with the
// module map so the frames can be resolved against the unstripped build. Runs on its own stack so an overflow
// reports too.
void crashHandler(int signal, siginfo_t *info, void *)
{
    char head[96];
    const int length =
            snprintf(head, sizeof head, "kobalt: fatal signal %d at %p\n", signal, info->si_addr);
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

void installCrashHandler()
{
    static char stack[64 * 1024];
    stack_t alternate{};
    alternate.ss_sp = stack;
    alternate.ss_size = sizeof stack;
    sigaltstack(&alternate, nullptr);
    struct sigaction action{};
    action.sa_sigaction = crashHandler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (const int signal : { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT })
        sigaction(signal, &action, nullptr);
}

// Test hook (KOBALT_KINDLE_TRACE=1): log every touch and mouse event the application receives.
class Trace final : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject *object, QEvent *event) override
    {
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

int setting(const char *name, int fallback, int minimum, int maximum)
{
    const int value = qEnvironmentVariableIntValue(name);
    return qBound(minimum, value ? value : fallback, maximum);
}

// Test hooks that drive a running application on the device without touching it.
void installTestHooks(kobalt::kindle::Window &window)
{
    using kobalt::kindle::Window;
    // KOBALT_KINDLE_TLSCHECK=<url> fetches the URL once, logs the TLS library, the CA count, the result and any
    // certificate errors, then exits.
    if (const auto url = qEnvironmentVariable("KOBALT_KINDLE_TLSCHECK"); !url.isEmpty())
        QTimer::singleShot(1500, &window, [url] {
            qInfo() << "tls: supported" << QSslSocket::supportsSsl()
                    << QSslSocket::sslLibraryVersionString() << "system CAs"
                    << QSslConfiguration::defaultConfiguration().systemCaCertificates().size();
            auto *network = new QNetworkAccessManager;
            auto *reply = network->get(QNetworkRequest(QUrl(url)));
            QObject::connect(reply, &QNetworkReply::sslErrors, reply,
                             [](const QList<QSslError> &errors) {
                                 for (const auto &error : errors)
                                     qInfo() << "tls: certificate error" << error.errorString();
                             });
            QObject::connect(reply, &QNetworkReply::finished, reply, [reply] {
                qInfo() << "tls: finished" << reply->error() << reply->errorString() << "http"
                        << reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()
                        << "bytes" << reply->bytesAvailable();
                QCoreApplication::exit(0);
            });
        });
    // KOBALT_KINDLE_CLICK="<ms>:<object name>[,<ms>:<object name>...]" taps the visible button with that object name
    // at each time, as a finger would. Names are the ones the widgets carry, such as libraryMore. A name that starts
    // with * is clicked even while hidden (the reader's toolbar is hidden until a tap opens it).
    for (const auto &step :
         qEnvironmentVariable("KOBALT_KINDLE_CLICK").split(',', Qt::SkipEmptyParts)) {
        const auto parts = step.split(':');
        if (parts.size() != 2)
            continue;
        QTimer::singleShot(parts[0].toInt(), &window, [target = parts[1]] {
            const bool hidden = target.startsWith('*');
            const QString name = hidden ? target.mid(1) : target;
            for (auto *widget : QApplication::allWidgets())
                if (auto *button = qobject_cast<QAbstractButton *>(widget);
                    button && button->objectName() == name && (hidden || button->isVisible()))
                    button->click();
        });
    }
    // KOBALT_KINDLE_CLOSE=<ms> closes the open book that long after start, as the back button does.
    if (const int closeAfter = qEnvironmentVariableIntValue("KOBALT_KINDLE_CLOSE"); closeAfter > 0)
        QTimer::singleShot(closeAfter, &window, [&window] {
            if (auto *reader = window.readerWindow())
                reader->close();
        });
    // KOBALT_KINDLE_SLEEP="<ms>[,<ms>]" runs the sleep path that long after start, and the wake path at the second
    // time, without a power event.
    const auto sleepTimes =
            qEnvironmentVariable("KOBALT_KINDLE_SLEEP").split(',', Qt::SkipEmptyParts);
    if (!sleepTimes.isEmpty())
        QTimer::singleShot(sleepTimes[0].toInt(), &window,
                           [&window] { window.simulatePowerEvent("goingToScreenSaver"); });
    if (sleepTimes.size() > 1)
        QTimer::singleShot(sleepTimes[1].toInt(), &window,
                           [&window] { window.simulatePowerEvent("outOfScreenSaver"); });
    // KOBALT_KINDLE_OPEN=<epub> opens a book three seconds after start.
    if (const auto book = qEnvironmentVariable("KOBALT_KINDLE_OPEN"); !book.isEmpty())
        QTimer::singleShot(3000, &window, [&window, book] { window.openBook(book); });
    // KOBALT_KINDLE_EXIT_AFTER=<s> leaves cleanly, so a dry run can dump its last frame.
    if (const int exitAfter = qEnvironmentVariableIntValue("KOBALT_KINDLE_EXIT_AFTER");
        exitAfter > 0)
        QTimer::singleShot(exitAfter * 1000, &window, [] { QCoreApplication::exit(0); });
}
} // namespace

int main(int argc, char **argv)
{
    using namespace kobalt;
    FontCopies copies;
    installCrashHandler();
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Kobalt"));
    app.setOrganizationName(QStringLiteral("Kobalt"));
    app.setApplicationVersion(QStringLiteral(KOBALT_VERSION));
    app.setStyle(QStringLiteral("Fusion"));
    // Everything Kobalt owns lives under one folder on the user volume. Books are only read.
    const auto home = qEnvironmentVariable("KOBALT_HOME", QStringLiteral("/mnt/us/kobalt"));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Kobalto Kindle reader"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption(
            { "profile", "Directory for settings, library and reading progress.", "directory" });
    parser.addOption(
            { "library", "Folder containing books.", "directory",
              qEnvironmentVariable("KOBALT_LIBRARY", QStringLiteral("/mnt/us/documents")) });
    parser.addOption({ "assets", "Runtime asset bundle.", "directory",
                       QDir(QCoreApplication::applicationDirPath()).filePath("assets") });
    parser.addOption({ "book", "Open this EPUB after starting.", "file" });
    parser.addOption({ "smoke-test",
                       "Open --book, turn a page, save, reopen and exit. Requires --profile." });
    parser.process(app);
    const bool smoke = parser.isSet("smoke-test");
    if (smoke && (!parser.isSet("profile") || !parser.isSet("book"))) {
        qCritical() << "--smoke-test requires an isolated --profile and --book";
        return 2;
    }
    const auto profile = parser.isSet("profile") ? QDir(parser.value("profile")).absolutePath()
                                                 : QDir(home).filePath("state");
    if (!QDir().mkpath(profile)) {
        qCritical() << "Cannot create profile" << profile;
        return 2;
    }
    AssetBundle assets(parser.value("assets"), QStringLiteral(KOBALT_VERSION));
    if (!assets.available() || !ui::initializeInterfaceFonts(assets)) {
        qCritical() << "Kobalt bundled assets are unavailable" << assets.root();
        return 2;
    }
    for (const auto &file : bundledFontFiles(assets))
        if (QFontDatabase::addApplicationFont(file) < 0) {
            qCritical() << "Cannot register font" << file;
            return 2;
        }
    // The panel is 300 ppi. KOBALT_KINDLE_DPI scales the interface and book text together; larger is bigger.
    const int density = setting("KOBALT_KINDLE_DPI", 390, 150, 600);
    readingPpi.store(density);
    // Books size images in CSS pixels, at 96 per inch: a 736 pixel figure is 7.7 inches. On this 10.2 inch panel at
    // the interface density that is the whole page, so CSS lengths use a lower density (KOReader's 160 by default).
    cssPpi.store(setting("KOBALT_KINDLE_CSS_DPI", 160, 48, 600));
    // The Scribe's page is 4.6 million pixels, a little above the default cap of the sleep screens.
    sleep::maxSleepPixels.store(6 * 1024 * 1024);
    ui::setDensity(density);
    if (qEnvironmentVariableIntValue("KOBALT_KINDLE_TRACE"))
        app.installEventFilter(new Trace(&app));
    app.setFont(ui::interfaceFont());
    initializeDiagnostics(profile + "/diagnostics", diagnosticsRequested(profile));
    setDiagnosticsMarker(profile);
    const storage::Paths paths{ profile + "/config" };
    if (!QDir().mkpath(paths.directory)) {
        qCritical() << "Cannot create settings directory" << paths.directory;
        return 2;
    }
    auto fonts = engineFontInputs(assets, {}, home + "/fonts");
    fonts.sources.sideloadDirectories.append(QStringLiteral("/mnt/us/fonts"));
    kindle::Window window(paths, std::move(fonts), placeholderFontFamily(assets, copies),
                          parser.value("library"));
    TerminationHandler termination;
    if (!termination.install(window)) {
        qCritical() << "Cannot install graceful termination handler";
        return 2;
    }
    window.resize(1860, 2480);
    if (smoke) {
        // The minimal plugin reports a small dummy screen. Keep the Scribe
        // viewport so the smoke check exercises the device's book layout.
        window.show();
    } else {
        if (app.primaryScreen())
            window.resize(app.primaryScreen()->geometry().size());
        window.showFullScreen();
    }
#ifndef KOBALT_KINDLE_NATIVE_TESTING
    // A dry run or a replay never listens to the real device's power events.
    if (QGuiApplication::platformName() == QStringLiteral("kindle")
        && ((qEnvironmentVariableIsEmpty("KOBALT_KINDLEFB_DRYRUN")
             && qEnvironmentVariableIsEmpty("KOBALT_KINDLE_REPLAY"))
            || qEnvironmentVariableIntValue("KOBALT_KINDLE_LIFECYCLE") != 0))
        window.startDeviceLifecycle();
#endif
    installTestHooks(window);
    const auto book = QFileInfo(parser.value("book")).absoluteFilePath();
    if (smoke) {
        // Check before the event loop can start a deferred scan.
        auto *empty = window.findChild<QWidget *>("libraryEmpty");
        if (empty && empty->isVisible()) {
            qCritical() << "Kindle Library showed an empty shelf before scanning";
            return 1;
        }
#ifdef KOBALT_KINDLE_NATIVE_TESTING
        const auto host = kindle::readerServices(kindle::makeDevice(), paths.directory);
        kindle::checkFolderDictionary(window, profile, host.integrations);
#endif
        const AboutPage about;
        const auto *platform = about.findChild<QLabel *>("aboutPlatform");
        const auto expected =
                strings::get("about.platform").arg(QT_VERSION >> 16).arg(QStringLiteral("Kindle"));
        if (!platform || platform->text() != expected) {
            qCritical() << "Kindle About platform label is incorrect:"
                        << (platform ? platform->text() : QString());
            return 1;
        }

        // Exercise the real reader controller and its saved checkpoint.
        // The outer timeout closes through the same draining path as Exit.
        struct SmokeState
        {
            int stage = 0;
            QString position, initialPosition;
            QByteArray initialImage, turnedImage;
            bool failed = false;
#ifdef KOBALT_KINDLE_NATIVE_TESTING
            bool retirementChecked = false, checkingRescan = false;
#endif
        };

        auto state = std::make_shared<SmokeState>();
        auto fail = [&window, state](const QString &message) {
            if (state->failed)
                return;
            state->failed = true;
            qCritical().noquote() << "Kindle smoke failed:" << message;
            if (window.idle())
                QCoreApplication::exit(1);
            else
                window.closeBook();
        };
        QObject::connect(&window, &kindle::Window::bookFailed, &window, fail);
        auto *poll = new QTimer(&window);
        poll->setInterval(200);
        QObject::connect(&window, &kindle::Window::bookOpened, &window, [&window, state, poll] {
#ifdef KOBALT_KINDLE_NATIVE_TESTING
            if (state->checkingRescan)
                return;
#endif
            window.readerWindow()->checkpoint();
            state->stage = state->stage == 2 ? 3 : 1;
            poll->start();
        });
        QObject::connect(poll, &QTimer::timeout, &window, [&window, &paths, state, poll, book, fail] {
            if (state->failed || !window.readerWindow())
                return;
            auto *reader = window.readerWindow();
            // Presentation readiness includes completed layout, viewport size
            // and image-resource loading. Do not compare an intermediate frame.
            if (!reader->readyForPresentation())
                return;
            auto *page = reader->refreshPage();
            if (!page) {
                fail(QStringLiteral("Reader page is unavailable"));
                return;
            }
            const auto imageHash = pageImageHash(page->bodyImage());
            if (imageHash.isEmpty())
                return;
            reader->checkpoint();
            const auto saved = window.savedState(book);
            const auto position = saved.value("position").toString();
            if (position.isEmpty())
                return;
            if (state->stage == 1) {
                if (state->initialImage.isEmpty()) {
                    state->initialPosition = position;
                    state->initialImage = imageHash;
                } else if (position != state->initialPosition && imageHash != state->initialImage) {
                    state->position = position;
                    state->turnedImage = imageHash;
                    state->stage = 2;
                    poll->stop();
                    window.closeBook();
                }
                // Neighbour preparation can still be busy when opened fires.
                // Retry the turn until a completed frame advances the page.
                if (state->stage == 1)
                    reader->automation().scriptedPageButton(1);
            } else if (state->stage == 3) {
#ifdef KOBALT_KINDLE_NATIVE_TESTING
                if (qEnvironmentVariableIsSet("KOBALT_KINDLE_MIGRATION_CHECK")
                    && !saved.value("kindle_migration_probe")
                                .toObject()
                                .value("preserve")
                                .toBool()) {
                    fail(QStringLiteral("SQLite migration lost the optional book-state field"));
                    return;
                }
#endif
                if (position != state->position) {
                    fail(QStringLiteral("Reopened book did not restore the saved position"));
                    return;
                }
                if (imageHash != state->turnedImage) {
                    fail(QStringLiteral("Reopened book did not restore the rendered page image"));
                    return;
                }
#ifdef KOBALT_KINDLE_NATIVE_TESTING
                poll->stop();
                if (!kindle::checkReaderInput(window)) {
                    fail(QStringLiteral("Reader pointer input regression"));
                    return;
                }
                if (!kindle::checkReaderSleep(window, paths.directory)) {
                    fail(QStringLiteral("Reader sleep and wake regression"));
                    return;
                }
                QObject::connect(reader, &QObject::destroyed, &window, [&window, state, fail] {
                    // Resource cleanup can outlive the reader. Keep that real
                    // queue pending until the GUI checks the retained frame.
                    auto gate = std::make_shared<QSemaphore>();
                    QMetaObject::invokeMethod(
                            engineWorker(), [gate] { gate->tryAcquire(1, 2000); },
                            Qt::QueuedConnection);
                    QTimer::singleShot(0, &window, [&window, state, fail, gate] {
                        const auto frame = window.grab().toImage();
                        bool ink = false;
                        for (int y = 0; y < frame.height() && !ink; y += 4)
                            for (int x = 0; x < frame.width(); x += 4)
                                if (qGray(frame.pixel(x, y)) < 128) {
                                    ink = true;
                                    break;
                                }
                        state->retirementChecked = true;
                        gate->release();
                        if (!ink)
                            fail(QStringLiteral(
                                    "Reader deletion exposed a blank host before Library recovery"));
                    });
                });
#endif
                state->stage = 4;
                poll->stop();
                window.closeBook();
            }
        });
        QObject::connect(&window, &kindle::Window::bookClosed, &window, [&window, state, book, fail] {
            if (state->failed) {
                QCoreApplication::exit(1);
            } else if (state->stage == 2) {
                if (!window.libraryContains(book)) {
                    fail(QStringLiteral("Opened book is missing from the library"));
                    return;
                }
#ifdef KOBALT_KINDLE_NATIVE_TESTING
                // The rescan check drives its own opening and close. Then
                // verify the original book still restores the same page.
                if (state->checkingRescan)
                    return;
                state->checkingRescan = true;
                if (!kindle::checkLibraryRescan(window, book)) {
                    fail(QStringLiteral("Library rescan regression"));
                    return;
                }
                state->checkingRescan = false;
#endif
                QTimer::singleShot(0, &window, [&window, book] { window.openBook(book); });
            } else if (state->stage == 4) {
#ifdef KOBALT_KINDLE_NATIVE_TESTING
                if (!state->retirementChecked) {
                    fail(QStringLiteral("Reader retirement frame was not checked"));
                    return;
                }
                if (!kindle::checkLibraryInput(window)) {
                    fail(QStringLiteral("Library pointer input regression"));
                    return;
                }
                if (!kindle::checkLibrarySleep(window, book)) {
                    fail(QStringLiteral("Library sleep screen regression"));
                    return;
                }
                if (!kindle::requestLibraryExit(window)) {
                    fail(QStringLiteral("Library Exit Kobalt command is unavailable"));
                    return;
                }
#else
                window.close();
#endif
                qInfo() << "Kindle smoke passed: library, EPUB, changed page pixels, checkpoint, restored page pixels, close";
            }
        });
        QTimer::singleShot(60000, &window, [fail] { fail(QStringLiteral("60 second timeout")); });
    }
    if (parser.isSet("book"))
        QTimer::singleShot(0, &window, [&window, book] { window.openBook(book); });
    qInfo() << "Kobalt Kindle ready";
    return app.exec();
}
