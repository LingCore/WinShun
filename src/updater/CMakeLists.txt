# WinShunUpdate.exe: puts a portable copy's new files in place while Win顺
# is not running, and starts Win顺 again after a Setup that failed (see
# main.cpp; Updater runs it). Plain Win32 with the C runtime linked in and
# no Qt, so that a copy of this one file runs from anywhere.
add_executable(WinShunUpdate WIN32
    main.cpp
    Swap.cpp Swap.h)
target_link_libraries(WinShunUpdate PRIVATE winshun_options shell32 user32)
winshun_standalone(WinShunUpdate "Win顺 更新 · WinShun Update")

install(TARGETS WinShunUpdate RUNTIME DESTINATION .)
