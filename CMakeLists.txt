cmake_minimum_required(VERSION 3.20)
project(ScreenRecorder LANGUAGES CXX RC)

if(NOT WIN32)
  message(FATAL_ERROR "ScreenRecorder targets Windows only")
endif()

set(SOURCES
  src/main.cpp
  src/util.cpp
  src/encoder.cpp
  src/audio_capture.cpp
  src/screen_capture.cpp
  src/recorder.cpp
  src/ui_draw.cpp
  src/dropdown.cpp
  src/region_overlay.cpp
  src/recording_bar.cpp
  src/main_window.cpp
  src/selftest.cpp
  src/app.rc
)

add_executable(ScreenRecorder WIN32 ${SOURCES})

target_compile_features(ScreenRecorder PRIVATE cxx_std_20)
target_compile_definitions(ScreenRecorder PRIVATE
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _WIN32_WINNT=0x0A00
  _CRT_SECURE_NO_WARNINGS
)
target_compile_options(ScreenRecorder PRIVATE /utf-8 /W3 /MP /EHsc /O2)
target_link_libraries(ScreenRecorder PRIVATE
  user32 gdi32 ole32 oleaut32 uuid
  mfplat mfreadwrite mfuuid mf
  dxgi d3d11
  dwmapi shlwapi shell32 propsys winmm windowscodecs
)
target_link_options(ScreenRecorder PRIVATE /MANIFEST:NO)
set_target_properties(ScreenRecorder PROPERTIES
  OUTPUT_NAME "ScreenRecorder"
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
