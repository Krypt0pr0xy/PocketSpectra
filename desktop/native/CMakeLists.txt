# SPDX-License-Identifier: GPL-2.0-or-later
# Linux build of the native engine: the Android project's own CMakeLists.txt with the same
# sources, plus stand-ins for the three Android libraries it links (AAudio via PulseAudio, the
# log over stderr) and the JNI functions only Linux needs.
cmake_minimum_required(VERSION 3.22.1)
project(pocketspectra_linux C CXX)

find_package(JNI REQUIRED COMPONENTS JVM)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse-simple)

set(SHIM ${CMAKE_CURRENT_SOURCE_DIR}/shim)
add_library(log INTERFACE)
add_library(android INTERFACE)
add_library(aaudio STATIC aaudio_pulse.cpp)
target_include_directories(aaudio PUBLIC ${SHIM})
target_link_libraries(aaudio PRIVATE PkgConfig::PULSE)
set_target_properties(aaudio PROPERTIES POSITION_INDEPENDENT_CODE ON)
include_directories(${SHIM} ${JNI_INCLUDE_DIRS})
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../app/src/main/cpp engine)
target_sources(pocketspectra PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/linux_jni.cpp)
target_link_libraries(pocketspectra PkgConfig::PULSE pthread)
