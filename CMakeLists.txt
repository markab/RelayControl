cmake_minimum_required(VERSION 3.16)

# Firmware version. Release tags (vX.Y.Z) must match this.
set(PROJECT_VER "0.1.0")

# HomeKit (Apple Home): Espressif's open-source HomeKit SDK, pinned as a submodule.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/third_party/esp-homekit-sdk/components/homekit")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(relaycontrol)

# As esp-matter's examples: C++17 for the Matter SDK, and its config header everywhere.
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17;-Os;-DCHIP_HAVE_CONFIG_H" APPEND)
idf_build_set_property(C_COMPILE_OPTIONS "-Os" APPEND)
idf_build_set_property(COMPILE_OPTIONS "-Wno-format-nonliteral;-Wno-format-security" APPEND)

# Matter reports the version as one number too (Alexa shows it): keep it in step.
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)" _rc_ver "${PROJECT_VER}")
math(EXPR RC_VERSION_NUMBER "${CMAKE_MATCH_1} * 10000 + ${CMAKE_MATCH_2} * 100 + ${CMAKE_MATCH_3}")
if(NOT "${CONFIG_DEVICE_SOFTWARE_VERSION_NUMBER}" STREQUAL "${RC_VERSION_NUMBER}")
    message(FATAL_ERROR "CONFIG_DEVICE_SOFTWARE_VERSION_NUMBER is ${CONFIG_DEVICE_SOFTWARE_VERSION_NUMBER}, "
                        "but PROJECT_VER ${PROJECT_VER} needs ${RC_VERSION_NUMBER}: set it in sdkconfig.defaults "
                        "(and in sdkconfig, or delete sdkconfig to rebuild it)")
endif()
