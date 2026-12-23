#include "device.h"
#include "support/main_thread.h"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QtMath>
#include <algorithm>
#include <csignal>
#include <unistd.h>
#include <utility>

namespace kobalt::kindle {
namespace {
const QString powerd = QStringLiteral("com.lab126.powerd");
constexpr int maximumWarmth = 24;
constexpr auto powerEvents =
        "goingToScreenSaver,outOfScreenSaver,wakeupFromSuspend,readyToSuspend,charging,notCharging";

// A hung call is cut off after this long.
constexpr int lipcMilliseconds = 3000;

QStringList setArguments(const char *name, int level)
{
    return { QStringLiteral("-i"), powerd, QString::fromLatin1(name), QString::number(level) };
}

// Waits for the tool: only for startup and exit, when no input can arrive.
bool lipc(const QString &program, const QStringList &arguments, QString *output = nullptr)
{
    mainthread::blocking("kindle-lipc");
    QProcess process;
    process.start(program, arguments);
    if (!process.waitForFinished(lipcMilliseconds)) {
        process.kill();
        process.waitForFinished(500);
        return false;
    }
    if (output)
        *output = QString::fromLatin1(process.readAllStandardOutput()).trimmed();
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

class Light final : public LightControls
{
public:
    explicit Light(std::shared_ptr<Device> device) : device(std::move(device)) { }

    ~Light() override { finishGesture(false); }

    bool initialize() override { return device->hasLight(); }

    bool hasWarmth() const override { return device->hasWarmth(); }

    int warmth() const override { return device->warmth(); }

    int warmthMinimum() const override { return 0; }

    int warmthMaximum() const override { return maximumWarmth; }

    int warmthStep() const override { return 1; }

    // Kindle's existing schedule remains owned by powerd.
    bool hasAutomaticWarmth() const override { return false; }

    bool automaticWarmth() const override { return false; }

    bool setAutomaticWarmth(bool) override { return false; }

    int setWarmth(int value) override { return device->setWarmth(value); }

    bool saveWarmth() override
    {
        device->commitLight();
        return true;
    }

    bool beginGesture() override
    {
        // A slider begins again on every step: keep the level from before the first one.
        if (active)
            return true;
        if (!initialize())
            return false;
        original = brightness();
        active = true;
        return true;
    }

    int setGestureLevel(int percent) override
    {
        return active ? device->setBrightness(percent) : -1;
    }

    void finishGesture(bool save) override
    {
        if (!active)
            return;
        active = false;
        if (save)
            device->commitLight();
        else
            device->setBrightness(original);
    }

    int brightness() const override { return device->brightness(); }

    bool gesturing() const override { return active; }

private:
    std::shared_ptr<Device> device;
    int original = 0;
    bool active = false;
};
} // namespace

Device::Device(DeviceCommands commands, QObject *parent)
    : QObject(parent), commands(std::move(commands))
{
    int value = 0;
    if (read("flIntensity", &value))
        brightness_.initial = brightness_.current = brightness_.written = value;
    if (read("flMaxIntensity", &value) && value > 0)
        maximumBrightness = value;
    if (read("currentAmberLevel", &value))
        warmth_.initial = warmth_.current = warmth_.written = value;
    qInfo("kindle light: brightness %d/%d warmth %d", brightness_.current, maximumBrightness,
          warmth_.current);
    // The gauge needs a moment to follow the charger, and a loose cable can plug and unplug several times.
    chargerSettled.setSingleShot(true);
    chargerSettled.setInterval(1500);
    connect(&chargerSettled, &QTimer::timeout, this, &Device::batteryChanged);
    writeTimeout.setSingleShot(true);
    writeTimeout.setInterval(lipcMilliseconds);
    connect(&writeTimeout, &QTimer::timeout, &writer, &QProcess::kill);
    connect(&writer, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        writeFinished(status == QProcess::NormalExit && code == 0);
    });
    // Queued: start() can report this before it returns, and the next write starts the same process.
    connect(
            &writer, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart)
                    writeFinished(false);
            },
            Qt::QueuedConnection);
}

Device::~Device()
{
    // No input is left to hold up: wait for powerd, so that the levels are back before the process ends.
    const mainthread::AllowBlocking allow("application quits");
    stopping = true;
    // Waiting below delivers what is still in the pipe, and the owner is being destroyed.
    events.disconnect(this);
    if (events.state() != QProcess::NotRunning) {
        // lipc-wait-event leaves a second process of its own behind; the group takes both.
        kill(-pid_t(events.processId()), SIGTERM);
        events.terminate();
        if (!events.waitForFinished(1000)) {
            events.kill();
            events.waitForFinished(1000);
        }
    }
    // The write on its way must land first, or it could undo the restore.
    if (writing && !writer.waitForFinished(lipcMilliseconds)) {
        writer.kill();
        writer.waitForFinished(500);
    }
    if (writing)
        writing->failed = true;
    for (const Light *light : { &brightness_, &warmth_ }) {
        if (light->initial >= 0 && (light->failed || light->written != light->initial)
            && !lipc(commands.set, setArguments(light->name, light->initial)))
            qWarning("kindle light: could not restore %s", light->name);
    }
}

// The gauge and the chargers are listed under /sys/class/power_supply. A battery that reports a capacity gives the
// percentage; any mains or USB supply that is online means the device is charging.
BatteryStatus Device::battery() const
{
#ifdef KOBALT_KINDLE_NATIVE_TESTING
    if (simulatedBattery)
        return *simulatedBattery;
#endif
    const QDir root(QStringLiteral("/sys/class/power_supply"));
    BatteryStatus result;
    bool plugged = false;
    for (const QString &name : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const auto value = [&](const char *file) {
            QFile data(root.filePath(name + QLatin1Char('/') + QLatin1String(file)));
            return data.open(QIODevice::ReadOnly) ? QString::fromLatin1(data.readAll()).trimmed()
                                                  : QString();
        };
        const QString type = value("type");
        if (type == QLatin1String("Battery") && result.percent < 0) {
            bool ok = false;
            const int capacity = value("capacity").toInt(&ok);
            if (!ok)
                continue;
            const QString status = value("status");
            result.percent = std::clamp(capacity, 0, 100);
            result.charging = status == QLatin1String("Charging");
            result.fullyCharged = status == QLatin1String("Full");
        } else if (type == QLatin1String("Mains") || type == QLatin1String("USB")) {
            plugged = plugged || value("online") == QLatin1String("1");
        }
    }
    if (plugged && result.percent >= 0 && !result.fullyCharged)
        result.charging = true;
    return result;
}

bool Device::read(const char *name, int *value) const
{
    QString text;
    if (!lipc(commands.get, { powerd, QString::fromLatin1(name) }, &text))
        return false;
    bool ok = false;
    const int parsed = text.toInt(&ok);
    if (ok)
        *value = parsed;
    return ok;
}

bool Device::write(Light &light, int level, int maximum)
{
    if (light.initial < 0)
        return false;
    light.current = std::clamp(level, 0, maximum);
    writeNext();
    return true;
}

// A drag changes the level faster than powerd takes it, so only the latest level is sent.
void Device::writeNext()
{
    if (writing || stopping)
        return;
    for (Light *light : { &brightness_, &warmth_ }) {
        if (light->current == light->written)
            continue;
        writing = light;
        sending = light->current;
        writeTimeout.start();
        writer.start(commands.set, setArguments(light->name, sending));
        return;
    }
}

void Device::writeFinished(bool ok)
{
    if (!writing)
        return;
    Light &light = *std::exchange(writing, nullptr);
    writeTimeout.stop();
    if (ok) {
        light.written = sending;
    } else {
        qWarning("kindle light: could not set %s", light.name);
        light.failed = true;
        // Show what powerd has, unless a newer level is waiting.
        if (light.current == sending)
            light.current = light.written;
    }
    writeNext();
}

int Device::brightness() const
{
    return maximumBrightness > 0 && hasLight()
            ? qRound(brightness_.current * 100.0 / maximumBrightness)
            : 0;
}

int Device::setBrightness(int percent)
{
    const int level = qRound(std::clamp(percent, 0, 100) * maximumBrightness / 100.0);
    return write(brightness_, level, maximumBrightness) ? brightness() : -1;
}

int Device::setWarmth(int level)
{
    return write(warmth_, level, maximumWarmth) ? warmth_.current : -1;
}

void Device::commitLight()
{
    for (Light *light : { &brightness_, &warmth_ })
        light->initial = light->current;
}

void Device::startLifecycle()
{
    if (listening)
        return;
    listening = true;
    restart.setSingleShot(true);
    connect(&restart, &QTimer::timeout, this, &Device::startListener);
    connect(&events, &QProcess::readyReadStandardOutput, this, &Device::readEvents);
    connect(&events, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && !stopping) {
            qWarning("kindle lifecycle: cannot start lipc-wait-event");
            restart.start(std::min(60000, 2000 << std::min(failures++, 5)));
        }
    });
    connect(&events, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        if (stopping)
            return;
        qWarning("kindle lifecycle: lipc-wait-event ended (%d), restarting", code);
        restart.start(std::min(60000, 1000 << std::min(failures++, 5)));
    });
    startListener();
}

void Device::startListener()
{
    events.setChildProcessModifier([] { setpgid(0, 0); });
    events.start(commands.events,
                 { QStringLiteral("-m"), powerd, QString::fromLatin1(powerEvents) });
}

bool Device::parsePowerEvent(const QByteArray &line, QByteArray *name, int *source)
{
    const QList<QByteArray> parts = line.simplified().split(' ');
    static const char *known[] = { "goingToScreenSaver", "outOfScreenSaver", "wakeupFromSuspend",
                                   "readyToSuspend",     "charging",         "notCharging" };
    if (parts.isEmpty() || std::none_of(std::begin(known), std::end(known), [&](const char *k) {
            return parts[0] == k;
        }))
        return false;
    bool ok = true;
    const int value = parts.size() > 1 ? parts[1].toInt(&ok) : 0;
    if (!ok)
        return false;
    *name = parts[0];
    *source = value;
    return true;
}

void Device::readEvents()
{
    failures = 0;
    pending += events.readAllStandardOutput();
    int newline;
    while ((newline = pending.indexOf('\n')) >= 0) {
        const QByteArray line = pending.left(newline);
        pending.remove(0, newline + 1);
        powerEvent(line);
    }
    if (pending.size() > 4096)
        pending.clear();
}

void Device::powerEvent(const QByteArray &line)
{
    QByteArray name;
    int source = 0;
    if (!parsePowerEvent(line, &name, &source))
        return;
    qInfo("kindle lifecycle: %s %d", name.constData(), source);
    // wakeupFromSuspend alone is the kernel resuming for a moment (a timer, or the charger being plugged in) and
    // powerd suspends again; only outOfScreenSaver means someone woke the device.
    if (name == "goingToScreenSaver" || name == "outOfScreenSaver") {
        const bool next = name == "goingToScreenSaver";
        if (next != sleeping_) {
            sleeping_ = next;
            emit sleepingChanged(next);
        }
    } else if (name == "wakeupFromSuspend") {
        emit batteryChanged();
    } else if (name == "charging" || name == "notCharging") {
        chargerSettled.start();
    }
}

void Device::setSleepFrame(QImage frame)
{
    sleepFrame_ = std::move(frame);
    emit sleepFrameChanged();
}

DeviceCommands deviceCommands()
{
    DeviceCommands commands;
#ifdef KOBALT_KINDLE_NATIVE_TESTING
    // Native checks must never invoke host power commands.
    commands.get = commands.set = commands.events =
            QStringLiteral("/nonexistent/kobalt-kindle-device");
    if (qEnvironmentVariableIsSet("KOBALT_KINDLE_TEST_LIPC_GET"))
        commands.get = qEnvironmentVariable("KOBALT_KINDLE_TEST_LIPC_GET");
    if (qEnvironmentVariableIsSet("KOBALT_KINDLE_TEST_LIPC_SET"))
        commands.set = qEnvironmentVariable("KOBALT_KINDLE_TEST_LIPC_SET");
    if (qEnvironmentVariableIsSet("KOBALT_KINDLE_TEST_LIPC_EVENTS"))
        commands.events = qEnvironmentVariable("KOBALT_KINDLE_TEST_LIPC_EVENTS");
#endif
    return commands;
}

std::shared_ptr<Device> makeDevice()
{
    return std::make_shared<Device>(deviceCommands());
}

std::unique_ptr<LightControls> makeLight(std::shared_ptr<Device> device)
{
    return std::make_unique<Light>(std::move(device));
}
} // namespace kobalt::kindle
