# WinShunMediaDecode.exe: the winshun.media plugin for the plugin library
# (package/, "媒体预览增强"; not in the setup). When Windows' Media Foundation
# cannot play a video or audio file in the preview (e.g. Sony XAVC HS 10-bit
# 4:2:2 HEVC + LPCM MP4, HEVC without Windows extensions, MKV/MOV/ProRes,
# high-bit-depth WAV), WinShun spawns this standalone helper in a Job Object
# to decode frames into shared memory and play audio via miniaudio (WASAPI).
#
# FFmpeg LGPL shared Windows build (BtbN/FFmpeg-Builds end-of-month release,
# kept for 2 years, pinned SHA-256). Only the 5 runtime DLLs needed for
# decoding/scaling/resampling are staged into ffmpeg\ beside the helper; the
# CLI tools, avfilter and avdevice are omitted.
set(FFMPEG_TAG autobuild-2026-11-30-12-45)
set(FFMPEG_BASENAME ffmpeg-n8.1.3-1018-g945159fc5b-win64-lgpl-shared-8.1)
set(FFMPEG_SHA256 ee25bbe9f737686b2184ff119cada3f3db3371e73d9a5839c63feaee84537d4e)
set(FFMPEG_ROOT "${CMAKE_BINARY_DIR}/_deps/ffmpeg-${FFMPEG_TAG}")
set(FFMPEG_DIR "${FFMPEG_ROOT}/${FFMPEG_BASENAME}")
if(NOT EXISTS "${FFMPEG_DIR}/lib/avformat.lib")
    set(archive "${CMAKE_BINARY_DIR}/_deps/${FFMPEG_BASENAME}.zip")
    winshun_download(
        "https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/${FFMPEG_TAG}/${FFMPEG_BASENAME}.zip"
        "${archive}" "${FFMPEG_SHA256}")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${FFMPEG_ROOT}")
    file(REMOVE "${archive}")
endif()

set(ffmpeg_dlls
    "${FFMPEG_DIR}/bin/avformat-62.dll"
    "${FFMPEG_DIR}/bin/avcodec-62.dll"
    "${FFMPEG_DIR}/bin/avutil-60.dll"
    "${FFMPEG_DIR}/bin/swscale-9.dll"
    "${FFMPEG_DIR}/bin/swresample-6.dll")
set(ffmpeg_libs
    "${FFMPEG_DIR}/lib/avformat.lib"
    "${FFMPEG_DIR}/lib/avcodec.lib"
    "${FFMPEG_DIR}/lib/avutil.lib"
    "${FFMPEG_DIR}/lib/swscale.lib"
    "${FFMPEG_DIR}/lib/swresample.lib")
foreach(file IN LISTS ffmpeg_dlls ffmpeg_libs "${FFMPEG_DIR}/LICENSE.txt")
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "FFmpeg ${FFMPEG_TAG} lacks ${file}")
    endif()
endforeach()

add_executable(WinShunMediaDecode
    main.cpp
    Decoder.cpp
    Decoder.h
)
target_include_directories(WinShunMediaDecode PRIVATE
    ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/plugins-common
    ${PROJECT_SOURCE_DIR}/third_party/miniaudio
    "${FFMPEG_DIR}/include")
target_link_libraries(WinShunMediaDecode PRIVATE
    winshun_options
    ${ffmpeg_libs}
    ole32)
winshun_standalone(WinShunMediaDecode "Win顺 媒体预览解码")
set_target_properties(WinShunMediaDecode PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/media-plugin")

# Place the 5 LGPL FFmpeg DLLs beside WinShunMediaDecode.exe in its own build
# output directory so unit tests can launch it without staging every plugin or
# polluting the top-level build directory.
add_custom_command(TARGET WinShunMediaDecode POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ffmpeg_dlls} "$<TARGET_FILE_DIR:WinShunMediaDecode>"
    VERBATIM)

set(media_package_files
    "${FFMPEG_DIR}/LICENSE.txt" licenses/ffmpeg-lgpl.txt
    third_party/miniaudio/LICENSE licenses/miniaudio.txt)
foreach(dll IN LISTS ffmpeg_dlls)
    cmake_path(GET dll FILENAME name)
    list(APPEND media_package_files "${dll}" "${name}")
endforeach()

winshun_library_plugin(winshun.media PROGRAMS WinShunMediaDecode NEEDS_THIS_VERSION FILES ${media_package_files})
