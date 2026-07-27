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

enable_testing()

# console_test is a manual tool, not an automated test - it always exits 0
# and expects a human to eyeball the printed RMS level against whatever's
# actually playing, so it's deliberately not registered with ctest below.
add_executable(console_test examples/console_test/main.c)
target_link_libraries(console_test PRIVATE GetAudioBytes)

add_executable(idempotency_test examples/idempotency_test/main.c)
target_link_libraries(idempotency_test PRIVATE GetAudioBytes)
add_test(NAME idempotency_test COMMAND idempotency_test)
# Needs a real default WASAPI render endpoint to pass - CI runners aren't
# guaranteed to have one (the same reason console_test was never run in CI),
# so this is excluded there by label rather than by hand-picking test names.
set_tests_properties(idempotency_test PROPERTIES LABELS "needs_audio_device")

add_executable(leak_test examples/leak_test/main.c)
target_link_libraries(leak_test PRIVATE GetAudioBytes)
add_test(NAME leak_test COMMAND leak_test)
set_tests_properties(leak_test PROPERTIES LABELS "needs_audio_device")

# RingBuffer isn't part of the DLL's public API, so this test compiles it
# straight from source rather than linking against GetAudioBytes - and
# unlike console_test, it needs no audio device to run.
add_executable(ring_buffer_test
    examples/ring_buffer_test/main.cpp
    src/ring_buffer.cpp
)
target_include_directories(ring_buffer_test PRIVATE src)
add_test(NAME ring_buffer_test COMMAND ring_buffer_test)
