#pragma once
#include "platform/api/reader_host_services.h"

namespace kobalt::kindle {
class Device;
QString userDictionaries(const QString &config);
// `device` is the process's one front light, battery and sleep frame. `config` is the profile folder: user
// dictionaries live beside it.
ReaderHostServices readerServices(std::shared_ptr<Device> device, const QString &config);
} // namespace kobalt::kindle
