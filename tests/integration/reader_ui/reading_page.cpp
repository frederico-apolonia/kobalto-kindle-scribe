#include <QPushButton>
#include "reader_ui.h"
#include "platform/api/reader_refresh.h"
#include "app/reader/settings/controls/slot_map.h"
#include "app/reader/views/reading_page.h"
#include "reading/header_footer.h"
#include "support/strings.h"
#include "tests/support/paint_regions.h"
#include "ui/controls/indicators/battery_indicator.h"
#include "ui/controls/text.h"
#include "ui/style/fonts.h"
#include "ui/style/metrics.h"
#include "ui/style/private_text.h"
#include "ui/style/theme.h"
#include "ui/style/widget_theme.h"
#include <QDir>
#include <QPainter>
#include <QScopeGuard>
#include <QTest>
#include <QtMath>

using namespace kobalt;
using test::PaintRegions;

// Only an isolated count correction can wait for the next strip redraw.
void ReaderUiTests::chapterCountRepaint()
{
    ReadingPage page(nullptr, [] { });
    page.resize(900, 1200);
    page.setFont(ui::headerFooterFont());
    page.chrome = headerfooter::presetLayout(headerfooter::Preset::Default);
    page.image = QImage(page.size(), QImage::Format_RGB32);
    page.image.fill(Qt::white);
    auto &count = page.slotContents[3].text;
    count = QStringLiteral("32");
    page.refreshContent();
    const auto estimate = page.footerImage();
    QVERIFY(!estimate.isNull());
    count = QStringLiteral("19");
    page.deferChapterCount = true;
    page.refreshContent();
    QCOMPARE(page.footerImage(), estimate);
    QCOMPARE(count, QStringLiteral("19"));
    page.refreshStrips();
    const auto exact = page.footerImage();
    QVERIFY(exact != estimate);
    count = QStringLiteral("18");
    page.slotContents[5].text = QStringLiteral("11%");
    page.deferChapterCount = true;
    page.refreshContent();
    QVERIFY(page.footerImage() != exact);
    const auto both = page.footerImage();
    page.refreshStrips();
    QCOMPARE(page.footerImage(), both);
}

void ReaderUiTests::pagePaintsPaperAroundBody_data()
{
    variants();
}

void ReaderUiTests::pagePaintsPaperAroundBody()
{
    QFETCH(bool, dark);
    QFETCH(int, ppi);
    ui::setDensity(ppi);
    ReadingPage page(nullptr, [] { });
    kobalt::ui::WidgetTheme::setDark(&page, dark);
    page.resize(400, 600);
    page.slotContents[0].text = "09:00";
    page.slotContents[4].text = "2 / 10";
    page.refreshContent();
    const auto paper = ui::themeColors(dark).paper;
    const int top = page.topHeight(), bottom = page.bottomHeight();
    QVERIFY(top > 0 && bottom > 0);
    const QSize body(page.width(), page.height() - top - bottom);
    const ReaderRefreshPage &refreshPage = page;
    QVERIFY(refreshPage.bodyImage().isNull());
    const auto blank = page.snapshot();
    const auto sleeping = page.snapshot(true);
    QCOMPARE(blank.pixelColor(0, top), paper);
    QCOMPARE(sleeping.pixelColor(0, top), paper);

    const auto checkBody = [&](QImage image) {
        page.image = image;
        page.refreshContent();
        const auto captured = refreshPage.bodyImage();
        QCOMPARE(captured, image);
        QCOMPARE(captured.cacheKey(), image.cacheKey());
        QCOMPARE(refreshPage.imageKey(), image.cacheKey());
        for (const bool sleep : { false, true }) {
            // The old paint order put opaque paper under the body. The
            // empty page supplies the same header and footer for each case.
            auto expected = sleep ? sleeping : blank;
            QPainter painter(&expected);
            painter.drawImage(0, top, image);
            painter.end();
            QCOMPARE(page.snapshot(sleep), expected);
        }
    };
    for (const auto format : { QImage::Format_RGB32, QImage::Format_RGBX8888 }) {
        QImage image(body, format);
        image.fill(QColor(137, 85, 63));
        checkBody(image);
    }
    QImage shortBody(body - QSize(3, 5), QImage::Format_RGB32);
    shortBody.fill(Qt::red);
    checkBody(shortBody);
    QImage translucent(body, QImage::Format_ARGB32_Premultiplied);
    translucent.fill(QColor(23, 120, 180, 104));
    checkBody(translucent);
    QImage retina(body, QImage::Format_RGB32);
    retina.fill(Qt::blue);
    retina.setDevicePixelRatio(2);
    checkBody(retina);

    QImage opaque(body, QImage::Format_RGB32);
    opaque.fill(Qt::green);
    checkBody(opaque);
    // Keep a sentinel outside a clipped, mirrored widget render. The
    // clip crosses both strips and the body.
    QImage actual(page.size() + QSize(14, 16), QImage::Format_RGB32);
    actual.fill(Qt::magenta);
    auto expected = actual;
    const auto prepare = [&](QPainter &painter) {
        painter.translate(page.width() + 7, 8);
        painter.scale(-1, 1);
        painter.setClipRect(23, 3, page.width() / 2, page.height() - 6);
    };
    {
        QPainter painter(&expected);
        prepare(painter);
        painter.drawImage(0, 0, page.snapshot());
    }
    {
        QPainter painter(&actual);
        prepare(painter);
        page.render(&painter);
    }
    QCOMPARE(actual, expected);

    page.reflowLayout.margins = QMargins(22, 25, 22, 25);
    page.setViewportTransition(true);
    const auto transition = page.snapshot();
    QCOMPARE(transition.pixelColor(0, top), paper);
    QVERIFY(transition.copy(0, top, body.width(), body.height())
            != blank.copy(0, top, body.width(), body.height()));
    page.image = {};
    page.refreshContent();
    QCOMPARE(page.snapshot(), transition);
}

// Checks that strip changes leave the reading body unpainted, and strip captures match full-page crops.
void ReaderUiTests::readingStripChangesLeaveBodyUnpainted_data()
{
    variants();
}

void ReaderUiTests::readingStripChangesLeaveBodyUnpainted()
{
    QFETCH(bool, dark);
    QFETCH(int, ppi);
    ui::setDensity(ppi);
    ReadingPage page(nullptr, [] { });
    page.setFont(ui::headerFooterFont());
    kobalt::ui::WidgetTheme::setDark(&page, dark);
    auto colors = page.palette();
    colors.setColor(QPalette::Window, dark ? Qt::black : Qt::white);
    colors.setColor(QPalette::WindowText, dark ? Qt::white : Qt::black);
    page.setPalette(colors);
    page.resize(400, 600);
    page.image = QImage(400, 480, QImage::Format_RGB32);
    page.image.fill(Qt::white);
    page.slotContents[0].text = "09:04";
    page.slotContents[3].text = "24 left";
    page.slotContents[5].text = "11.4%";
    page.refreshContent();
    page.show();
    QCoreApplication::processEvents();
    PaintRegions paints;
    page.installEventFilter(&paints);
    // Jost draws 4 and 5 at different ink widths, but they must occupy one cell.
    for (const auto &change :
         { qMakePair(0, QStringLiteral("09:05")), qMakePair(3, QStringLiteral("25 left")),
           qMakePair(5, QStringLiteral("11.5%")) }) {
        const bool footer = headerfooter::footerSlot(change.first);
        const int pixels = footer ? page.footerTextPixels() : page.headerTextPixels();
        const auto font = ui::headerFooterFont(pixels);
        const auto advance = [&font](const QString &text) {
            return ui::interfaceTextWidth(text, font, ui::TextDigits::Tabular);
        };
        const int digit = advance(QStringLiteral("4"));
        QCOMPARE(digit, advance(QStringLiteral("5")));
        QCOMPARE(advance(page.slotContents[change.first].text), advance(change.second));
        paints.painted = {};
        page.slotContents[change.first].text = change.second;
        page.refreshContent();
        QCoreApplication::processEvents();
        QVERIFY(!paints.painted.isEmpty());
        QVERIFY(paints.painted.boundingRect().width() <= digit);
        QVERIFY(!paints.painted.intersects(
                QRect(0, page.topHeight(), page.width(),
                      page.height() - page.topHeight() - page.bottomHeight())));
    }
    QVERIFY(!platform::isPageTurnRefresh(&page));
    paints.painted = {};
    page.refreshContent();
    QCoreApplication::processEvents();
    QVERIFY(paints.painted.isEmpty());
    for (const auto size : { QSize(400, 600), QSize(600, 400) }) {
        page.resize(size);
        for (const auto &stripSize : { QStringLiteral("small"), QStringLiteral("large") }) {
            page.chrome.headerSize = page.chrome.footerSize = headerfooter::legacySize(stripSize);
            for (const bool bookmarked : { false, true }) {
                page.bookmarked = bookmarked;
                page.refreshContent();
                const auto frame = page.snapshot();
                QCOMPARE(page.stripSnapshot(false),
                         frame.copy(0, 0, page.width(), page.topHeight()));
                QCOMPARE(page.stripSnapshot(true),
                         frame.copy(0, page.height() - page.bottomHeight(), page.width(),
                                    page.bottomHeight()));
            }
        }
    }
    // Only the replacement toolbar owns the refresh decision during a rebuild.
    QWidget previousControls(&page);
    previousControls.setObjectName("readingMenuControlsTop");
    page.setRefreshControls(&previousControls);
    QVERIFY(page.isRefreshToolbar(&previousControls));
    previousControls.show();
    QWidget controls(&page);
    controls.hide();
    page.setRefreshControls(&controls);
    QVERIFY(!page.isRefreshToolbar(&previousControls));
    QVERIFY(page.isRefreshToolbar(&controls));

    page.chrome.slotFields.fill(headerfooter::Field::Nothing);
    for (const bool progress : { true, false }) {
        page.chrome.progressBar = progress;
        page.refreshContent();
        QVERIFY(page.stripSnapshot(false).isNull());
        if (progress)
            QCOMPARE(page.stripSnapshot(true),
                     page.snapshot().copy(0, page.height() - page.bottomHeight(), page.width(),
                                          page.bottomHeight()));
        else
            QVERIFY(page.stripSnapshot(true).isNull());
    }
}

// The page and the slot preview keep independent strip sizes at every interface text size.
void ReaderUiTests::stripSizesIgnoreInterfaceText()
{
    using namespace headerfooter;
    const auto restore = qScopeGuard([ppi = ui::density(), percent = ui::interfaceTextSize()] {
        ui::setDensity(ppi);
        ui::setInterfaceTextSize(percent);
    });
    for (int ppi : { 300, 212 }) {
        ui::setDensity(ppi);
        ui::setInterfaceTextSize(100);
        ReadingPage page(nullptr, [] { });
        page.slotContents[0].text = "09:04";
        page.slotContents[5].text = "42%";
        reader::SlotMap preview(nullptr, false);
        preview.resize(ui::px(900), preview.sizeHint().height());
        preview.show();
        for (int size = smallSize; size <= maximumSize; ++size) {
            page.chrome.headerSize = size;
            page.chrome.footerSize = maximumSize + smallSize - size;
            preview.setSlots(page.chrome, page.slotContents);
            const auto sample = preview.grab().toImage();
            for (int percent = 105; percent <= ui::maximumInterfaceTextSize; percent += 5) {
                ui::setInterfaceTextSize(percent);
                QCOMPARE(page.headerTextPixels(), ui::px(page.chrome.headerSize));
                QCOMPARE(page.footerTextPixels(), ui::px(page.chrome.footerSize));
                preview.setSlots(page.chrome, page.slotContents);
                QCOMPARE(preview.grab().toImage(), sample);
            }
            ui::setInterfaceTextSize(100);
        }
    }
}

// Checks that chapter page counts stay complete in every strip slot when a long chapter title must be shortened.
void ReaderUiTests::chapterPageSurvivesLongTitles_data()
{
    variants();
}

void ReaderUiTests::chapterPageSurvivesLongTitles()
{
    QFETCH(bool, dark);
    QFETCH(int, ppi);
    const int previousDensity = ui::density();

    struct Restore
    {
        int density;

        ~Restore() { ui::setDensity(density); }
    } restore{ previousDensity };

    ui::setDensity(ppi);
    ReadingPage page(nullptr, [] { });
    page.resize(ui::px(500), ui::px(700));
    page.setFont(ui::headerFooterFont());
    page.image = QImage(page.size(), QImage::Format_RGB32);
    page.image.fill(dark ? Qt::black : Qt::white);
    auto palette = page.palette();
    palette.setColor(QPalette::Window, dark ? Qt::black : Qt::white);
    palette.setColor(QPalette::WindowText, dark ? Qt::white : Qt::black);
    page.setPalette(palette);
    page.chrome.progressBar = false;
    reader::SlotMap preview(nullptr, false);
    preview.setPalette(palette);
    preview.resize(ui::px(1000), preview.sizeHint().height());
    preview.show();
    headerfooter::Values values;
    values.chapter =
            QStringLiteral("A techjogok munkavállalói jogok: a Para és a tuvlapok ").repeated(4);
    values.chapterPage = 123;
    values.chapterPages = 456;
    for (const auto &size : { QStringLiteral("small"), QStringLiteral("large") }) {
        page.chrome.headerSize = page.chrome.footerSize = headerfooter::legacySize(size);
        for (int slot = 0; slot < headerfooter::slotCount; ++slot) {
            page.chrome.slotFields.fill(headerfooter::Field::Nothing);
            page.slotContents = {};
            page.chrome.slotFields[slot] = headerfooter::Field::ChapterAndPage;
            const auto content =
                    headerfooter::content(headerfooter::Field::ChapterAndPage, values, slot % 2);
            page.slotContents[slot] = content;
            auto font = page.font();
            font.setPixelSize(slot < 3 ? page.headerTextPixels() : page.footerTextPixels());
            const int ribbon = slot < 3
                    ? qRound(page.width() * .036) + ui::metrics::reading::headerTextGap
                    : 0;
            const int room = page.width() - 2 * ui::metrics::reading::headerSide
                    - (slot % 3 == 1           ? 2 * ribbon
                               : slot % 3 == 2 ? ribbon
                                               : 0);
            const auto fitted = ui::headerFooterText(content, font, room);
            const auto width = [&font](const QString &text) {
                return ui::interfaceTextWidth(text, font, ui::TextDigits::Tabular);
            };
            QVERIFY(fitted.endsWith(content.chapterPosition));
            QVERIFY(fitted.contains(QChar(0x2026)));
            QVERIFY(width(fitted) <= room);
            const auto ellipsisAndPage =
                    strings::get("reader.chapter_position")
                            .arg(QString(QChar(0x2026)), content.chapterPosition);
            QCOMPARE(ui::headerFooterText(content, font, width(ellipsisAndPage)), ellipsisAndPage);
            QCOMPARE(ui::headerFooterText(content, font, width(content.chapterPosition)),
                     content.chapterPosition);
            QCOMPARE(ui::headerFooterText(content, font, width(content.text)), content.text);
            page.refreshContent();
            const auto actual = page.snapshot();
            const auto captures = qEnvironmentVariable("KOBALT_CAPTURE_HEADER_FOOTER");
            if (!captures.isEmpty()) {
                QVERIFY(QDir().mkpath(captures));
                const auto band = slot < 3 ? page.headerTextRect() : page.footerTextRect();
                QVERIFY(actual.copy(band).save(captures
                                               + QString("/strip-%1-%2-%3-%4.png")
                                                         .arg(dark ? "dark" : "light")
                                                         .arg(ppi)
                                                         .arg(size)
                                                         .arg(slot)));
            }
            // A plain field with the complete page suffix must produce the same pixels.
            page.slotContents[slot] = {};
            page.slotContents[slot].text = fitted;
            page.refreshContent();
            QCOMPARE(actual, page.snapshot());

            reader::SlotContents contents{};
            contents[slot] = content;
            preview.setSlots(page.chrome, contents);
            auto *cell = preview.cell(slot);
            const int inset = ui::metrics::list::lineInset;
            const int previewRoom = cell->width()
                    - (slot % 3 == 0 ? int(ui::metrics::reading::headerSide) : inset)
                    - (slot % 3 == 2 ? int(ui::metrics::reading::headerSide) : inset);
            const auto previewImage = cell->grab().toImage();
            contents[slot] = {};
            contents[slot].text = ui::headerFooterText(content, font, previewRoom);
            QVERIFY(contents[slot].text.endsWith(content.chapterPosition));
            preview.setSlots(page.chrome, contents);
            QCOMPARE(previewImage, cell->grab().toImage());
        }
    }
    auto font = ui::headerFooterFont(24);
    for (const auto &title :
         { QStringLiteral("第一章　とても長い章の名前").repeated(20),
           QStringLiteral("A title containing · 9 of 10 · and more text ").repeated(10) }) {
        values.chapter = title;
        const auto content =
                headerfooter::content(headerfooter::Field::ChapterAndPage, values, false);
        const auto fitted = ui::headerFooterText(content, font, ui::px(250));
        QVERIFY(fitted.endsWith(content.chapterPosition));
        QVERIFY(ui::interfaceTextWidth(fitted, font) <= ui::px(250));
    }
}

void ReaderUiTests::batteryTextAlignment_data()
{
    variants();
}

void ReaderUiTests::batteryTextAlignment()
{
    QFETCH(bool, dark);
    QFETCH(int, ppi);
    const int previousDensity = ui::density();

    struct Restore
    {
        int density;

        ~Restore() { ui::setDensity(density); }
    } restore{ previousDensity };

    ui::setDensity(ppi);
    ReadingPage page(nullptr, [] { });
    kobalt::ui::WidgetTheme::setDark(&page, dark);
    page.resize(ui::px(800), ui::px(1000));
    page.image = QImage(page.size(), QImage::Format_RGB32);
    const auto paper = dark ? Qt::black : Qt::white;
    page.image.fill(paper);
    auto palette = page.palette();
    palette.setColor(QPalette::Window, paper);
    palette.setColor(QPalette::WindowText, dark ? Qt::white : Qt::black);
    page.setPalette(palette);
    page.chrome.slotFields.fill(headerfooter::Field::Nothing);
    page.chrome.slotFields[2] = page.chrome.slotFields[5] = headerfooter::Field::BatteryPercent;
    page.chrome.progressBar = false;
    const auto inkBounds = [dark](const QImage &image, QRect area) {
        QRect ink;
        for (int y = area.top(); y <= area.bottom(); ++y)
            for (int x = area.left(); x <= area.right(); ++x)
                if (dark ? qGray(image.pixel(x, y)) > 128 : qGray(image.pixel(x, y)) < 128)
                    ink = ink.united(QRect(x, y, 1, 1));
        return ink;
    };
    ui::BatteryIndicator status(nullptr);
    status.setPalette(ui::readerPalette(status.palette(), dark));
    status.setFont(ui::interfaceFont(ui::metrics::panel::batteryText));
    for (int scale : { 1, 2 }) {
        for (int percent : { -1, 9, 50, 100 }) {
            for (bool charging : { false, true }) {
                status.setStatus(percent, charging);
                QImage image(status.size() * scale, QImage::Format_RGB32);
                image.setDevicePixelRatio(scale);
                image.fill(paper);
                QPainter painter(&image);
                status.render(&painter);
                painter.end();
                const int split = (status.width() - ui::metrics::panel::batteryIconSize) * scale;
                const auto text = inkBounds(image, QRect(0, 0, split, image.height()));
                const auto icon =
                        inkBounds(image, QRect(split, 0, image.width() - split, image.height()));
                QVERIFY(!text.isEmpty() && !icon.isEmpty());
                const auto context = QString("status %1 charging=%2 scale=%3 text=%4,%5 icon=%6,%7")
                                             .arg(percent)
                                             .arg(charging)
                                             .arg(scale)
                                             .arg(text.top())
                                             .arg(text.height())
                                             .arg(icon.top())
                                             .arg(icon.height())
                                             .toUtf8();
                QVERIFY2(qAbs(text.top() + text.bottom() - icon.top() - icon.bottom()) <= 2 * scale,
                         context.constData());
                const auto capture = qEnvironmentVariable("KOBALT_STATUS_BATTERY_CAPTURE");
                if (!capture.isEmpty()) {
                    QVERIFY(QDir().mkpath(capture));
                    QVERIFY(image.save(capture
                                       + QString("/status-%1-%2-%3x-%4-%5.png")
                                                 .arg(dark ? "dark" : "light")
                                                 .arg(ppi)
                                                 .arg(scale)
                                                 .arg(percent)
                                                 .arg(charging ? "charging" : "battery")));
                }
            }
        }
    }
    for (const auto &family : { QStringLiteral("Libron"), QStringLiteral("Ancizar Serif"),
                                ui::chromeFont(24).family() }) {
        auto font = ui::headerFooterFont(24);
        font.setFamily(family);
        page.setFont(font);
        int previousIconHeight = 0, smallIconHeight = 0;
        for (const int size : { 24, 26, 28, 48 }) {
            page.chrome.headerSize = page.chrome.footerSize = size;
            const int step = (size - 24) / 2;
            QCOMPARE(page.topHeight(), ui::px(size == 26 ? 48 : 48 + step * 4));
            QCOMPARE(page.bottomHeight(), ui::px(size == 26 ? 48 : 48 + step * 4));
            QCOMPARE(page.headerTextPixels(), ui::px(24 + step * 2));
            QCOMPARE(page.footerTextPixels(), ui::px(24 + step * 2));
            int iconHeight = 0;
            int textHeights[2] = {};
            for (int percent : { 9, 50, 100 }) {
                headerfooter::Values values;
                values.deviceStatus = true;
                values.battery = percent;
                page.slotContents[2] = page.slotContents[5] =
                        headerfooter::content(headerfooter::Field::BatteryPercent, values, false);
                page.refreshContent();
                const auto image = page.snapshot();
                for (bool footer : { false, true }) {
                    const auto band = footer ? page.footerTextRect() : page.headerTextRect();
                    const int pixels = footer ? page.footerTextPixels() : page.headerTextPixels();
                    const int iconLeft = page.width() - ui::metrics::reading::headerSide
                            - qCeil(ui::batteryWidth(qRound(pixels * .75)));
                    const auto text = inkBounds(image,
                                                QRect(0, band.top(),
                                                      iconLeft - ui::metrics::reading::batteryGap,
                                                      band.height()));
                    const auto icon = inkBounds(
                            image,
                            QRect(iconLeft, band.top(), page.width() - iconLeft, band.height()));
                    QVERIFY(!text.isEmpty() && !icon.isEmpty());
                    const auto context = QString("%1 %2 %3 footer=%4 text=%5,%6 icon=%7,%8")
                                                 .arg(family)
                                                 .arg(size)
                                                 .arg(percent)
                                                 .arg(footer)
                                                 .arg(text.top())
                                                 .arg(text.height())
                                                 .arg(icon.top())
                                                 .arg(icon.height())
                                                 .toUtf8();
                    QVERIFY2(qAbs(text.top() + text.bottom() - icon.top() - icon.bottom()) <= 2,
                             context.constData());
                    QVERIFY2(qAbs(text.height() - icon.height()) <= 3, context.constData());
                    if (textHeights[footer])
                        QVERIFY2(qAbs(text.height() - textHeights[footer]) <= 1,
                                 context.constData());
                    textHeights[footer] = text.height();
                    if (!footer) {
                        if (iconHeight)
                            QCOMPARE(icon.height(), iconHeight);
                        iconHeight = icon.height();
                    }
                }
            }
            QVERIFY(iconHeight >= previousIconHeight);
            if (size == 24)
                smallIconHeight = iconHeight;
            if (size >= 28)
                QVERIFY(iconHeight > smallIconHeight);
            previousIconHeight = iconHeight;
        }
    }
}
