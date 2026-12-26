cmake_minimum_required(VERSION 3.21)
project(TypevoiceWindows LANGUAGES C CXX RC)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use a Windows x64 toolchain")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(ENGINE "${CMAKE_CURRENT_SOURCE_DIR}/../engine/qwen3-asr.cpp" CACHE PATH "qwen3-asr.cpp checkout")
if(NOT EXISTS "${ENGINE}/ggml/CMakeLists.txt")
    message(FATAL_ERROR "Missing engine or ggml submodule. Run packaging/build_windows.ps1")
endif()

# Build the inference sources directly to avoid DLL exports and host-specific -march=native.
set(BUILD_SHARED_LIBS OFF)
option(GGML_NATIVE "Optimize for this CPU only" OFF)
option(GGML_OPENMP "Use OpenMP" OFF)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>")
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
elseif(MINGW)
    add_link_options(-static)
endif()
add_subdirectory("${ENGINE}/ggml" ggml EXCLUDE_FROM_ALL)

add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
set(encoder_loader "${ENGINE}/src/gguf_loader.cpp")
set(decoder_loader "${ENGINE}/src/text_decoder.cpp")
set(asr_source "${ENGINE}/src/qwen3_asr.cpp")
if(GGML_VULKAN)
    # The pinned upstream loaders keep a read-only mapping even after copying
    # every weight to a device buffer. Patch only the Windows Vulkan build.
    include(vram_loaders.cmake)
    typevoice_vram_loader(encoder_loader model)
    typevoice_vram_loader(decoder_loader model_)
    typevoice_vulkan_sampler(asr_source)
endif()
add_library(asr STATIC
    "${asr_source}"
    "${ENGINE}/src/audio_encoder.cpp"
    "${encoder_loader}"
    "${ENGINE}/src/mel_spectrogram.cpp"
    "${decoder_loader}")
target_include_directories(asr PUBLIC "${ENGINE}/include" "${ENGINE}/src" PRIVATE "${ENGINE}/ggml/src" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(asr PUBLIC ggml)

include_directories("${ENGINE}/third_party")
add_executable(typevoice-server ../server_cpp/typevoice_server.cpp ../server_cpp/persona_engine.cpp)
target_link_libraries(typevoice-server PRIVATE asr ws2_32 iphlpapi)

add_executable(typevoice WIN32 desktop.cpp service.cpp resource_monitor.cpp recorder.cpp wav.cpp typevoice.rc)
target_compile_definitions(typevoice PRIVATE UNICODE _UNICODE)
target_include_directories(typevoice PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(typevoice PRIVATE winmm winhttp shell32 comdlg32 pdh psapi)
if(MINGW)
    target_compile_definitions(typevoice PRIVATE EMBED_MANIFEST)
    target_link_options(typevoice PRIVATE -municode)
    # Some GCC distributions inject a second manifest even with RT_MANIFEST in the RC file.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpspecs OUTPUT_VARIABLE specs)
        string(REGEX MATCH "[*]endfile:[^\n]*\n[^\n]*" endfile "${specs}")
        if(endfile MATCHES "default-manifest.o")
            string(REPLACE "%{!shared:%:if-exists(default-manifest.o%s)}" "" endfile "${endfile}")
            file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/manifest.specs" "${endfile}\n\n")
            target_link_options(typevoice PRIVATE "-specs=${CMAKE_CURRENT_BINARY_DIR}/manifest.specs")
        endif()
    endif()
elseif(MSVC)
    target_sources(typevoice PRIVATE typevoice.manifest)
endif()

add_custom_command(TARGET typevoice POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
    "${CMAKE_CURRENT_SOURCE_DIR}/../assets/samples/asr_zh.wav" "$<TARGET_FILE_DIR:typevoice>/asr_zh.wav")

enable_testing()
add_executable(typevoice-tests tests.cpp wav.cpp)
add_test(NAME windows-core COMMAND typevoice-tests "${CMAKE_CURRENT_SOURCE_DIR}/../assets/samples/asr_zh.wav")
add_test(NAME server-help COMMAND typevoice-server --help)

target_sources(typevoice PRIVATE alt_key.cpp hud.cpp)
target_link_libraries(typevoice PRIVATE gdiplus gdi32)
include(webview.cmake)
set_property(SOURCE typevoice.rc APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/desktop.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/sounds/start.wav"
    "${CMAKE_CURRENT_SOURCE_DIR}/sounds/stop.wav")
add_executable(typevoice-alt-tests alt_key_tests.cpp hud.cpp)
target_compile_definitions(typevoice-alt-tests PRIVATE UNICODE _UNICODE)
target_link_libraries(typevoice-alt-tests PRIVATE gdiplus gdi32 ole32)
add_test(NAME windows-alt COMMAND typevoice-alt-tests)

foreach(suite IN ITEMS correction semantic)
    add_executable(typevoice-${suite}-tests ${suite}_tests.cpp)
    add_test(NAME windows-${suite} COMMAND typevoice-${suite}-tests)
endforeach()
