# WinShunExplorerTabs.exe: the winshun.explorer-tabs plugin for the plugin
# library (package/, "资源管理器标签页"; not in the setup), a resident C++
# plugin on the single-header SDK (src/plugins-sdk/winshun.h): new File
# Explorer folder windows become tabs of a window already open. No Qt, the
# C runtime linked in. The rules (Rules), the hidden windows and their
# journal (Hider), the closing of spare tabs (Closer), the tabs kept for
# the next logon (Session) and the DLLs from elsewhere logged for #331
# (Modules) are plain C++ that tests/tst_explorertabs.cpp builds in again.
add_executable(WinShunExplorerTabs
    main.cpp
    Engine.cpp Engine.h Explorer.h
    Keeper.cpp Keeper.h
    ReopenKey.cpp ReopenKey.h
    Session.cpp Session.h
    Rules.cpp Rules.h
    Hider.cpp Hider.h
    Closer.cpp Closer.h
    Modules.cpp Modules.h
)
target_include_directories(WinShunExplorerTabs PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(WinShunExplorerTabs PRIVATE winshun_options ole32 oleaut32 shell32 user32 dwmapi advapi32 psapi)
winshun_standalone(WinShunExplorerTabs "Win顺 资源管理器标签页")
# The permission `elevated` is not in 0.18.0: a host that does not know it turns the whole plugin down.
winshun_library_plugin(winshun.explorer-tabs PROGRAMS WinShunExplorerTabs NEEDS_THIS_VERSION)
