# WinShunKill.exe: the winshun.kill plugin ("结束进程") that comes with Win顺
# (plugins/winshun.kill; the bundled_plugins target copies it in), a resident
# C++ plugin on the single-header SDK (src/plugins-sdk/winshun.h). A program
# of its own, so it may declare `elevated` and end processes run as
# administrator while Win顺 runs so (GitHub #517). No Qt, the C runtime
# linked in. The processes (Processes) are plain C++ that tests/tst_kill.cpp
# builds in again.
add_executable(WinShunKill
    main.cpp
    Processes.cpp Processes.h
    ${PROJECT_SOURCE_DIR}/resources/WinShunKill.rc
)
target_include_directories(WinShunKill PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(WinShunKill PRIVATE winshun_options ntdll dwmapi version)
set_target_properties(WinShunKill PROPERTIES AUTOMOC OFF MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
