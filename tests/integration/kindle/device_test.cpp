#include "device.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
#include <cstdlib>

using namespace kobalt::kindle;

namespace {
void check(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

void write(const QString &path, QByteArray data, bool executable = false)
{
    QFile file(path);
    check(file.open(QIODevice::WriteOnly), "Cannot create device fixture");
    check(file.write(data) == data.size(), "Cannot write device fixture");
    file.close();
    if (executable)
        check(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
              "Cannot make fixture executable");
}

QByteArray read(const QString &path)
{
    QFile file(path);
    check(file.open(QIODevice::ReadOnly), "Cannot read device fixture");
    return file.readAll().trimmed();
}

bool wait(const std::function<bool()> &ready, int milliseconds = 4000)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < milliseconds) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    return ready();
}

void checkEventParsing()
{
    QByteArray name;
    int source = -1;
    check(Device::parsePowerEvent("goingToScreenSaver 2\n", &name, &source)
                  && name == "goingToScreenSaver" && source == 2,
          "Power event with its source was not parsed");
    check(Device::parsePowerEvent("notCharging", &name, &source) && source == 0,
          "Power event without a source was not parsed");
    check(!Device::parsePowerEvent("usbPlugIn 1", &name, &source)
                  && !Device::parsePowerEvent("outOfScreenSaver now", &name, &source)
                  && !Device::parsePowerEvent("", &name, &source),
          "An unknown or malformed power event was accepted");
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    check(argc == 2 && QDir().mkpath(QString::fromLocal8Bit(argv[1])),
          "Pass an ignored test directory");
    QTemporaryDir temporary(QString::fromLocal8Bit(argv[1]) + "/device-XXXXXX");
    check(temporary.isValid(), "Cannot create device test directory");
    const auto root = temporary.path();
    checkEventParsing();

    write(root + "/flIntensity", "18");
    write(root + "/flMaxIntensity", "24");
    write(root + "/currentAmberLevel", "4");
    auto escaped = root;
    escaped.replace('\'', "'\\''");
    const auto prefix = ("#!/bin/sh\nroot='" + escaped + "'\n").toUtf8();
    write(root + "/get", prefix + "cat \"$root/$2\"\n", true);
    write(root + "/set", prefix + "printf '%s\\n' \"$4\" > \"$root/$3\"\n", true);
    write(root + "/events",
          "#!/bin/sh\nprintf 'goingToScreenSaver 2\\nwakeupFromSuspend 2\\noutOfScreenSaver 2\\n"
          "charging\\n'\nexec sleep 30\n",
          true);
    const DeviceCommands commands{ root + "/get", root + "/set", root + "/events" };

    auto device = std::make_shared<Device>(commands);
    check(device->hasLight() && device->hasWarmth() && device->brightness() == 75
                  && device->warmth() == 4,
          "Initial light readback");
    {
        auto light = makeLight(device);
        // The slider begins the gesture again on every step.
        check(light->beginGesture() && light->setGestureLevel(50) == 50 && light->beginGesture()
                      && light->setGestureLevel(25) == 25 && read(root + "/flIntensity") == "6",
              "Brightness steps did not reach powerd");
        light->finishGesture(false);
        check(read(root + "/flIntensity") == "18" && light->brightness() == 75,
              "A cancelled gesture did not restore the level from before it");
        check(light->beginGesture() && light->setGestureLevel(50) == 50, "Commit setup");
        light->finishGesture(true);
        check(light->setWarmth(12) == 12 && read(root + "/currentAmberLevel") == "12",
              "Warmth did not reach powerd");
    }
    device.reset();
    check(read(root + "/flIntensity") == "12" && read(root + "/currentAmberLevel") == "4",
          "Exit must keep committed levels and restore the others");

    device = std::make_shared<Device>(commands);
    QByteArray transitions;
    int battery = 0;
    QObject::connect(device.get(), &Device::sleepingChanged,
                     [&](bool sleeping) { transitions += sleeping ? 's' : 'w'; });
    QObject::connect(device.get(), &Device::batteryChanged, [&] { ++battery; });
    device->startLifecycle();
    check(wait([&] { return transitions == "sw" && battery >= 2; }),
          "Sleep, wake, kernel resume or charger events were lost");
    check(!device->sleeping(), "The device did not wake");
    device->simulatePowerEvent("goingToScreenSaver 4");
    device->simulatePowerEvent("goingToScreenSaver 4");
    device->simulatePowerEvent("readyToSuspend");
    check(device->sleeping() && transitions == "sws", "A repeated sleep event changed state twice");
    device.reset();
    std::puts("Kindle power events, light gestures, commit and restore passed.");
    return 0;
}
