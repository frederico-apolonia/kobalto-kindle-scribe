# Qt private headers are version-specific. Build this plugin with the Kindle SDK.
# FBInk is GPLv3 and is not vendored: build its static library for the Kindle first (doc/kindle.md).
find_package(Qt6 REQUIRED COMPONENTS CorePrivate GuiPrivate)
if(NOT EXISTS "${FBINK_SOURCE}/fbink.h" OR NOT EXISTS "${FBINK_SOURCE}/Release/libfbink.a")
    message(FATAL_ERROR "Build FBInk for the Kindle first and set FBINK_SOURCE (found '${FBINK_SOURCE}')")
endif()
add_library(qkindle MODULE kindle.cpp framebuffer.cpp framebuffer.h input.cpp input.h input_decoder.h sleep_frame.h)
set_target_properties(qkindle PROPERTIES AUTOMOC ON LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/platforms"
    BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN/../../lib")
target_compile_features(qkindle PRIVATE cxx_std_17)
target_compile_options(qkindle PRIVATE -idirafter${FBINK_SOURCE} -Wall -Wextra -Werror)
target_link_libraries(qkindle PRIVATE Qt6::CorePrivate Qt6::GuiPrivate "${FBINK_SOURCE}/Release/libfbink.a")
target_link_options(qkindle PRIVATE LINKER:--no-undefined)
