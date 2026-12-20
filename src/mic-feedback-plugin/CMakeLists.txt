# WinShunMicFeedback.exe: the winshun.mic-feedback plugin for the plugin library
# (package/, "麦克风反馈"; not in the setup). A resident C++ plugin on the
# single-header SDK (src/plugins-sdk/winshun.h): reads local microphone
# amplitude via WASAPI and draws a bottom-of-screen waveform with software
# Direct2D. No Qt and no external dependencies; the C runtime is linked in.
# Meter (DSP/gating) and Overlay geometry are plain C++ that
# tests/tst_micfeedback.cpp builds in directly.
add_executable(WinShunMicFeedback
    main.cpp
    AudioInput.cpp AudioInput.h
    Meter.cpp Meter.h
    Overlay.cpp Overlay.h
    SessionMonitor.cpp SessionMonitor.h
    WinShunMicFeedback.manifest
)
target_include_directories(WinShunMicFeedback PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(WinShunMicFeedback PRIVATE winshun_options d2d1 dwrite ole32 shell32 shcore user32 gdi32)
winshun_standalone(WinShunMicFeedback "Win顺 麦克风反馈")
winshun_library_plugin(winshun.mic-feedback PROGRAMS WinShunMicFeedback)
