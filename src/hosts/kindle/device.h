#pragma once
#include "platform/api/reader_host_services.h"
#include <QImage>
#include <QProcess>
#include <QTimer>
#include <memory>
#include <optional>

namespace kobalt::kindle {
// The Kindle's LIPC tools. Native checks replace them.
struct DeviceCommands
{
    QString get = QStringLiteral("lipc-get-prop");
    QString set = QStringLiteral("lipc-set-prop");
    QString events = QStringLiteral("lipc-wait-event");
};

// The process's one front light, battery and power listener. powerd decides when the device sleeps; this only
// listens to it.
class Device final : public QObject
{
    Q_OBJECT
public:
    explicit Device(DeviceCommands commands, QObject *parent = nullptr);
    // Puts back the light levels found at startup, except those a gesture or a save committed. Waits for powerd.
    ~Device() override;

    // Read from /sys/class/power_supply on each call.
    BatteryStatus battery() const;

    // powerd exposes brightness and warmth as levels 0-24. Brightness is in percent here.
    bool hasLight() const { return brightness_.initial >= 0; }

    bool hasWarmth() const { return warmth_.initial >= 0; }

    int brightness() const;

    int warmth() const { return warmth_.current; }

    // Return the level asked for, or -1 without a light. powerd takes it later, without the caller waiting; a level
    // it refuses is undone.
    int setBrightness(int percent);
    int setWarmth(int level);
    // Keep the levels now set: the destructor restores nothing.
    void commitLight();

    void startLifecycle();

    bool sleeping() const { return sleeping_; }

    void setSleepFrame(QImage frame);

    const QImage &sleepFrame() const { return sleepFrame_; }

    // Runs one line of lipc-wait-event output, for KOBALT_KINDLE_SLEEP and the checks.
    void simulatePowerEvent(const QByteArray &line) { powerEvent(line); }
#ifdef KOBALT_KINDLE_NATIVE_TESTING
    void simulateBattery(int percent, bool charging)
    {
        simulatedBattery = BatteryStatus{ percent, charging, false };
        emit batteryChanged();
    }
#endif
    // Parses one line of lipc-wait-event output. Only the events the port acts on are accepted.
    static bool parsePowerEvent(const QByteArray &line, QByteArray *name, int *source);
signals:
    // The charger was plugged in or removed, or the kernel resumed for a moment while the device sleeps.
    void batteryChanged();
    void sleepingChanged(bool sleeping);
    void sleepFrameChanged();

private:
    struct Light
    {
        const char *name;
        int initial = -1; // Restored at exit.
        int current = -1; // Asked for last.
        int written = -1; // Taken by powerd last.
        bool failed = false; // A write failed, so powerd's level is not certain.
    };

    bool read(const char *name, int *value) const;
    bool write(Light &light, int level, int maximum);
    void writeNext();
    void writeFinished(bool ok);
    void startListener();
    void readEvents();
    void powerEvent(const QByteArray &line);

    DeviceCommands commands;
    Light brightness_{ "flIntensity" };
    Light warmth_{ "currentAmberLevel" };
    int maximumBrightness = 24;
    // At most one lipc-set-prop runs at a time.
    QProcess writer;
    QTimer writeTimeout;
    Light *writing = nullptr;
    int sending = 0;
    QProcess events;
    QByteArray pending;
    QTimer restart, chargerSettled;
    int failures = 0;
    bool listening = false, stopping = false;
    bool sleeping_ = false;
    QImage sleepFrame_;
#ifdef KOBALT_KINDLE_NATIVE_TESTING
    std::optional<BatteryStatus> simulatedBattery;
#endif
};

DeviceCommands deviceCommands();
std::shared_ptr<Device> makeDevice();
std::unique_ptr<LightControls> makeLight(std::shared_ptr<Device> device);
} // namespace kobalt::kindle
