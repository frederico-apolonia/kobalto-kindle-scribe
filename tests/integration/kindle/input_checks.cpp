#include "input_checks.h"
#include "tests/support/dictionary_fixture.h"
#include "platform/api/reader_refresh.h"
#include "hosts/kindle/qpa/sleep_frame.h"
#include "hosts/kindle/window.h"
#include "hosts/shared/canvas.h"
#include "hosts/shared/start_screen.h"
#include "app/library/library_view.h"
#include "app/reader_window.h"
#include "support/percentage_text.h"
#include "support/strings.h"
#include "model/sleep_settings.h"
#include "storage/reader_storage.h"
#include "app/reader/views/reading_page.h"
#include <QAbstractButton>
#include <QApplication>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QThread>
#include <QWindow>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSet>
#include <QElapsedTimer>

namespace kobalt::kindle {
// The opening worker must prepare the profile folder before the Kindle provider reads it.
void checkFolderDictionary(Window &window, const QString &profile,
                           const ReaderIntegrations &integrations)
{
    using namespace test::dictionary;
    singleEntry(profile + "/dictionaries/Polish", "test", "ściana", "wall");
    QObject::connect(
            &window, &Window::bookOpened, &window,
            [factory = integrations.dictionary] {
                auto service = factory();
                QString error;
                require(service->select("book", "folder:Polish/test", &error), qPrintable(error));
                require(service->lookup("book", "Ściana").html == "wall",
                        "Kindle did not load the profile StarDict dictionary");
            },
            Qt::SingleShotConnection);
}

namespace {
class Pointer
{
public:
    Pointer(Window &window, shell::WidgetCanvas &canvas, QWidget &target, QPoint point)
        : window(window), canvas(canvas)
    {
        const auto contentPoint = target.mapTo(canvas.content, point);
        local = canvas.mapFromScene(
                canvas.content->graphicsProxyWidget()->mapToScene(contentPoint));
    }

    void send(QEvent::Type type, ulong timestamp, QPoint offset = {})
    {
        const QPoint point = local + offset;
        const bool release = type == QEvent::MouseButtonRelease;
        QMouseEvent event(type, point, canvas.viewport()->mapToGlobal(point),
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          release ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        event.setTimestamp(timestamp);
        QApplication::sendEvent(canvas.viewport(), &event);
    }

    void cancel()
    {
        QEvent event(QEvent::UngrabMouse);
        QApplication::sendEvent(window.windowHandle(), &event);
        send(QEvent::MouseButtonRelease, 0);
    }

private:
    Window &window;
    shell::WidgetCanvas &canvas;
    QPoint local;
};

bool waitFor(const std::function<bool()> &ready)
{
    QElapsedTimer wait;
    wait.start();
    while (!ready() && wait.elapsed() < 5000) {
        QApplication::processEvents();
        QThread::msleep(1);
    }
    return ready();
}

bool checkSearchResults(ReadingPage &page, shell::WidgetCanvas &canvas)
{
    auto *reader = page.window();
    const auto click = [reader](const char *name) {
        auto *button = reader->findChild<QPushButton *>(name);
        if (!button || !button->isVisible() || !button->isEnabled())
            return false;
        button->click();
        return true;
    };
    page.tapped(page.rect().center());
    if (!click("readingMenuSearchOpen"))
        return false;
    auto *query = reader->findChild<QLineEdit *>("searchQuery");
    if (!query || !query->isVisible())
        return false;
    query->setText("the");
    if (!click("searchSubmit"))
        return false;
    QPushButton *row = nullptr;
    if (!waitFor([&] {
            row = reader->findChild<QPushButton *>("searchResult0");
            return row && row->isVisible() && row->isEnabled();
        })) {
        qCritical() << "Kindle search did not return a selectable match";
        return false;
    }
    // A blank row can still accept taps. Check the excerpt on the embedded
    // canvas, away from the caption and the divider at the bottom of the row.
    for (auto *label : row->findChildren<QLabel *>()) {
        if (label->textFormat() != Qt::RichText || label->text().isEmpty())
            continue;
        const auto rect = QRect(label->mapTo(reader, QPoint()), label->size());
        const auto scene = reader->graphicsProxyWidget()->mapRectToScene(rect);
        const auto area = canvas.mapFromScene(scene).boundingRect();
        if (area.isEmpty() || !canvas.viewport()->rect().contains(area)) {
            qCritical() << "Kindle search excerpt outside the viewport" << area;
            return false;
        }
        const auto image = canvas.viewport()->grab(area).toImage();
        int ink = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (qGray(image.pixel(x, y)) < 128 && ++ink >= 10)
                    return click("searchBack");
        qCritical() << "Blank Kindle search excerpt" << area << "row updates"
                    << row->updatesEnabled() << "label updates" << label->updatesEnabled();
        return false;
    }
    qCritical() << "Kindle search result has no excerpt";
    return false;
}

bool checkKeyboard(QLineEdit &query)
{
    auto *panel = query.parentWidget()->findChild<QWidget *>("widgetKeyboard");
    if (!panel || !panel->isVisible()) {
        qCritical() << "Library search did not show its keyboard";
        return false;
    }
    QSignalBlocker blocked(query);
    query.clear();
    QString expected;
    QSet<QChar> characters;
    auto typePage = [&] {
        for (auto *key : panel->findChildren<QPushButton *>()) {
            const auto character = key->property("keyboard.character").toString();
            if (!key->isVisible() || character.isEmpty())
                continue;
            key->click();
            expected += character;
            characters.insert(character.front());
        }
    };
    auto click = [&](const char *name) {
        auto *key = panel->findChild<QPushButton *>(QString::fromLatin1(name));
        if (!key)
            return false;
        key->click();
        return true;
    };
    typePage();
    // A single Shift press applies to one letter. Double-press it for the
    // uppercase sweep, as a reader would for a run of capitals.
    if (!click("widgetKeyboardShift") || !click("widgetKeyboardShift"))
        return false;
    typePage();
    if (!click("widgetKeyboardSymbols"))
        return false;
    typePage();
    if (!click("widgetKeyboardSpace"))
        return false;
    expected += ' ';
    characters.insert(' ');
    for (ushort character = 32; character < 127; ++character)
        if (!characters.contains(QChar(character))) {
            qCritical() << "Kindle keyboard cannot enter ASCII character" << character;
            return false;
        }
    if (query.text() != expected || !click("widgetKeyboardDelete")) {
        qCritical() << "Keyboard inserted text differs from its keys" << query.text() << expected;
        return false;
    }
    expected.chop(1);
    if (query.text() != expected || !click("widgetKeyboardDone") || panel->isVisible()) {
        qCritical() << "Keyboard delete or Done did not complete";
        return false;
    }
    query.clear();
    return true;
}
} // namespace

bool checkLibraryInput(Window &window)
{
    auto *start = window.findChild<shell::StartScreen *>();
    if (!start || !start->libraryShown())
        return false;
    auto *view = start->library();
    auto *pages = view->findChild<QWidget *>("libraryPages");
    if (start->libraryCanvas()->transform().isRotating() || !pages || pages->size().isEmpty())
        return false;
    int opened = 0;
    QScopedValueRollback<std::function<void(const QString &)>> restore(view->openBook);
    view->openBook = [&](const QString &) { ++opened; };
    Pointer pointer(window, *start->libraryCanvas(), *pages, { 100, 150 });
    auto menuShown = [&] {
        auto *menu = view->findChild<QWidget *>("libraryBookMenu");
        return menu && menu->isVisible();
    };
    for (const auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonDblClick }) {
        pointer.send(type, 0xfffffc18u);
        pointer.cancel();
        if (opened || menuShown()) {
            qCritical() << "Cancelled library contact opened a book or menu";
            return false;
        }
    }
    auto *search = view->findChild<QWidget *>("librarySearch");
    auto *closeSearch = view->findChild<QWidget *>("libraryCloseSearch");
    auto *query = view->findChild<QLineEdit *>("librarySearchQuery");
    if (!search || !closeSearch || !query)
        return false;
    for (const auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonDblClick }) {
        pointer.send(type, 4000);
        window.simulatePowerEvent("goingToScreenSaver");
        pointer.cancel();
        pointer.send(QEvent::MouseButtonDblClick, 5000);
        pointer.send(QEvent::MouseButtonRelease, 5050);
        window.simulatePowerEvent("outOfScreenSaver");
        Pointer searchPointer(window, *start->libraryCanvas(), *search, search->rect().center());
        searchPointer.send(QEvent::MouseButtonPress, 6000);
        searchPointer.send(QEvent::MouseButtonRelease, 6050);
        if (opened || menuShown() || !query->isVisible()) {
            qCritical()
                    << "Sleep cancellation retained the old canvas grab or accepted sleeping input";
            return false;
        }
        if (type == QEvent::MouseButtonPress && !checkKeyboard(*query)) {
            qCritical() << "Kindle keyboard entry or dismissal failed";
            return false;
        }
        Pointer closePointer(window, *start->libraryCanvas(), *closeSearch,
                             closeSearch->rect().center());
        closePointer.send(QEvent::MouseButtonPress, 7000);
        closePointer.send(QEvent::MouseButtonRelease, 7050);
    }
    pointer.send(QEvent::MouseButtonPress, 0);
    QThread::msleep(650);
    pointer.send(QEvent::MouseButtonRelease, 85);
    if (opened != 1 || menuShown()) {
        qCritical() << "Queued library short tap did not open exactly once";
        return false;
    }
    pointer.send(QEvent::MouseButtonPress, 2000);
    pointer.send(QEvent::MouseButtonRelease, 3000);
    if (opened != 1 || !menuShown()) {
        qCritical() << "Queued library hold did not show its menu";
        return false;
    }
    view->dismiss();
    return true;
}

bool checkLibrarySleep(Window &window, const QString &book)
{
    auto *start = window.findChild<shell::StartScreen *>();
    auto *overlay = window.findChild<QLabel *>("kindleSleepView");
    if (!start || !start->libraryShown() || !overlay || window.readerWindow())
        return false;

    window.simulatePowerEvent("goingToScreenSaver");
    const auto withBook = overlay->pixmap().toImage();
    const bool showedCover = overlay->isVisible() && !withBook.isNull();
    window.simulatePowerEvent("outOfScreenSaver");
    if (!showedCover || overlay->isVisible() || !start->libraryShown()) {
        qCritical() << "Library sleep did not show the last opened cover or restore the Library";
        return false;
    }

    emit start->markUnreadRequested(book);
    window.simulatePowerEvent("goingToScreenSaver");
    // The migration fixture uses Cover alone, which leaves the panel as it is once the last cover is gone. A fresh
    // profile still draws the Bookmark tile on plain paper.
    const bool omittedCover = qEnvironmentVariableIsSet("KOBALT_KINDLE_MIGRATION_CHECK")
            ? !overlay->isVisible()
            : overlay->isVisible() && overlay->pixmap().toImage() != withBook;
    window.simulatePowerEvent("outOfScreenSaver");
    if (!omittedCover) {
        qCritical() << "Library sleep showed a cover after the last book was marked unread";
        return false;
    }
    return true;
}

bool checkLibraryRescan(Window &window, const QString &book)
{
    auto *start = window.findChild<shell::StartScreen *>();
    if (!start || !start->libraryShown())
        return false;
    auto *view = start->library();
    auto *more = view->findChild<QAbstractButton *>("libraryMore");
    if (!more)
        return false;
    if (!waitFor([&] { return !view->isScanning(); }))
        return false;
    const auto source = qEnvironmentVariable("KOBALT_KINDLE_RESCAN_BOOK");
    const auto added = QFileInfo(book).absolutePath() + "/new.kepub.epub";
    if (!source.isEmpty() && (window.libraryContains(added) || !QFile::copy(source, added))) {
        qCritical() << "Cannot add the rescan fixture to the temporary Library";
        return false;
    }
    more->click();
    auto *rescan = view->findChild<QAbstractButton *>("libraryMoreRescan");
    if (!rescan || !rescan->isVisible() || view->findChild<QWidget *>("libraryMoreFolders")
        || view->findChild<QWidget *>("libraryMoreAddFolder")
        || view->findChild<QWidget *>("libraryMoreOpenBook")) {
        qCritical() << "Kindle Library must offer a rescan without folder or file pickers";
        return false;
    }
    int rescans = 0;
    {
        const auto scan = view->rescan;
        if (!scan)
            return false;
        QScopedValueRollback<std::function<void()>> restoreRescan(view->rescan);
        view->rescan = [&] {
            ++rescans;
            scan();
        };
        rescan->click();
    }
    if (rescans != 1) {
        qCritical() << "One Rescan tap requested" << rescans << "scans";
        return false;
    }
    if (!waitFor([&] {
            return !view->isScanning() && window.libraryContains(book)
                    && (source.isEmpty() || window.libraryContains(added));
        })) {
        qCritical() << "Rescan did not index both books";
        return false;
    }
    // A manual smoke test can use an existing library. Only CTest supplies
    // a second fixture and an isolated writable folder.
    if (source.isEmpty())
        return true;
    view->openBook(added);
    const auto ready = [&] {
        auto *reader = window.readerWindow();
        return reader && reader->readyForPresentation() && !reader->automation().busy();
    };
    if (!waitFor(ready)) {
        qCritical() << "The newly indexed book did not open";
        return false;
    }
    const auto position = [&] {
        return window.readerWindow()->automation().inspect().value("position").toString();
    };
    const auto initial = position();
    window.readerWindow()->automation().scriptedPageButton(1);
    if (!waitFor([&] { return ready() && !position().isEmpty() && position() != initial; })) {
        qCritical() << "The newly indexed book did not advance";
        return false;
    }
    const auto turned = position();
    window.closeBook();
    if (!waitFor([&] { return window.idle() && start->libraryShown(); })
        || window.savedState(added).value("position").toString() != turned) {
        qCritical() << "The newly indexed book did not save its position";
        return false;
    }
    // The sleep check needs the original book to be the only read book.
    emit start->markUnreadRequested(added);
    return true;
}

bool requestLibraryExit(Window &window)
{
    auto *start = window.findChild<shell::StartScreen *>();
    if (!start || !start->libraryShown())
        return false;
    auto *view = start->library();
    auto *more = view->findChild<QAbstractButton *>("libraryMore");
    if (!more)
        return false;
    more->click();
    auto *exit = view->findChild<QAbstractButton *>("libraryMoreExit");
    if (!exit || !exit->isVisible())
        return false;
    exit->click();
    return true;
}

bool checkReaderInput(Window &window)
{
    auto *reader = window.readerWindow();
    auto *view = reader ? dynamic_cast<ReadingPage *>(reader->refreshPage()) : nullptr;
    auto *canvas = window.readerCanvas();
    if (!view || !canvas || canvas->content != view->window())
        return false;
    auto &page = *view;
    if (!qEnvironmentVariableIsSet("KOBALT_KINDLE_MIGRATION_CHECK")
        && page.chrome.slotFields
                != headerfooter::presetLayout(headerfooter::Preset::Default).slotFields) {
        qCritical() << "A new Kindle profile did not start with the default header and footer";
        return false;
    }
    const auto sleep = reader->powerScreenSnapshot();
    bool comparedProgress = false;
    for (int slot = 0; slot < headerfooter::slotCount; ++slot) {
        if (page.chrome.slotFields[slot] != headerfooter::Field::BookPercent)
            continue;
        comparedProgress = true;
        if (sleep.image.isNull()
            || page.slotContents[slot].text != QString::number(sleep.percent) + "%") {
            qCritical() << "Sleep progress differs from the reading strip" << sleep.percent
                        << page.slotContents[slot].text;
            return false;
        }
    }
    if (!comparedProgress)
        return false;
    {
        QScopedValueRollback<headerfooter::Layout> restoreChrome(page.chrome);
        page.chrome.slotFields[2] = headerfooter::Field::BatteryPercent;
        const auto body = page.image;
        window.simulateBattery(43, false);
        if (!page.slotContents[2].text.contains("43")) {
            qCritical() << "Battery notification did not update the awake header";
            return false;
        }
        window.simulateBattery(-1, false);
        if (!page.slotContents[2].text.isEmpty() || page.slotContents[2].battery != -1) {
            qCritical() << "Unknown battery showed a reading header percentage";
            return false;
        }
        window.simulateBattery(0, false);
        if (!page.slotContents[2].batteryIcon)
            return false;
        window.simulateBattery(43, false);
        page.tapped(page.rect().center());
        auto *battery = page.window()->findChild<QWidget *>("menuBattery");
        if (!battery || !battery->isVisible())
            return false;
        window.simulateBattery(-1, false);
        auto *label = qobject_cast<QLabel *>(battery);
        if (!label || label->text() != strings::get("components.battery_unknown")) {
            qCritical() << "Unknown battery did not use the reader menu placeholder";
            return false;
        }
        const auto unknownBattery = battery->grab().toImage();
        window.simulateBattery(0, false);
        if (label->text() != strings::percentage(0)
            || battery->grab().toImage() == unknownBattery) {
            qCritical() << "A valid empty battery must differ from an unknown battery";
            return false;
        }
        window.simulateBattery(43, false);
        const auto before = battery->grab().toImage();
        window.simulateBattery(72, true);
        if (battery->grab().toImage() == before || page.image != body) {
            qCritical()
                    << "Battery notification did not update the menu without changing the page body";
            return false;
        }
        // Drain the menu's paint before checking its dismissal. The native
        // platform leaves the QPA request available for inspection.
        canvas->viewport()->grab();
        auto *surface = window.windowHandle();
        if (!surface)
            return false;
        surface->setProperty("kobalt.fullRefresh", false);
        page.tapped(page.rect().center());
        canvas->viewport()->grab();
        if (!surface->property("kobalt.fullRefresh").toBool()
            || platform::screenCleanupPending(page.window())) {
            qCritical() << "Menu dismissal did not forward and consume the reader's full refresh";
            return false;
        }
        canvas->viewport()->grab();
        if (!surface->property("kobalt.fullRefresh").toBool()) {
            qCritical() << "A later paint cleared the pending full refresh";
            return false;
        }
        surface->setProperty("kobalt.fullRefresh", false);
        canvas->viewport()->grab();
        if (surface->property("kobalt.fullRefresh").toBool()) {
            qCritical() << "An ordinary paint repeated the consumed full refresh";
            return false;
        }
        window.simulateBattery(44, false);
        if (!page.slotContents[2].text.contains("44"))
            return false;
    }
    auto *start = window.findChild<shell::StartScreen *>();
    auto *libraryKeyboard =
            start ? start->library()->findChild<QWidget *>("widgetKeyboard") : nullptr;
    if (!libraryKeyboard || !libraryKeyboard->isHidden())
        return false;
    {
        QLineEdit foreign(&window);
        foreign.setGeometry(20, 20, 200, 40);
        foreign.show();
        foreign.setFocus();
        if (!libraryKeyboard->isHidden()) {
            qCritical() << "A reader editor opened the library keyboard";
            return false;
        }
    }
    if (!checkSearchResults(page, *canvas))
        return false;
    int tapped = 0, held = 0, swiped = 0;
    QScopedValueRollback<std::function<void(QPoint)>> restoreTap(page.tapped),
            restoreHold(page.held);
    QScopedValueRollback<std::function<void(int)>> restoreSwipe(page.swiped);
    QScopedValueRollback<std::function<bool(QPoint, int)>> restoreSelection(
            page.annotationDragStarted);
    page.tapped = [&](QPoint) { ++tapped; };
    page.held = [&](QPoint) { ++held; };
    page.annotationDragStarted = [&](QPoint, int) {
        ++held;
        return false;
    };
    page.swiped = [&](int) { ++swiped; };
    const QSize viewport = reader->size();
    Pointer pointer(window, *canvas, page, page.rect().center());
    pointer.send(QEvent::MouseButtonPress, 1000);
    window.simulatePowerEvent("goingToScreenSaver");
    pointer.cancel();
    auto *sleepView = window.findChild<QWidget *>("kindleSleepView");
    if (!sleepView || !sleepView->isVisible() || window.readerWindow()->isVisible()) {
        qCritical() << "Reader did not hand off to its sleep view";
        return false;
    }
    pointer.send(QEvent::MouseButtonDblClick, 2000);
    pointer.send(QEvent::MouseButtonRelease, 2050);
    window.simulatePowerEvent("outOfScreenSaver");
    if (!waitFor([&] { return window.readerWindow()->readyForPresentation(); })
        || !window.readerWindow()->isVisible() || window.readerWindow()->size() != viewport
        || sleepView->isVisible() || tapped || held || swiped) {
        qCritical() << "Reader wake did not restore its viewport or canceled input";
        return false;
    }
    for (const auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonDblClick }) {
        pointer.send(type, 0xfffffc18u);
        pointer.send(QEvent::MouseMove, 0xfffffc30u, { 450, 0 });
        pointer.cancel();
        if (tapped || held || swiped) {
            qCritical() << "Cancelled reader contact completed a gesture";
            return false;
        }
    }
    pointer.send(QEvent::MouseButtonPress, 0);
    QThread::msleep(650);
    pointer.send(QEvent::MouseButtonRelease, 85);
    pointer.send(QEvent::MouseButtonPress, 2000);
    pointer.send(QEvent::MouseButtonRelease, 3000);
    if (tapped != 1 || held != 1 || swiped) {
        qCritical() << "Reader source-duration checks failed" << tapped << held << swiped;
        return false;
    }
    return true;
}

// "Page as it is" still runs the reader's sleep and wake, and only the sleep picture skips the panel. A cover sleep
// screen redraws for the charger while the device sleeps.
bool checkReaderSleep(Window &window, const QString &config)
{
    auto *reader = window.readerWindow();
    auto *surface = window.windowHandle();
    auto *sleepView = window.findChild<QWidget *>("kindleSleepView");
    if (!reader || !surface || !sleepView)
        return false;
    const auto path = storage::Paths{ config }.preferences();
    const auto saved = storage::readPreferences(path).object;
    auto stock = saved;
    sleep::setDesign(stock, sleep::Design::Stock);
    if (!storage::writePreferences(path, stock))
        return false;
    window.simulatePowerEvent("goingToScreenSaver");
    const bool froze = !::kindle::displayFlushAllowed(*surface) && !sleepView->isVisible()
            && reader->isVisible() && surface->property("kobalt.inputBlocked").toBool();
    window.simulatePowerEvent("outOfScreenSaver");
    if (!froze || !::kindle::displayFlushAllowed(*surface)
        || surface->property("kobalt.inputBlocked").toBool() || !reader->isVisible()
        || !waitFor([&] { return reader->readyForPresentation(); })) {
        qCritical() << "Page as it is did not freeze the panel and wake the reader";
        return false;
    }
    if (!storage::writePreferences(path, saved))
        return false;
    window.simulatePowerEvent("goingToScreenSaver");
    const auto painted = [&] {
        return surface->property("kobalt.sleepPainted").toULongLong()
                == surface->property("kobalt.sleepRequested").toULongLong();
    };
    const auto first = surface->property("kobalt.sleepRequested").toULongLong();
    const bool shown = sleepView->isVisible() && painted();
    window.simulateBattery(57, true);
    // The migration fixture uses Cover alone, which has no battery tile to redraw.
    const bool tile = !qEnvironmentVariableIsSet("KOBALT_KINDLE_MIGRATION_CHECK");
    const bool redrawn = !tile || waitFor([&] {
        return surface->property("kobalt.sleepRequested").toULongLong() > first && painted();
    });
    window.simulatePowerEvent("outOfScreenSaver");
    window.simulateBattery(43, false);
    if (!shown || !redrawn || sleepView->isVisible()) {
        qCritical() << "Cover sleep screen did not show and follow the charger" << shown << redrawn;
        return false;
    }
    return waitFor([&] { return reader->readyForPresentation(); });
}
} // namespace kobalt::kindle
