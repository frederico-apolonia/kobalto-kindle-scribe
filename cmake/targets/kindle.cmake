# The Kindle Scribe: the reader of src/ with the host of src/hosts/kindle, built with the fork's own Qt
# (cmake/kindle/sdk) rather than the pinned kobuild SDK. See doc/kindle.md.
set(host_dir "${KOBALT_ROOT}/src/hosts/kindle")
set(kindle_build "${KOBALT_ROOT}/cmake/kindle")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
option(KOBALT_KINDLE_NATIVE_TESTING "Build the Kindle application with the host Qt SDK for headless checks" OFF)
if(NOT KOBALT_KINDLE_NATIVE_TESTING AND NOT CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Use the Kindle SDK toolchain, or explicitly enable KOBALT_KINDLE_NATIVE_TESTING")
endif()
set(KOBALT_KINDLE ON)
# This host never creates a sensor, since its display plugin reads the accelerometer. The host checks can
# therefore run with a Qt without Sensors, as in the pinned Linux image of CI.
option(KOBALT_KINDLE_SENSORS "Link Qt Sensors; only the host checks can do without it" ON)
if(NOT KOBALT_KINDLE_SENSORS)
    if(NOT KOBALT_KINDLE_NATIVE_TESTING)
        message(FATAL_ERROR "The Kindle package needs Qt Sensors")
    endif()
    add_compile_definitions(KOBALT_NO_SENSORS)
endif()
# This fork's name, shown wherever upstream shows its own (see cmake/strings.cmake).
set(KOBALT_APP_NAME Kobalto)
set(adapters main.cpp window.cpp window.h services.cpp services.h display.cpp device.cpp device.h)
set(shell_sources library_sleep_frame.cpp start_screen.cpp start_screen.h)
set(reader_platform kindle)
set(reader_target kobalt_kindle)
include("${KOBALT_ROOT}/cmake/reader_device.cmake")
if(NOT KOBALT_KINDLE_NATIVE_TESTING)
    # The display and input plugin, and the framebuffer guard of the launcher.
    set(FBINK_SOURCE "$ENV{KOBALT_KINDLE_FBINK}" CACHE PATH "FBInk source tree with Release/libfbink.a built for the Kindle")
    add_subdirectory("${host_dir}/qpa" qpa)
    add_executable(fbguard "${host_dir}/fbguard.c")
    set_target_properties(fbguard PROPERTIES AUTOMOC OFF)
    target_compile_options(fbguard PRIVATE -idirafter${FBINK_SOURCE} -Wall -Wextra -Werror)
    target_link_libraries(fbguard PRIVATE "${FBINK_SOURCE}/Release/libfbink.a")

    # Runtime layout next to the executable: kobalt, assets/ and the plugin come from this build; lib/ (Qt and the
    # C++ runtime) and plugins/sqldrivers come from the Qt SDK.
    set(package "${CMAKE_BINARY_DIR}/package")
    add_custom_command(OUTPUT "${package}/assets/manifest.json"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${package}/assets"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_BINARY_DIR}/bin/assets" "${package}/assets"
        DEPENDS "${CMAKE_BINARY_DIR}/bin/assets/manifest.json" kindle-assets VERBATIM)
    set(staged "${package}/assets/manifest.json")
    foreach(binary "kobalt=kobalt_kindle" "plugins/platforms/libqkindle.so=qkindle" "fbguard=fbguard")
        string(REPLACE "=" ";" binary "${binary}")
        list(GET binary 0 path)
        list(GET binary 1 target)
        get_filename_component(directory "${package}/${path}" DIRECTORY)
        add_custom_command(OUTPUT "${package}/${path}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
            COMMAND "${CMAKE_STRIP}" -o "${package}/${path}" "$<TARGET_FILE:${target}>"
            DEPENDS ${target} VERBATIM)
        list(APPEND staged "${package}/${path}")
    endforeach()
    # Installed names: the launcher beside the binary, and the Library entry for /mnt/us/documents.
    foreach(script "kobalt.sh=launch.sh" "library-entry.sh=Kobalt.sh")
        string(REPLACE "=" ";" script "${script}")
        list(GET script 0 installed)
        list(GET script 1 source_name)
        add_custom_command(OUTPUT "${package}/${installed}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${host_dir}/launcher/${source_name}" "${package}/${installed}"
            DEPENDS "${host_dir}/launcher/${source_name}" VERBATIM)
        list(APPEND staged "${package}/${installed}")
    endforeach()
    add_custom_target(package DEPENDS ${staged})
else()
    set(kindle_tests "${KOBALT_ROOT}/tests/integration/kindle")
    target_sources(kobalt_kindle PRIVATE "${kindle_tests}/input_checks.cpp")
    target_compile_definitions(kobalt_kindle PRIVATE KOBALT_KINDLE_NATIVE_TESTING)
    include(CTest)
    if(BUILD_TESTING)
        add_executable(kindle-sleep-frame "${kindle_tests}/qpa/sleep_frame_test.cpp")
        target_include_directories(kindle-sleep-frame PRIVATE "${host_dir}/qpa")
        target_link_libraries(kindle-sleep-frame PRIVATE Qt6::Core)
        target_compile_options(kindle-sleep-frame PRIVATE -Wall -Wextra -Werror)
        add_test(NAME kindle.sleep-frame COMMAND kindle-sleep-frame)
        set_tests_properties(kindle.sleep-frame PROPERTIES TIMEOUT 10)
        add_executable(kindle-input-decoder "${kindle_tests}/qpa/input_decoder_test.cpp")
        set_target_properties(kindle-input-decoder PROPERTIES AUTOMOC OFF)
        target_include_directories(kindle-input-decoder PRIVATE "${host_dir}/qpa")
        target_compile_options(kindle-input-decoder PRIVATE -Wall -Wextra -Werror)
        add_test(NAME kindle.input-decoder COMMAND kindle-input-decoder)
        set_tests_properties(kindle.input-decoder PROPERTIES TIMEOUT 10)
        add_executable(kindle-device-test "${kindle_tests}/device_test.cpp" "${host_dir}/device.cpp" "${host_dir}/device.h")
        target_include_directories(kindle-device-test PRIVATE "${host_dir}" "${source}")
        target_compile_definitions(kindle-device-test PRIVATE KOBALT_KINDLE_NATIVE_TESTING)
        target_compile_options(kindle-device-test PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(kindle-device-test PRIVATE Qt6::Widgets kobalt_support)
        add_test(NAME kindle.device COMMAND "${CMAKE_COMMAND}" "-DAPP=$<TARGET_FILE:kindle-device-test>"
            "-DBUILD=${CMAKE_BINARY_DIR}" -P "${kindle_build}/run-device-test.cmake")
        set_tests_properties(kindle.device PROPERTIES TIMEOUT 15)
        foreach(variant reader fresh)
            add_test(NAME kindle.${variant} COMMAND "${CMAKE_COMMAND}"
                "-DAPP=$<TARGET_FILE:kobalt_kindle>" "-DROOT=${KOBALT_ROOT}" "-DBUILD=${CMAKE_BINARY_DIR}"
                "-DVARIANT=${variant}" -P "${kindle_build}/run-smoke.cmake")
            set_tests_properties(kindle.${variant} PROPERTIES TIMEOUT 90)
        endforeach()
    endif()
endif()
