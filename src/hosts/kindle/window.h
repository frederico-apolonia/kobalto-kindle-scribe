#pragma once
#include "hosts/shared/reader_lifecycle_controller.h"
#include "library/library_store.h"
#include <QWidget>
#include <functional>

class QStackedWidget;
class QLabel;

namespace kobalt::shell {
class StartScreen;
class WidgetCanvas;
} // namespace kobalt::shell

namespace kobalt::kindle {
class Device;

class Window final : public QWidget
{
    Q_OBJECT
public:
    // Books are only read, from `libraryRoot`.
    Window(storage::Paths paths, EngineFontInputs fonts, QString placeholder, QString libraryRoot);
    ~Window() override;
    void openBook(const QString &path, const QString &position = {},
                  const QString &fingerprint = {});
    void closeBook();

    ReaderWindow *readerWindow() const { return controller.window(); }

    QJsonObject savedState(const QString &path) const { return controller.savedState(path); }

    bool idle() const { return controller.idle(); }

    bool libraryContains(const QString &path) const;
    void startDeviceLifecycle();
    // Runs a line of lipc-wait-event output without a power event, for KOBALT_KINDLE_SLEEP and the checks.
    void simulatePowerEvent(const QByteArray &line);
#ifdef KOBALT_KINDLE_NATIVE_TESTING
    shell::WidgetCanvas *readerCanvas() const { return canvas; }

    void simulateBattery(int percent, bool charging);
#endif
signals:
    void bookOpened();
    void bookClosed();
    void bookFailed(QString error);

protected:
    void resizeEvent(QResizeEvent *) override;
    void closeEvent(QCloseEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

private:
    std::shared_ptr<Device> device;
    storage::Paths paths;
    // The controller can return orientation to the host during destruction.
    QPointer<QStackedWidget> stack;
    ReaderLifecycleController controller;
    library::Store store;
    QString openedKey, libraryRoot;
    shell::StartScreen *start;
    shell::WidgetCanvas *canvas;
    QLabel *sleepView, *retirementView;
    // The reader that sleepReader() put to sleep, until the device wakes.
    QPointer<ReaderWindow> sleptReader;
    bool closing = false, failed = false, layoutRepairPending = false;
    // The battery state the library's sleep screen shows.
    BatteryStatus sleepBattery;
    QSize readerPixels() const;
    void installLibrarySettings();
    // A change to the file that every book's settings share. The rest of the file stays as it was.
    void editPreferences(const std::function<void(QJsonObject &)> &edit);
    void sleepReader();
    void sleepingChanged(bool sleeping);
    void refreshLibrarySleepBattery();
    QImage librarySleepFrame(const BatteryStatus &battery) const;
    void updateSleepView();
};
} // namespace kobalt::kindle
