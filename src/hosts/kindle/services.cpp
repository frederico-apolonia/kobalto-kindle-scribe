#include "services.h"
#include "device.h"
#include "dictionaries/stardict.h"
#include "support/strings.h"
#include "ui/controls/keyboard.h"
#include "ui/style/fonts.h"
#include <QDir>
#include <QKeyEvent>
#include <QTime>
#include <QWidget>

namespace kobalt::kindle {
namespace {
class Presentation final : public WindowPresentation
{
public:
    explicit Presentation(std::shared_ptr<Device> device) : device(std::move(device)) { }

    // Show the reader inside the host window's canvas on wake.
    void showReader(QWidget *reader, bool) override { reader->show(); }

    void pauseBackground(bool) override { }

    void resumeBackground() override { }

    void resumeAndRepaintBackground() override { }

    bool supportsSleepScreen() const override { return true; }

    // The display plugin turns the whole panel with the device, so the frame needs no rotation here.
    bool presentSleepScreen(QImage frame, Qt::ScreenOrientation, bool = false) override
    {
        if (frame.isNull())
            return false;
        device->setSleepFrame(std::move(frame));
        return true;
    }

    bool updateSleepScreen(QImage frame, const QRect &) override
    {
        return !device->sleepFrame().isNull() && presentSleepScreen(std::move(frame), {});
    }

    void clearSleepScreen() override { device->setSleepFrame({}); }

    void acceptHandoff(QDialog &, const std::function<void()> &accept) override { accept(); }

private:
    std::shared_ptr<Device> device;
};
} // namespace

QString userDictionaries(const QString &config)
{
    return QDir::cleanPath(QDir(config).absoluteFilePath("../dictionaries"));
}

ReaderHostServices readerServices(std::shared_ptr<Device> device, const QString &config)
{
    ReaderHostServices result;
    result.hardware.deviceName = QStringLiteral("Kindle");
    // The reader's back button returns to Kobalt's library; the library's More menu leaves the application.
    result.display.backButtonLabel = strings::get("library.title");
    // The Amazon screen saver is not available while Kobalt runs: the first design leaves the page as it is.
    result.lifecycle.showStockSleepScreen = true;
    // The Scribe panel is monochrome: colorDisplay stays unset.
    result.integrations.browserAvailable = [] { return false; };
    result.integrations.openBrowser = [](const QUrl &, QWidget *, BrowserMode) { return false; };
    result.lifecycle.clock = [] { return QTime::currentTime().toString("HH:mm"); };
    result.hardware.battery = [device] { return device->battery(); };
    result.hardware.observeBattery = [device](QObject *context, std::function<void()> changed) {
        QObject::connect(device.get(), &Device::batteryChanged, context, std::move(changed));
    };
    result.hardware.pageButtons = [] { return false; };
    result.hardware.reverseLandscapeButtons = [] { return false; };
    result.hardware.pageButtonDirection = [](QKeyEvent *) { return 0; };
    result.display.fontFamilies = [] { return QStringList{}; };
    result.display.uiFont = [] { return ui::interfaceFont(); };
    result.lifecycle.suspended = [device] { return device->sleeping(); };
    result.hardware.lightAvailable = [device] { return device->hasLight(); };
    result.integrations.kosyncSleepWake = true;
    result.display.screenRefreshSupported = [] { return true; };
    result.display.animationSupport = [] { return PageAnimationSupport::Unavailable; };
    result.display.cancelAnimation = [] { };
    result.hardware.light = [device](QWidget *) { return makeLight(device); };
    result.integrations.dictionary = [path = userDictionaries(config)] {
        return std::make_unique<FolderDictionaries>(path);
    };
    result.integrations.keyboard = ui::makeWidgetKeyboard;
    result.display.presentation = [device](QWidget *) {
        return std::make_unique<Presentation>(device);
    };
    return result;
}
} // namespace kobalt::kindle
