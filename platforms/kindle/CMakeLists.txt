cmake_minimum_required(VERSION 3.22)
# The Scribe port's own product: the reader of src/ with the host of this folder, built with the fork's Qt (see
# sdk/) rather than the pinned kobuild SDK. It reuses the shared device build of cmake/reader_device.cmake.
project(KobaltKindleScribe LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
    message(FATAL_ERROR "Use the prepared Kindle SDK and the kindle preset (32-bit ARM Linux)")
endif()
get_filename_component(KOBALT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(KOBALT_TARGET kindle)
# This fork's name, shown wherever upstream shows its own (see cmake/strings.cmake).
set(KOBALT_APP_NAME Kobalto)
set(host_dir "${CMAKE_CURRENT_LIST_DIR}")
# The scribe host: no document pickers, its own power events (lipc-wait-event), display and pen/touch plugin.
set(adapters main.cpp services.cpp lifecycle.cpp light_device.cpp sleep_screen.cpp display.cpp)
set(shell_sources library_sleep_frame.cpp start_screen.cpp start_screen.h)
set(reader_platform kindle)
set(reader_target kobalt_kindle)
include("${KOBALT_ROOT}/cmake/reader_device.cmake")
# The About screen names the platform. KOBALT_KINDLE itself selects upstream's libmobi dictionaries and its own
# include rules, which this host does not use, so it stays unset and only the label is defined.
target_compile_definitions(kobalt_app PRIVATE KOBALT_KINDLE)

# Runtime layout next to the executable: kobalt, assets/ and the plugin come from this build; lib/ (Qt and the C++
# runtime) and plugins/sqldrivers come from the Qt SDK.
set(package "${CMAKE_CURRENT_BINARY_DIR}/package")
add_custom_command(OUTPUT "${package}/assets/manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${package}/assets"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_BINARY_DIR}/bin/assets" "${package}/assets"
    DEPENDS "${CMAKE_BINARY_DIR}/bin/assets/manifest.json" kindle-assets VERBATIM)
set(staged "${package}/assets/manifest.json")
add_custom_command(OUTPUT "${package}/kobalt"
    COMMAND "${CMAKE_STRIP}" -o "${package}/kobalt" "$<TARGET_FILE:kobalt_kindle>"
    DEPENDS kobalt_kindle VERBATIM)
# The display and input plugin, the framebuffer guard and the launcher scripts.
set(FBINK_SOURCE "$ENV{FBINK_SOURCE}" CACHE PATH "FBInk source tree with Release/libfbink.a built for the Kindle")
add_subdirectory(display)
add_custom_command(OUTPUT "${package}/plugins/platforms/libqkindlefb.so"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${package}/plugins/platforms"
    COMMAND "${CMAKE_STRIP}" -o "${package}/plugins/platforms/libqkindlefb.so" "$<TARGET_FILE:qkindlefb>"
    DEPENDS qkindlefb VERBATIM)
add_custom_command(OUTPUT "${package}/fbguard"
    COMMAND "${CMAKE_STRIP}" -o "${package}/fbguard" "$<TARGET_FILE:fbguard>"
    DEPENDS fbguard VERBATIM)
foreach(script kobalt.sh library-entry.sh)
    add_custom_command(OUTPUT "${package}/${script}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/package/${script}" "${package}/${script}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/package/${script}" VERBATIM)
    list(APPEND staged "${package}/${script}")
endforeach()
add_custom_target(package DEPENDS "${package}/kobalt" "${package}/plugins/platforms/libqkindlefb.so"
    "${package}/fbguard" ${staged})
