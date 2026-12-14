cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS "../components")
set(PROJECT_VER "0.6.2-abi1")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(smart_plant_node VERSION 0.6.2)
if(CONFIG_SECURE_BOOT OR NOT CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT OR
   NOT CONFIG_SECURE_SIGNED_ON_UPDATE OR NOT CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME OR
   NOT CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES)
  message(FATAL_ERROR "Signed OTA required. Recreate sdkconfig with tools/flash.py. Hardware Secure Boot is not used.")
endif()
if(NOT IDF_TARGET STREQUAL "esp32c3")
  message(FATAL_ERROR "Node requires idf.py set-target esp32c3")
endif()

if(NOT CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
  message(FATAL_ERROR "OTA requires CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y; recreate the build config using tools/flash.py")
endif()
