# WinShunMicFeedback.exe: the winshun.mic-feedback plugin for the plugin library
# (package/, "语音与麦克风"; not in the setup). A resident C++ plugin on the
# single-header SDK (src/plugins-sdk/winshun.h):
#   - Pure local WASAPI microphone waveform monitor + Core Audio session icon
#   - Modern global voice dictation (zero-hook Raw Input hold-to-talk +
#     double-tap hands-free lock + local offline multi-model sherpa-onnx C API
#     [Qwen3-ASR / SenseVoice-Small / Parakeet TDT / Whisper Large-v3-Turbo] /
#     cloud ASR + personal dictionary & polyphonic homophone correction +
#     optional AI polish + voice history)
# No Qt; sherpa-onnx C API (Apache 2.0) and its matched onnxruntime.dll (MIT)
# are staged in sherpa\ next to the exe and loaded dynamically only when local
# ASR runs so idle RAM stays ~6 MB.
set(SHERPA_ONNX_VERSION v2.0.4)
set(SHERPA_ONNX_STEM "sherpa-onnx-${SHERPA_ONNX_VERSION}-win-x64-shared-MT-Release-no-tts-lib")
set(SHERPA_ONNX_ARCHIVE_SHA256 cb82aa455d4058ab68b64ba0db79f35aabc407c93b679608116555ea1b6a18ae)
set(SHERPA_ONNX_HEADER_SHA256 584fab7e0a2e5efc2655fcf181f5949bf2fb506fbec0994c042cdf57b3ed277b)
set(SHERPA_ONNX_LICENSE_SHA256 cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30)
set(SHERPA_ONNX_DIR "${CMAKE_BINARY_DIR}/_deps/sherpa-onnx-${SHERPA_ONNX_VERSION}-win-x64" CACHE INTERNAL "")

if(NOT EXISTS "${SHERPA_ONNX_DIR}/lib/sherpa-onnx-c-api.dll"
   OR NOT EXISTS "${SHERPA_ONNX_DIR}/lib/onnxruntime.dll"
   OR NOT EXISTS "${SHERPA_ONNX_DIR}/lib/onnxruntime_providers_shared.dll")
    set(sherpa_archive "${CMAKE_BINARY_DIR}/_deps/${SHERPA_ONNX_STEM}.tar.bz2")
    winshun_download(
        "https://github.com/k2-fsa/sherpa-onnx/releases/download/${SHERPA_ONNX_VERSION}/${SHERPA_ONNX_STEM}.tar.bz2"
        "${sherpa_archive}" "${SHERPA_ONNX_ARCHIVE_SHA256}")
    file(ARCHIVE_EXTRACT INPUT "${sherpa_archive}" DESTINATION "${SHERPA_ONNX_DIR}"
        PATTERNS "${SHERPA_ONNX_STEM}/lib/*.dll")
    file(MAKE_DIRECTORY "${SHERPA_ONNX_DIR}/lib")
    foreach(dll IN ITEMS sherpa-onnx-c-api.dll onnxruntime.dll onnxruntime_providers_shared.dll)
        file(RENAME "${SHERPA_ONNX_DIR}/${SHERPA_ONNX_STEM}/lib/${dll}" "${SHERPA_ONNX_DIR}/lib/${dll}")
    endforeach()
    file(REMOVE_RECURSE "${SHERPA_ONNX_DIR}/${SHERPA_ONNX_STEM}")
endif()
if(NOT EXISTS "${SHERPA_ONNX_DIR}/include/sherpa-onnx/c-api/c-api.h")
    winshun_download(
        "https://raw.githubusercontent.com/k2-fsa/sherpa-onnx/${SHERPA_ONNX_VERSION}/sherpa-onnx/c-api/c-api.h"
        "${SHERPA_ONNX_DIR}/include/sherpa-onnx/c-api/c-api.h" "${SHERPA_ONNX_HEADER_SHA256}")
endif()
if(NOT EXISTS "${SHERPA_ONNX_DIR}/LICENSE")
    winshun_download(
        "https://raw.githubusercontent.com/k2-fsa/sherpa-onnx/${SHERPA_ONNX_VERSION}/LICENSE"
        "${SHERPA_ONNX_DIR}/LICENSE" "${SHERPA_ONNX_LICENSE_SHA256}")
endif()

add_library(sherpa_onnx_headers INTERFACE IMPORTED GLOBAL)
set_target_properties(sherpa_onnx_headers PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${SHERPA_ONNX_DIR}/include")

# Clean up any legacy root-level onnxruntime.dll from earlier SenseVoice-only builds.
file(REMOVE "${library_plugins_dir}/winshun.mic-feedback/onnxruntime.dll")

add_executable(WinShunMicFeedback
    main.cpp
    AudioInput.cpp AudioInput.h
    CloudAsr.cpp CloudAsr.h
    Fbank.cpp Fbank.h
    GpuAsr.cpp GpuAsr.h
    HistoryStore.cpp HistoryStore.h
    LocalAsr.cpp LocalAsr.h
    Meter.cpp Meter.h
    Overlay.cpp Overlay.h
    SessionMonitor.cpp SessionMonitor.h
    SoundCue.cpp SoundCue.h
    TextInjector.cpp TextInjector.h
    TextPostProcess.cpp TextPostProcess.h
    ${PROJECT_SOURCE_DIR}/src/core/PinyinTable.cpp
    ${PROJECT_SOURCE_DIR}/third_party/miniz/miniz.c
    VoiceCommand.cpp VoiceCommand.h
    VoiceTrigger.cpp VoiceTrigger.h
    WinShunMicFeedback.manifest
)
target_include_directories(WinShunMicFeedback PRIVATE
    ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/core
    ${PROJECT_SOURCE_DIR}/third_party/miniz)
target_link_libraries(WinShunMicFeedback PRIVATE
    winshun_options sherpa_onnx_headers
    d2d1 dwrite ole32 shell32 shcore shlwapi user32 gdi32 winhttp bcrypt winmm ws2_32)
winshun_standalone(WinShunMicFeedback "Win顺 语音与麦克风")
winshun_library_plugin(winshun.mic-feedback PROGRAMS WinShunMicFeedback
    FILES
        "${SHERPA_ONNX_DIR}/lib/sherpa-onnx-c-api.dll" "sherpa/sherpa-onnx-c-api.dll"
        "${SHERPA_ONNX_DIR}/lib/onnxruntime.dll" "sherpa/onnxruntime.dll"
        "${SHERPA_ONNX_DIR}/lib/onnxruntime_providers_shared.dll" "sherpa/onnxruntime_providers_shared.dll"
        "${SHERPA_ONNX_DIR}/LICENSE" "licenses/sherpa-onnx/LICENSE.txt"
        "${ORT_DIR}/LICENSE" "licenses/onnxruntime/LICENSE.txt"
        "${ORT_DIR}/ThirdPartyNotices.txt" "licenses/onnxruntime/ThirdPartyNotices.txt")
