cmake_minimum_required(VERSION 3.20)
project(GetAudioBytes LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "GetAudioBytes uses WASAPI and only builds on Windows.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(GetAudioBytes SHARED
    src/get_audio_bytes.cpp
    src/wasapi_loopback_capture.cpp
    src/ring_buffer.cpp
)

target_include_directories(GetAudioBytes PUBLIC include)
target_link_libraries(GetAudioBytes PRIVATE ole32 avrt)

set_target_properties(GetAudioBytes PROPERTIES
    OUTPUT_NAME "GetAudioBytes"
)

add_executable(console_test examples/console_test/main.c)
target_link_libraries(console_test PRIVATE GetAudioBytes)
