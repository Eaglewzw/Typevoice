cmake_minimum_required(VERSION 3.18)
project(qwen_typeless LANGUAGES CXX CUDA)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CUDA_STANDARD 17)
set(CMAKE_CUDA_STANDARD_REQUIRED ON)
if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
    set(CMAKE_CUDA_ARCHITECTURES native)
endif()
set(CMAKE_AUTOMOC ON)

find_package(Qt5 REQUIRED COMPONENTS Core Gui Widgets)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(CUDAToolkit REQUIRED)

pkg_check_modules(PULSE REQUIRED libpulse-simple)
pkg_check_modules(ALSA REQUIRED alsa)
pkg_check_modules(X11 REQUIRED x11 xtst)

add_executable(qwen_typeless
    src/main.cpp
    src/audio_recorder.h
    src/audio_recorder.cpp
    src/x11_helper.h
    src/x11_helper.cpp
    src/overlay_pill.h
    src/overlay_pill.cpp
    src/history_dialog.h
    src/history_dialog.cpp
    src/app_controller.h
    src/app_controller.cpp
    src/engine/safetensors.h
    src/engine/safetensors.cpp
    src/engine/tokenizer.h
    src/engine/tokenizer.cpp
    src/engine/mel_spectrogram.h
    src/engine/mel_spectrogram.cpp
    src/engine/cuda_kernels.cuh
    src/engine/cuda_kernels.cu
    src/engine/qwen3_asr_engine.h
    src/engine/qwen3_asr_engine.cpp
)

target_include_directories(qwen_typeless PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/engine
    ${PULSE_INCLUDE_DIRS}
    ${ALSA_INCLUDE_DIRS}
    ${X11_INCLUDE_DIRS}
)

target_link_libraries(qwen_typeless PRIVATE
    Qt5::Core
    Qt5::Gui
    Qt5::Widgets
    CUDA::cudart
    CUDA::cublas
    ${PULSE_LIBRARIES}
    ${ALSA_LIBRARIES}
    ${X11_LIBRARIES}
    Threads::Threads
)

target_compile_options(qwen_typeless PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -O3>
    $<$<COMPILE_LANGUAGE:CUDA>:-O3 --use_fast_math>
)
