# WinShunDeskBox.exe: the winshun.deskbox plugin for the plugin library
# (package/, "桌面盒子"; not in the setup), a resident C++ plugin on the
# single-header SDK (src/plugins-sdk/winshun.h):
#   - Wallpaper-layer real-folder portals & Win顺-indexed Smart Boxes (zero
#     Explorer DLL injection; survives Win+D and explorer.exe restarts).
#   - Instant Peek topmost overlay, Privacy Shield, roll-up headers, multi-tab
#     boxes, native OLE drag-in/drag-out, and inline Pinyin filtering.
#   - Dry-run auto-organize rules with transactional Undo log.
#   - Direct2D software rendering (D2D1_RENDER_TARGET_TYPE_SOFTWARE) + IdleTrim;
#     Manager & Quick Note editor rendered by Win顺 hostUi.
add_executable(WinShunDeskBox
    main.cpp
    BoxHost.cpp BoxHost.h
    BoxRenderer.cpp BoxRenderer.h
    ConflictCheck.cpp ConflictCheck.h
    DesktopLayer.cpp DesktopLayer.h
    Look.h
    ManagerUi.cpp ManagerUi.h
    Matcher.cpp Matcher.h
    Model.cpp Model.h
    Organizer.cpp Organizer.h
    PhosphorIcons.cpp PhosphorIcons.h
    PopupMenu.cpp PopupMenu.h
    RenameEditor.cpp RenameEditor.h
    ShellBridge.cpp ShellBridge.h
    SmartBox.cpp SmartBox.h
    WallpaperBlur.cpp WallpaperBlur.h
    WinShunDeskBox.manifest
    ${PROJECT_SOURCE_DIR}/src/core/Pinyin.cpp ${PROJECT_SOURCE_DIR}/src/core/Pinyin.h
    ${PROJECT_SOURCE_DIR}/src/core/PinyinTable.cpp
)
target_include_directories(WinShunDeskBox PRIVATE
    ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/plugins-common
    ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(WinShunDeskBox PRIVATE
    winshun_options d2d1 dwrite windowscodecs shcore shell32 shlwapi ole32 oleaut32 user32 gdi32 uxtheme psapi winmm imm32)
winshun_standalone(WinShunDeskBox "Win顺 桌面盒子" DATA PHOSPHOR_DESKBOX RCDATA ../src/deskbox-plugin/icons/PhosphorDeskBox.ttf)
winshun_library_plugin(winshun.deskbox PROGRAMS WinShunDeskBox
    FILES third_party/phosphor/LICENSE licenses/phosphor.txt)
