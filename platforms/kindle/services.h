#pragma once
#include "platform/api/reader_host_services.h"
#include <memory>

namespace kobalt::kindle {
class LightDevice;
class SleepScreen;
// `light` is the one front-light device of the process, and `sleep` the window's sleep screen; both outlive every
// reader window. `config` is the profile folder: user dictionaries live beside it.
ReaderHostServices readerServices(std::shared_ptr<LightDevice> light, SleepScreen *sleep, const QString &config);
// The battery gauge and the chargers, as the reader's menu and the sleep screens show them.
BatteryStatus batteryStatus();
// Tells every reader that asked (observeBattery) to look at the battery again.
void notifyBatteryObservers();
}
