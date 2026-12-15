# Empty IDs select the bundled unpacked extension. Only configure published IDs.
set(WINSHUN_DOWNLOAD_CHROME_ID "" CACHE STRING "Published Chrome Web Store extension ID")
set(WINSHUN_DOWNLOAD_EDGE_ID "" CACHE STRING "Published Microsoft Edge Add-ons ID")
foreach(id IN ITEMS "${WINSHUN_DOWNLOAD_CHROME_ID}" "${WINSHUN_DOWNLOAD_EDGE_ID}")
    string(LENGTH "${id}" length)
    if(NOT "${id}" STREQUAL "" AND (NOT length EQUAL 32 OR NOT "${id}" MATCHES "^[a-p]+$"))
        message(FATAL_ERROR "Invalid download extension ID")
    endif()
endforeach()
configure_file(BrowserIds.h.in BrowserIds.h @ONLY)
add_executable(WinShunBrowser NativeHost.cpp)
target_include_directories(WinShunBrowser PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(WinShunBrowser PRIVATE winshun_options crypt32)
set_target_properties(WinShunBrowser PROPERTIES AUTOMOC OFF MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

qt_add_executable(WinShunDownload
    main.cpp Proxy.cpp Proxy.h Http.cpp Http.h Transfer.cpp Transfer.h ProgressPopup.cpp ProgressPopup.h DownloadTray.cpp DownloadTray.h
    BrowserBridge.cpp BrowserBridge.h BrowserSetup.cpp BrowserSetup.h
    ../capture-plugin/Protocol.cpp ../capture-plugin/Protocol.h
    ${PROJECT_SOURCE_DIR}/resources/WinShunDownload.rc)
target_include_directories(WinShunDownload PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(WinShunDownload PRIVATE winshun_options Qt6::Core Qt6::Network winhttp crypt32 bcrypt advapi32 user32 gdi32 shell32)
set_target_properties(WinShunDownload PROPERTIES WIN32_EXECUTABLE FALSE)

set(package "${CMAKE_BINARY_DIR}/library-plugins/winshun.download")
add_custom_target(download_plugin
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/package" "${package}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinShunDownload>" "${package}/WinShunDownload.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinShunBrowser>" "${package}/WinShunBrowser.exe"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${package}/tls"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Qt6::QSchannelBackendPlugin>" "${package}/tls/"
    DEPENDS WinShunDownload WinShunBrowser VERBATIM)

# Only ship declared files: an incremental staging tree can contain old files.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/package/plugin.json" download_manifest)
string(JSON download_version GET "${download_manifest}" version)
set(download_dist "${PROJECT_SOURCE_DIR}/dist/download-manager")
set(extension_files manifest.json icon16.png icon32.png icon48.png icon128.png
    Phosphor-LICENSE.txt worker.js handoff.js bridge.js connection.js media.js
    popup.html popup.js popup.css)
set(bundled_files ${extension_files})
list(TRANSFORM bundled_files PREPEND "browser/")
add_custom_target(download_packages
    COMMAND ${CMAKE_COMMAND} -E make_directory "${download_dist}"
    COMMAND ${CMAKE_COMMAND} -E chdir "${package}"
        ${CMAKE_COMMAND} -E tar cf "${download_dist}/winshun.download-${download_version}.wsplugin"
        --format=zip plugin.json README.md WinShunDownload.exe WinShunBrowser.exe tls/$<TARGET_FILE_NAME:Qt6::QSchannelBackendPlugin> ${bundled_files}
    COMMAND ${CMAKE_COMMAND} -E chdir "${package}/browser"
        ${CMAKE_COMMAND} -E tar cf "${download_dist}/WinShun-Browser-${download_version}.zip"
        --format=zip ${extension_files}
    DEPENDS download_plugin VERBATIM)
