# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "/home/fsztthp-linux/esp-idf-v5.5.5/components/bootloader/subproject")
  file(MAKE_DIRECTORY "/home/fsztthp-linux/esp-idf-v5.5.5/components/bootloader/subproject")
endif()
file(MAKE_DIRECTORY
  "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader"
  "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader-prefix"
  "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader-prefix/tmp"
  "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader-prefix/src/bootloader-stamp"
  "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader-prefix/src"
  "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader-prefix/src/bootloader-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader-prefix/src/bootloader-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/home/fsztthp-linux/ESP32-S3-Touch-AMOLED-1.8/firmware/healthsync/build/bootloader-prefix/src/bootloader-stamp${cfgdir}") # cfgdir has leading slash
endif()
