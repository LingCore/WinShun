# WinShunBreak.exe: the winshun.break plugin in the plugin library (package/,
# "休息提醒"; not in the setup), a resident C++ plugin on the single-header SDK
# (src/plugins-sdk/winshun.h): a short break every so often, a long one every
# few, the screen dimmed with a countdown. Direct2D and DirectWrite draw the
# windows; no Qt, the C runtime linked in. The clock (Schedule) is plain
# C++ that tests/tst_break.cpp builds in again.
add_executable(WinShunBreak
    main.cpp
    Core.h
    Keys.h
    Layout.h
    Schedule.cpp Schedule.h
    Sense.cpp Sense.h
    Ui.cpp Ui.h
    WinShunBreak.manifest
)
target_include_directories(WinShunBreak PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(WinShunBreak PRIVATE winshun_options d2d1 dwrite shcore wtsapi32 powrprof shell32 user32 gdi32)
winshun_standalone(WinShunBreak "Win顺 休息提醒")
winshun_library_plugin(winshun.break PROGRAMS WinShunBreak)
