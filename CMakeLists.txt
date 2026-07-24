cmake_minimum_required(VERSION 3.20)
project(GetAudioBytes LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "GetAudioBytes uses WASAPI and only builds on Windows.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/W4)
    # Statically link the CRT so GetAudioBytes.dll has no dependency on the VC++ Redistributable
    # being installed on whatever machine runs it - it only exchanges plain ints/floats/pointers
    # across the P/Invoke boundary (no cross-DLL heap ownership), so this is safe here.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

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

# RingBuffer isn't part of the DLL's public API, so this test compiles it
# straight from source rather than linking against GetAudioBytes - and
# unlike console_test, it needs no audio device to run.
add_executable(ring_buffer_test
    examples/ring_buffer_test/main.cpp
    src/ring_buffer.cpp
)
target_include_directories(ring_buffer_test PRIVATE src)
