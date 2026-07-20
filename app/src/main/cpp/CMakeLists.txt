cmake_minimum_required(VERSION 3.22)
project(soundview LANGUAGES C CXX)

find_package(oboe REQUIRED CONFIG)

add_library(soundview SHARED
        jni_bridge.cpp
        audio_engine.cpp
        renderer.cpp
        third_party/pffft/pffft.c)

target_include_directories(soundview PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

set_source_files_properties(third_party/pffft/pffft.c PROPERTIES COMPILE_OPTIONS "-O3")

target_link_libraries(soundview
        oboe::oboe
        GLESv3
        android
        log)
