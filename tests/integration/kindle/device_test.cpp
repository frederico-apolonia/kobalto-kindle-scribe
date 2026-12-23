#include "device.h"
#include "support/main_thread.h"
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
    // Holds a write while "hold" exists, refuses it while "refuse" exists, and notes overlapping ones.
    write(root + "/set",
          prefix
                  + "mkdir \"$root/busy\" 2>/dev/null || echo overlap >> \"$root/writes\"\n"
                    "tries=0\n"
                    "while [ -e \"$root/hold\" ] && [ $tries -lt 500 ]; do sleep 0.01; "
                    "tries=$((tries+1)); done\n"
                    "if [ -e \"$root/refuse\" ]; then rmdir \"$root/busy\"; exit 1; fi\n"
                    "printf '%s\\n' \"$4\" > \"$root/$3\"\n"
                    "echo \"$3 $4\" >> \"$root/writes\"\n"
                    "rmdir \"$root/busy\"\n",
          true);
    write(root + "/events",
          prefix
                  + "printf 'goingToScreenSaver 2\\nwakeupFromSuspend 2\\noutOfScreenSaver 2\\n"
                    "charging\\n'\n: > \"$root/sent\"\nexec sleep 30\n",
          true);
    const DeviceCommands commands{ root + "/get", root + "/set", root + "/events" };

    const auto level = [&](const char *name) { return read(root + '/' + name); };
    const auto hold = [&] { write(root + "/hold", ""); };
    const auto release = [&] { check(QFile::remove(root + "/hold"), "Release the writes"); };

    auto device = std::make_shared<Device>(commands);
    check(device->hasLight() && device->hasWarmth() && device->brightness() == 75
                  && device->warmth() == 4,
          "Initial light readback");
    {
        auto light = makeLight(device);
        int blocked = 0;
        const kobalt::mainthread::Interaction reading([] { return true; });
        kobalt::mainthread::setViolationHandler([&](const char *) { ++blocked; });
        hold();
        QElapsedTimer elapsed;
        elapsed.start();
        // The slider begins the gesture again on every step.
        check(light->beginGesture() && light->setGestureLevel(50) == 50 && light->beginGesture()
                      && light->setGestureLevel(25) == 25 && light->setGestureLevel(100) == 100
                      && light->setWarmth(12) == 12 && light->brightness() == 100,
              "A level was not taken while powerd was busy");
        check(elapsed.elapsed() < 1000 && blocked == 0, "A light change waited for powerd");
        kobalt::mainthread::setViolationHandler({});
        release();
        check(wait([&] { return level("currentAmberLevel") == "12"; })
                      && level("writes") == "flIntensity 12\nflIntensity 24\ncurrentAmberLevel 12",
              "Waiting brightness steps must collapse into the latest one");
        light->finishGesture(false);
        check(light->brightness() == 75 && wait([&] { return level("flIntensity") == "18"; }),
              "A cancelled gesture did not restore the level from before it");
        check(light->beginGesture() && light->setGestureLevel(50) == 50, "Commit setup");
        light->finishGesture(true);
        check(light->setWarmth(8) == 8, "Uncommitted warmth");
    }
    // Exit while a write is still on its way.
    device.reset();
    check(level("flIntensity") == "12" && level("currentAmberLevel") == "12",
          "Exit must keep committed levels and restore the others");

    device = std::make_shared<Device>(commands);
    {
        auto light = makeLight(device);
        hold();
        // powerd is still busy with 100% when 25% is committed.
        check(light->beginGesture() && light->setGestureLevel(100) == 100
                      && light->setGestureLevel(25) == 25,
              "Pending commit setup");
        light->finishGesture(true);
        check(light->beginGesture() && light->setGestureLevel(75) == 75, "Uncommitted setup");
        release();
    }
    device.reset();
    check(level("flIntensity") == "6", "A committed level still on its way was lost at exit");

    device = std::make_shared<Device>(commands);
    write(root + "/refuse", "");
    check(device->setBrightness(100) == 100 && wait([&] { return device->brightness() == 25; })
                  && level("flIntensity") == "6",
          "A level powerd refused must not be shown");
    check(QFile::remove(root + "/refuse"), "Accept writes again");
    device.reset();
    check(level("flIntensity") == "6" && !level("writes").contains("overlap"),
          "Writes must not overlap");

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

    // The window that owns the device is half destroyed by the time the device goes: an event
    // still in the pipe then must not reach it.
    QFile::remove(root + "/sent");
    device = std::make_shared<Device>(commands);
    bool late = false;
    QObject::connect(device.get(), &Device::sleepingChanged, [&] { late = true; });
    device->startLifecycle();
    QElapsedTimer unread;
    unread.start();
    while (!QFile::exists(root + "/sent") && unread.elapsed() < 4000)
        QThread::msleep(1);
    check(QFile::exists(root + "/sent"), "The power events were not sent");
    device.reset();
    check(!late, "A power event was reported while the device was being destroyed");
    std::puts("Kindle power events, light gestures, commit and restore passed.");
    return 0;
}
