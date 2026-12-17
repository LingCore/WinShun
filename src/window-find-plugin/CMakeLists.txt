# WinShunWindowFind.exe: the winshun.window-find plugin for the plugin library
# (package/, "窗内定位"; not in the setup), a resident C++ plugin on the
# single-header SDK (src/plugins-sdk/winshun.h):
#   - Blind type-to-locate (pinyin + fuzzy) in standard list/tree controls
#     (SysListView32, SysTreeView32, ListBox) with an on-demand keyboard hook.
#   - Global shortcut (Win+Alt+F) / launcher command (窗内 / 定位 / wf) to
#     search all interactive UI Automation elements across any active window
#     (tabs, list/tree items, buttons, checkboxes/switches, links, menus) with
#     real-time accent highlight ring (HighlightMark).
# No Qt, static CRT, Direct2D software rendering (~3 MB idle + IdleTrim).
add_executable(WinShunWindowFind
    main.cpp
    Matcher.cpp Matcher.h
    UiaScanner.cpp UiaScanner.h
    HighlightMark.cpp HighlightMark.h
    FocusWatch.cpp FocusWatch.h
    PopupWindow.cpp PopupWindow.h
    ThreadNote.h
    WinShunWindowFind.manifest
    ${PROJECT_SOURCE_DIR}/src/core/Pinyin.cpp ${PROJECT_SOURCE_DIR}/src/core/Pinyin.h
    ${PROJECT_SOURCE_DIR}/src/core/PinyinTable.cpp
    ${PROJECT_SOURCE_DIR}/src/core/TextUtil.cpp ${PROJECT_SOURCE_DIR}/src/core/TextUtil.h
    ${PROJECT_SOURCE_DIR}/src/app/platform/CodeAddress.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/CodeAddress.h
)
target_compile_definitions(WinShunWindowFind PRIVATE WINSHUN_WITH_CRASHNOTE)
target_include_directories(WinShunWindowFind PRIVATE
    ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/plugins-common
    ${PROJECT_SOURCE_DIR}/src/core
    ${PROJECT_SOURCE_DIR}/src/app/platform)
target_link_libraries(WinShunWindowFind PRIVATE
    winshun_options user32 gdi32 comctl32 dwmapi d2d1 dwrite shcore ole32 oleaut32 oleacc uiautomationcore psapi advapi32)
winshun_standalone(WinShunWindowFind "Win顺 窗内定位")
winshun_library_plugin(winshun.window-find PROGRAMS WinShunWindowFind)
