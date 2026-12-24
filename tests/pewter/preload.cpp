// Checks the guard of the reader coordinator's last-book preload. A Nickel that
// dies during a preload leaves the last-book record flagged, and that book is
// not preloaded again. A preload that completes or is cancelled removes the
// flag, so the next start prepares the book.
#include "pewter.h"
#include "hosts/kobo/common/reader_coordinator.h"
#include "hosts/kobo/common/reader_environment.h"
#include "storage/reader_storage.h"
#include "storage/record_writer.h"
#include "support/diagnostics.h"
#include "support/main_thread.h"
#include "support/qt_compat.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QMutex>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <functional>
#include <memory>
#include <sys/wait.h>
#include <unistd.h>

using kobalt::nickel::ReaderCoordinator;

// NickelHook's loader is in the mod library only. The adapter logs through it
// and hooks the display with it.
extern "C" void nh_log(const char *, ...) { }

extern "C" void *nh_dlhook(void *, const char *, void *)
{
    return nullptr;
}

namespace {
constexpr int diedInPreload = 42;

// Events reach the observer on the thread that logs them.
QMutex mutex;
QList<QJsonObject> events;

int count(const char *event)
{
    QMutexLocker lock(&mutex);
    int found = 0;
    for (const auto &logged : events)
        found += logged.value("event").toString() == QLatin1String(event);
    return found;
}

bool waitFor(const std::function<bool()> &done)
{
    QElapsedTimer waiting;
    waiting.start();
    while (!done()) {
        if (waiting.elapsed() > 60000)
            return false;
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    return true;
}

// One start of Nickel with Kobalt, over the profile in `directory`.
struct Start
{
    kobalt::nickel::ReaderEnvironment environment;
    std::unique_ptr<ReaderCoordinator> coordinator;
    QString recordPath;

    Start(const QString &assets, const QString &directory)
        : environment(assets), recordPath(directory + "/cache/last-book.json")
    {
        environment.paths.directory = directory;
        kobalt::initializeDiagnostics(directory + "/diagnostics");
        kobalt::setDiagnosticObserver([](const QJsonObject &event) {
            QMutexLocker lock(&mutex);
            events.append(event);
        });
        bool checked = false;
        environment.verifyAssets(qApp, "test", [&checked](bool valid) {
            require(valid, "the checkout's assets verify");
            checked = true;
        });
        require(waitFor([&checked] { return checked; }), "the assets were not checked");
        kobalt::nickel::CoordinatorBindings bindings{ [] { return true; } };
        coordinator = std::make_unique<ReaderCoordinator>(environment, bindings, nullptr);
    }

    QJsonObject record() const { return kobalt::storage::readJson(recordPath); }

    bool flagged() const { return record().value("preloading").toBool(); }

    // As the coordinator writes the record when a book is shown.
    void show(const QString &path) const
    {
        require(QDir().mkpath(QFileInfo(recordPath).absolutePath())
                        && kobalt::storage::writeJson(
                                recordPath,
                                kobalt::qt::object(
                                        { { "book", "file://" + path }, { "path", path } })),
                "cannot write the last-book record");
    }

    // Waits for the read of the record and hands its result to the coordinator.
    void finishRead() const
    {
        {
            kobalt::mainthread::AllowBlocking allow("preload test");
            kobalt::storage::drainWriterThread();
        }
        QCoreApplication::processEvents();
    }
};

void dieDuringPreload(const QString &assets, const QString &directory, const QString &book)
{
    Start start(assets, directory);
    start.show(book);
    kobalt::setDiagnosticObserver([](const QJsonObject &event) {
        // The engine has not opened the book yet.
        if (event.value("event").toString() == "book-preload-start")
            ::_exit(diedInPreload);
    });
    start.coordinator->preloadLastBook();
    waitFor([] { return false; });
}

void checkLaterStarts(const QString &assets, const QString &directory, const QString &book,
                      const QString &other)
{
    Start start(assets, directory);
    require(start.flagged(), "a Nickel that died during a preload left no flag");

    start.coordinator->preloadLastBook();
    start.finishRead();
    require(count("book-preload-start") == 0, "the book that never finished was preloaded again");
    require(count("book-preload-skipped") == 1, "the skipped preload was not logged");
    require(start.flagged(), "a skipped preload removed the flag");

    // Another book is read. It is preloaded, and completion removes the flag.
    start.show(other);
    start.coordinator->preloadLastBook();
    start.finishRead();
    require(count("book-preload-start") == 1, "another book was not preloaded");
    require(start.flagged(), "a running preload has no flag");
    require(waitFor([&start] { return count("book-preload-end") == 1 && !start.flagged(); }),
            "a completed preload kept the flag");
    {
        QMutexLocker lock(&mutex);
        for (const auto &event : events)
            if (event.value("event").toString() == "book-preload-end")
                require(event.value("ready").toBool(), "the preload did not open the book");
    }

    // The earlier book can be preloaded again once it was shown.
    ReaderCoordinator::openingInNickel();
    start.show(book);
    start.coordinator->preloadLastBook();
    start.finishRead();
    require(count("book-preload-start") == 2, "a shown book was not preloaded again");

    // Cancelled while the engine opens the book.
    ReaderCoordinator::openingInNickel();
    require(count("book-preload-cancelled") == 1, "the preload was not cancelled");
    require(waitFor([&start] { return !start.flagged(); }), "a cancelled preload kept the flag");

    // Cancelled while the record is still being read.
    start.coordinator->preloadLastBook();
    ReaderCoordinator::openingInNickel();
    start.finishRead();
    require(waitFor([&start] { return !start.flagged(); }),
            "a preload cancelled during the read kept the flag");
    require(count("book-preload-start") == 2, "a cancelled read started a preload");

    // The asset check at startup asks twice in a row.
    start.coordinator->preloadLastBook();
    start.coordinator->preloadLastBook();
    start.finishRead();
    require(count("book-preload-start") == 3 && count("book-preload-skipped") == 1,
            "a second request skipped the preload that was being read");
    require(waitFor([&start] { return count("book-preload-end") == 2 && !start.flagged(); }),
            "the preload requested twice did not complete");
}
} // namespace

int main(int argc, char **argv)
{
    require(argc == 3, "expected the fixture and asset directories");
    const auto fixtures = QString::fromLocal8Bit(argv[1]);
    const auto assets = QString::fromLocal8Bit(argv[2]);
    const auto book = fixtures + "/figure-caption.epub";
    const auto other = fixtures + "/heading-after-floats.epub";
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary profile");

    // The first start is a process of its own, so that it can die. It forks
    // before there is an application or a thread.
    const auto child = ::fork();
    require(child >= 0, "cannot fork");
    if (!child) {
        QApplication app(argc, argv);
        dieDuringPreload(assets, directory.path(), book);
        ::_exit(1);
    }
    int status = 0;
    require(::waitpid(child, &status, 0) == child && WIFEXITED(status)
                    && WEXITSTATUS(status) == diedInPreload,
            "the first start did not die in its preload");

    QApplication app(argc, argv);
    checkLaterStarts(assets, directory.path(), book, other);
    std::printf("preload guard checks passed\n");
    // The engine worker joins on aboutToQuit.
    QTimer::singleShot(0, &app, SLOT(quit()));
    return app.exec();
}
