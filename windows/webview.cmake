# Keep the pinned SDK local to the checkout. An existing verified archive works offline.
set(webview_root "${CMAKE_CURRENT_LIST_DIR}/../build/websdk")
set(webview_sdk "${webview_root}/build/native")
set(webview_hash "ef128016dd1e51c59178c827ed5b8aa3322c57afa8675d930f8109505542ad74")
set(webview_archive "${webview_root}/sdk.zip")
if(NOT EXISTS "${webview_archive}")
    file(MAKE_DIRECTORY "${webview_root}")
    # Use the system curl with the Windows certificate store. Some MinGW CMake
    # distributions ship with a separate (or missing) CA bundle.
    find_program(TYPEVOICE_CURL curl.exe HINTS "$ENV{SystemRoot}/System32" REQUIRED)
    execute_process(COMMAND "${TYPEVOICE_CURL}" --fail --silent --show-error
        --location --proto "=https" --retry 2 --connect-timeout 15 --max-time 120
        --output "${webview_archive}.part"
        "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.2903.40/microsoft.web.webview2.1.0.2903.40.nupkg"
        COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${webview_archive}.part" actual_hash)
    if(NOT actual_hash STREQUAL webview_hash)
        message(FATAL_ERROR "Downloaded WebView2 SDK hash mismatch")
    endif()
    file(RENAME "${webview_archive}.part" "${webview_archive}")
endif()
file(SHA256 "${webview_archive}" actual_hash)
if(NOT actual_hash STREQUAL webview_hash)
    message(FATAL_ERROR "WebView2 SDK hash mismatch at ${webview_archive}")
endif()
if(NOT EXISTS "${webview_root}/${webview_hash}.stamp" OR
   NOT EXISTS "${webview_root}/LICENSE.txt" OR
   NOT EXISTS "${webview_sdk}/include/WebView2.h" OR
   NOT EXISTS "${webview_sdk}/x64/WebView2Loader.dll" OR
   NOT EXISTS "${webview_sdk}/x64/WebView2Loader.dll.lib")
    file(ARCHIVE_EXTRACT INPUT "${webview_archive}" DESTINATION "${webview_root}"
        PATTERNS "build/native/include/WebView2.h" "build/native/x64/WebView2Loader.dll*"
                 "LICENSE.txt")
    file(TOUCH "${webview_root}/${webview_hash}.stamp")
endif()

target_sources(typevoice PRIVATE "${CMAKE_CURRENT_LIST_DIR}/web_host.cpp")
target_include_directories(typevoice SYSTEM PRIVATE "${webview_sdk}/include")
target_link_libraries(typevoice PRIVATE "${webview_sdk}/x64/WebView2Loader.dll.lib" ole32 uuid)
add_custom_command(TARGET typevoice POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${webview_sdk}/x64/WebView2Loader.dll" "$<TARGET_FILE_DIR:typevoice>/WebView2Loader.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${webview_root}/LICENSE.txt" "$<TARGET_FILE_DIR:typevoice>/WebView2-LICENSE.txt"
    VERBATIM)
