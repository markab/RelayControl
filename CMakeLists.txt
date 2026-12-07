cmake_minimum_required(VERSION 3.16)

# Firmware version. Release tags (vX.Y.Z) must match this.
set(PROJECT_VER "0.0.1")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(relaycontrol)
