cmake_minimum_required(VERSION 3.20)
project(NovaVoice LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# Paths supplied by nova/win-setup/build.bat
set(NOVA_MACOS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../nova-macos" CACHE PATH "Path to nova-macos")
set(NOVA_GGML_DIR "" CACHE PATH "Path to ggml-install")
set(NOVA_ORT_DIR "" CACHE PATH "Path to onnxruntime-win-x64")

if(NOT EXISTS "${NOVA_ORT_DIR}/include/onnxruntime_cxx_api.h")
  message(FATAL_ERROR "NOVA_ORT_DIR missing onnxruntime_cxx_api.h: ${NOVA_ORT_DIR}")
endif()
if(NOT EXISTS "${NOVA_GGML_DIR}/include/ggml.h")
  message(FATAL_ERROR "NOVA_GGML_DIR missing ggml.h: ${NOVA_GGML_DIR}")
endif()

# 1. Native C++17 voice engine (shared 1:1 with macOS NovaVoiceEngine)
add_executable(NovaVoiceEngine
  "${NOVA_MACOS_DIR}/NovaVoiceApp/Engine/main.cc"
)
target_include_directories(NovaVoiceEngine PRIVATE
  "${NOVA_MACOS_DIR}/NovaVoiceApp/Engine"
  "${NOVA_MACOS_DIR}/nova-lm"
  "${NOVA_ORT_DIR}/include"
  "${NOVA_GGML_DIR}/include"
)
target_compile_definitions(NovaVoiceEngine PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(NovaVoiceEngine PRIVATE /utf-8 /O2)
target_link_libraries(NovaVoiceEngine PRIVATE
  "${NOVA_ORT_DIR}/lib/onnxruntime.lib"
  "${NOVA_GGML_DIR}/lib/ggml.lib"
  "${NOVA_GGML_DIR}/lib/ggml-base.lib"
  psapi
)

# 2. Standalone Win32 helper app (WASAPI mic, 5-bar waveform HUD, learned vocab, Unicode commit)
add_executable(NovaVoice WIN32
  NovaVoice.cpp
)
target_include_directories(NovaVoice PRIVATE
  "${NOVA_MACOS_DIR}/NovaVoiceApp/Engine"
  "${CMAKE_CURRENT_SOURCE_DIR}/../include"
)
target_compile_definitions(NovaVoice PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(NovaVoice PRIVATE /utf-8 /O2)
target_link_libraries(NovaVoice PRIVATE
  user32 gdi32 ole32 shell32 advapi32 uuid
)
