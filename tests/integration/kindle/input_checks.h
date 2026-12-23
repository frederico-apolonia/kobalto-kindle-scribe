#pragma once

class QString;

namespace kobalt {
struct ReaderIntegrations;

namespace kindle {
class Window;
void checkFolderDictionary(Window &window, const QString &profile,
                           const ReaderIntegrations &integrations);
bool checkLibraryInput(Window &window);
bool checkLibrarySleep(Window &window, const QString &book);
bool checkLibraryRescan(Window &window, const QString &book);
bool requestLibraryExit(Window &window);
bool checkReaderInput(Window &window);
bool checkReaderSleep(Window &window, const QString &config);
} // namespace kindle
} // namespace kobalt
