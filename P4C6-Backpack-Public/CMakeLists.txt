# The following lines of boilerplate have to be in your project's
# CMakeLists.txt file.

cmake_minimum_required(VERSION 3.22)

# Use the versioned board configuration as defaults for the local sdkconfig.
# Keep binding parameters in the generated, Git-ignored sdkconfig.
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.p4c6")

# Explicitly select the project-local PARLIO RX fix, including in existing builds.
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/esp_driver_parlio")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# "Trim" the build. Include the minimal set of components, main, and anything it depends on.
idf_build_set_property(MINIMAL_BUILD ON)
project(fpv_receiver_p4)
