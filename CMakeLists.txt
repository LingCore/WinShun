cmake_minimum_required(VERSION 3.21)

project(WinShun
    VERSION 0.99.41
    DESCRIPTION "Fast file, folder and text-content search launcher for Windows"
    LANGUAGES C CXX) # C: miniz

if(NOT WIN32)
    message(FATAL_ERROR "WinShun targets Windows only (it relies on Win32 APIs).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Keep parallel links bounded so big builds (tests or release) do not exhaust
# RAM and push the desktop and other apps into the page file.
if(CMAKE_GENERATOR MATCHES "Ninja")
    set_property(GLOBAL PROPERTY JOB_POOLS "link=2")
    set(CMAKE_JOB_POOL_LINK link)
endif()

set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core CorePrivate Gui GuiPrivate Qml Quick Sql Svg Network LinguistTools)
qt_standard_project_setup(REQUIRES 6.8)

option(WINSHUN_BUILD_TESTS "Build unit tests" ON)
option(WINSHUN_ASAN "Build with AddressSanitizer (MSVC), for the tests" OFF)
option(WINSHUN_WARNINGS_AS_ERRORS "A compiler warning fails the build" ON)

include(cmake/Download.cmake)
include(cmake/Translations.cmake)
include(cmake/Libarchive.cmake) # winshun_libarchive(): for src/archive-plugin
include(cmake/Precompile.cmake)
include(cmake/Stage.cmake)
include(cmake/Programs.cmake)
winshun_configure_mirrors("${CMAKE_BINARY_DIR}/generated/GitHubMirrors.h")

# Shared compiler settings for every target in the project.
add_library(winshun_options INTERFACE)
target_compile_definitions(winshun_options INTERFACE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 WINVER=0x0A00
    QT_NO_CAST_FROM_ASCII QT_NO_URL_CAST_FROM_STRING)
# WINSHUN_VERSION and its three numbers, for the files that include "Version.h". As compiler
# definitions they made every release compile all 2,700 files again for a number some 25 of them use.
configure_file(cmake/Version.h.in "${CMAKE_BINARY_DIR}/generated/version-header/Version.h" @ONLY)
target_include_directories(winshun_options INTERFACE "${CMAKE_BINARY_DIR}/generated/version-header")
if(MSVC)
    target_compile_options(winshun_options INTERFACE
        "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive-;/Zc:__cplusplus>"
        # C4702 (unreachable code): hundreds out of Qt's inline functions, none out of ours. C4456 to
        # C4458: a name used again in an inner scope.
        "$<$<COMPILE_LANGUAGE:CXX>:/wd4702;/wd4456;/wd4457;/wd4458>")
    if(WINSHUN_WARNINGS_AS_ERRORS)
        # One among a thousand is not read: two checks of tst_scoopinstall were commented out by the
        # backslash ending the line above, and the compiler had said so (C4010) for six weeks.
        target_compile_options(winshun_options INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/WX>")
    endif()
    # Where each function is, beside every program: tools/test.py learns from it which ones a test ran.
    target_link_options(winshun_options INTERFACE /MAP)
    if(WINSHUN_ASAN)
        # The parsers read on-disk data (MFT records, journal records,
        # snapshots): run the tests with every out-of-bounds read caught.
        target_compile_options(winshun_options INTERFACE /fsanitize=address /Zi)
        target_link_options(winshun_options INTERFACE /INCREMENTAL:NO /DEBUG)
    endif()
endif()

# zstd (BSD, third_party/zstd: lib/ of the 1.5.7 release, unchanged).
# Win顺 applies delta updates (src/app/UpdateDelta) with the decompressor
# alone; the compressor goes only into tools/delta and the tests.
file(GLOB zstd_common_sources ${PROJECT_SOURCE_DIR}/third_party/zstd/common/*.c)
file(GLOB zstd_decompress_sources ${PROJECT_SOURCE_DIR}/third_party/zstd/decompress/*.c)
file(GLOB zstd_compress_sources ${PROJECT_SOURCE_DIR}/third_party/zstd/compress/*.c)
add_library(zstd_decompress STATIC ${zstd_common_sources} ${zstd_decompress_sources})
add_library(zstd_full STATIC ${zstd_common_sources} ${zstd_decompress_sources} ${zstd_compress_sources})
foreach(zstd_target zstd_decompress zstd_full)
    target_include_directories(${zstd_target} PUBLIC ${PROJECT_SOURCE_DIR}/third_party/zstd)
    # No assembly (the Huffman decoder's is for GCC/Clang), no threads.
    target_compile_definitions(${zstd_target} PRIVATE ZSTD_DISABLE_ASM)
endforeach()

# libwebp 1.6.0 (BSD, third_party/libwebp: src/ and sharpyuv/ as released, the
# files for ARM and MIPS left out). The screenshots saved as WebP: Windows only
# reads the format. The decoder is linked by the tests alone.
file(GLOB webp_sources ${PROJECT_SOURCE_DIR}/third_party/libwebp/src/*/*.c ${PROJECT_SOURCE_DIR}/third_party/libwebp/sharpyuv/*.c)
add_library(webp STATIC EXCLUDE_FROM_ALL ${webp_sources})
target_include_directories(webp PUBLIC ${PROJECT_SOURCE_DIR}/third_party/libwebp/src PRIVATE ${PROJECT_SOURCE_DIR}/third_party/libwebp)
target_compile_definitions(webp PRIVATE WEBP_USE_THREAD)
set_target_properties(webp PROPERTIES AUTOMOC OFF DISABLE_PRECOMPILE_HEADERS ON)

foreach(folder IN ITEMS extract core mcp plugin cli
        tools-plugin kill-plugin switches-plugin # these three come with Win顺
        archive-plugin bookmarks-plugin break-plugin calendar-plugin cloudbackup-plugin deskbox-plugin expander-plugin explorer-tabs-plugin gestures-plugin localmodel-plugin
        localsend-plugin otp-plugin semantic-plugin sync-plugin topmost-plugin translate-plugin web-plugin window-find-plugin yiyan-plugin
        capture capture-plugin ocr-search-plugin devtools-plugin modelview-plugin media-plugin design-plugin
        app mic-feedback-plugin stub service updater)
    add_subdirectory(src/${folder})
endforeach()
winshun_stage_library_plugins()

# The plugins that come with Win顺 (plugins/, docs/plugins.md), staged next
# to the build's WinShun.exe the way the installer lays them out: each
# folder as it is in the source tree, its program copied in
# (WinShunTools.exe into winshun.tools, WinShunKill.exe into winshun.kill). The app reads <exe dir>\
# plugins as the bundled folder; wsbench --plugin and the tests use these
# staged copies; build.ps1 -Deploy takes the folder into dist\.
set(bundled_plugins_dir "${CMAKE_BINARY_DIR}/plugins")
add_custom_target(bundled_plugins ALL
    # Emptied first: a plugin no longer bundled must not linger in an old build folder (GitHub #138).
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${bundled_plugins_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/plugins" "${bundled_plugins_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinShunTools>" "${bundled_plugins_dir}/winshun.tools/WinShunTools.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinShunKill>" "${bundled_plugins_dir}/winshun.kill/WinShunKill.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/src/switches-plugin/package" "${bundled_plugins_dir}/winshun.switches"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinShunSwitches>" "${bundled_plugins_dir}/winshun.switches/WinShunSwitches.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinShunSwitchesApp>" "${bundled_plugins_dir}/winshun.switches/WinShunSwitchesApp.dll"
    DEPENDS WinShunTools WinShunKill WinShunSwitches WinShunSwitchesApp
    COMMENT "Staging the bundled plugins into ${bundled_plugins_dir}"
    VERBATIM)
install(DIRECTORY "${bundled_plugins_dir}/" DESTINATION plugins)

# Standalone support tool for a file dialog on the user's installed version.
add_subdirectory(tools/dialogreport EXCLUDE_FROM_ALL)

# Developer tool: index memory and search timings on the real snapshot.
qt_add_executable(wsbench tools/wsbench.cpp src/app/Settings.cpp src/app/platform/IniStore.cpp src/app/platform/Http.cpp
    src/app/platform/RegistryWatch.cpp src/app/platform/SettingBroadcast.cpp src/switches-plugin/platform/SwitchAudio.cpp
    src/switches-plugin/platform/SwitchExplorer.cpp src/switches-plugin/platform/SwitchKeepAwake.cpp src/switches-plugin/platform/SwitchRadios.cpp
    src/switches-plugin/platform/SwitchTheme.cpp src/switches-plugin/platform/SystemSwitches.cpp
    src/switches-plugin/platform/LidOverride.cpp # --switches
    src/app/platform/PaddleOcr.cpp src/app/platform/OcrTable.cpp src/app/platform/OcrFiles.cpp) # --ocr
target_include_directories(wsbench PRIVATE src/app src/app/platform ${PROJECT_SOURCE_DIR}/src/switches-plugin) # Settings: the user's crawl rules for --sync
target_link_libraries(wsbench PRIVATE wscore wsextract wsmcp wsplugin wscapture Qt6::Gui Qt6::Svg psapi winhttp advapi32 wsonnx
    windowsapp iphlpapi) # wsmcp: --mcp-host; wsplugin: --plugin; wscapture: --scroll-replay; advapi32: --open-probe; windowsapp, iphlpapi: --switches (the radios)
add_dependencies(wsbench WinShunPluginHost bundled_plugins library_plugins) # --plugin starts it from next to wsbench; the bundled and library plugins next to it too
set_target_properties(wsbench PROPERTIES WIN32_EXECUTABLE OFF)

# Memory report a user runs on their own machine (tools/memreport/README.md).
# One exe with the C runtime and miniz built in, no Qt: it runs beside any
# installed Win顺 version and is sent on its own, not installed.
add_executable(WinShunMemReport tools/memreport/memreport.cpp ${PROJECT_SOURCE_DIR}/third_party/miniz/miniz.c)
target_include_directories(WinShunMemReport PRIVATE ${PROJECT_SOURCE_DIR}/third_party/miniz)
target_compile_definitions(WinShunMemReport PRIVATE MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
target_link_libraries(WinShunMemReport PRIVATE winshun_options advapi32 ole32 pdh psapi shell32 user32 version wevtapi)
winshun_standalone(WinShunMemReport "Win顺 内存诊断 · WinShun memory report")

# Standalone, read-only support tool. Never shipped with the clock extension.
add_executable(WinShunClockReport EXCLUDE_FROM_ALL tools/clockreport/main.cpp src/plugin/runner/Json.cpp resources/plugin.manifest)
target_include_directories(WinShunClockReport PRIVATE src)
target_link_libraries(WinShunClockReport PRIVATE winshun_options advapi32 ole32 oleaut32 shell32 user32 version)
winshun_standalone(WinShunClockReport "Win顺 时钟诊断 · WinShun clock report")

# What reading the clipboard history's pictures does on a user's PC
# (tools/ocrtest/README.md): their pictures and OCR component, each reading
# watched from outside. Qt beside it, deployed by scripts/ocrtest.ps1; its
# own symbols kept, for the dumps it brings back.
qt_add_executable(WinShunOcrTest tools/ocrtest/ocrtest.cpp
    src/app/platform/PaddleOcr.cpp src/app/platform/OcrTable.cpp src/app/platform/OcrFiles.cpp
    src/app/platform/CrashRecord.cpp src/app/platform/CodeAddress.cpp)
target_include_directories(WinShunOcrTest PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/app/platform)
# kernel32 and user32 ahead of wscapture's windowsapp umbrella: the console
# calls come from kernel32 itself, not API sets an older Windows 10 may lack.
target_link_libraries(WinShunOcrTest PRIVATE kernel32 user32 winshun_options wscapture miniz Qt6::Gui Qt6::Sql
    wsonnx dbghelp psapi shell32 ole32 version advapi32)
target_compile_options(WinShunOcrTest PRIVATE /Z7)
target_link_options(WinShunOcrTest PRIVATE /DEBUG /OPT:REF /OPT:ICF)
set_target_properties(WinShunOcrTest PROPERTIES DISABLE_PRECOMPILE_HEADERS ON) # made without /Z7
set_target_properties(WinShunOcrTest PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
qt_add_resources(WinShunOcrTest "ocrtest" PREFIX /ocrtest BASE ${PROJECT_SOURCE_DIR}
    FILES resources/ocr/package.json docs/images/clipboard.jpg)

qt_add_executable(recording-probe tools/recording-probe.cpp src/app/platform/KeyListener.cpp)
target_include_directories(recording-probe PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(recording-probe PRIVATE wscapture wscore Qt6::Gui shcore)
set_target_properties(recording-probe PROPERTIES WIN32_EXECUTABLE OFF QT_QML_MODULE_NO_IMPORT_SCAN TRUE)

# Delta update packages (src/app/UpdateDelta.h), made and checked by
# scripts/release.ps1: WinShunDelta make / apply / line. Not deployed.
qt_add_executable(WinShunDelta tools/delta/main.cpp src/app/UpdateDelta.cpp src/app/UpdateDeltaMake.cpp
    src/app/UpdatePackage.cpp src/app/platform/IniStore.cpp src/app/platform/Http.cpp)
target_include_directories(WinShunDelta PRIVATE src/app src/core)
target_link_libraries(WinShunDelta PRIVATE wscore miniz zstd_full version winhttp ws2_32)
set_target_properties(WinShunDelta PROPERTIES WIN32_EXECUTABLE OFF QT_QML_MODULE_NO_IMPORT_SCAN TRUE)

if(WINSHUN_ASAN AND MSVC)
    # Fuzzing the parsers (tools/wsfuzz.cpp) with libFuzzer. They are built
    # into it again, instrumented for coverage, which steers the fuzzing.
    # Document readers too, all but PDF (PDFium is fuzzed upstream).
    add_executable(wsfuzz tools/wsfuzz.cpp
        src/core/ContentIndex.cpp src/core/ContentPattern.cpp src/core/ContentScanner.cpp src/core/FileIndex.cpp src/core/Ntfs.cpp
        src/core/Pinyin.cpp src/core/PinyinTable.cpp src/core/TextUtil.cpp src/core/Win32Util.cpp src/core/Wtf8.cpp
        src/extract/Cfb.cpp src/extract/Doc.cpp src/extract/Epub.cpp src/extract/Extract.cpp src/extract/Markup.cpp
        src/extract/Mhtml.cpp src/extract/Ooxml.cpp src/extract/Ppt.cpp src/extract/Rtf.cpp src/extract/Writer.cpp
        src/extract/Xls.cpp src/extract/Xml.cpp src/extract/Zip.cpp)
    target_include_directories(wsfuzz PRIVATE src/core src/extract)
    target_compile_options(wsfuzz PRIVATE /fsanitize=fuzzer)
    set_target_properties(wsfuzz PROPERTIES DISABLE_PRECOMPILE_HEADERS ON) # other compiler settings
    target_link_libraries(wsfuzz PRIVATE Qt6::Core winshun_options wscore miniz) # wscore: what the parsers call besides
endif()

if(WINSHUN_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

winshun_share_precompiled_headers()
