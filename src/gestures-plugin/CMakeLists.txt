# WinShunGestures.exe: the winshun.gestures plugin for the plugin library
# (package/, "鼠标手势"; not in the setup), a resident C++ plugin on the
# single-header SDK (src/plugins-sdk/winshun.h): hold the right button and
# draw, push into a corner, rub an edge. No Qt,
# the C runtime linked in. The rules (Gesture) are plain C++ that
# tests/tst_gestures.cpp builds in again; Engine hooks the mouse and draws
# the trail with GDI+, Cards the notes, the card that asks first, the
# translation and the QR code (QrEncode); EdgeMark the bar on an edge where the wheel is taken,
# Brightness sets a screen's; BlackScreen stands in for 关闭屏幕 where the
# display off would put the PC to sleep; Selection reads the words selected
# with UI Automation.
# EditorHost starts the settings window (below) as `WinShunGestures.exe
# --editor`, and EditorStub.cpp is that start (still no Qt in the exe).
add_executable(WinShunGestures
    main.cpp
    BlackScreen.cpp BlackScreen.h
    Brightness.cpp Brightness.h
    Cards.cpp Cards.h
    EdgeMark.cpp EdgeMark.h
    EditorHost.cpp EditorHost.h
    EditorStub.cpp EditorStub.h
    Engine.cpp Engine.h
    Gesture.cpp Gesture.h
    Look.h
    QrEncode.cpp QrEncode.h
    Selection.cpp Selection.h
    ${PROJECT_SOURCE_DIR}/resources/plugin.manifest
)
target_include_directories(WinShunGestures PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk ${PROJECT_SOURCE_DIR}/src/plugins-common)
target_link_libraries(WinShunGestures PRIVATE winshun_options user32 gdi32 gdiplus shcore shell32 advapi32 ole32 oleaut32 dwmapi dxva2 wbemuuid powrprof)
# The few icons the cards draw: a subset of Phosphor (icons/make-subset.py).
winshun_standalone(WinShunGestures "Win顺 鼠标手势" DATA PHOSPHOR_GESTURES RCDATA ../src/gestures-plugin/icons/PhosphorGestures.ttf)

# The settings window (设置 on the plugin's card): Qt Quick on Win顺's own
# Qt, as the capture's and the developer tools' windows are. The exe above
# stays without Qt: `WinShunGestures.exe --editor` finds Win顺's folder
# (WS_APP_DIR), puts it on the DLL path and loads WinShunGesturesEditor.dll
# from its own folder; the plugin and the window talk in JSON lines over
# the window's stdin and stdout (editor/EditorLink.h). The rules (Gesture.cpp)
# are built in again, so it names and reads them as the plugin does.
# GestureEditor, the models and the pad's reader are QML types: in the
# module's own target.
set(own_qml ../capture-plugin/qml/SettingsSearch.qml)
foreach(name IN ITEMS GesturesWindow GestureList GesturePad RuleRow ShortcutRow SlotRow ActionPicker ActionButton ZoneButton TriggerButton PickerPanel
                      PickRow CornersPage ProgramsPage GeneralPage ProgramPicker BarRow)
    list(APPEND own_qml "editor/qml/${name}.qml")
endforeach()
winshun_window(WinShunGesturesEditor
    SOURCES
        editor/EditorMain.cpp
        editor/EditorLink.cpp editor/EditorLink.h
        editor/GestureEditor.cpp editor/GestureEditor.h
        editor/PadReader.cpp editor/PadReader.h
        editor/RuleModels.cpp editor/RuleModels.h
        Gesture.cpp Gesture.h
        ${PROJECT_SOURCE_DIR}/src/app/HotkeyRule.h
    SHARED ToggleSwitch ToggleGlow InputBox CenteredNumber KeyCap HotkeyRecorder SettingsSection SettingsSectionLead SettingRow
           SettingRowMarks SettingRowTip PageTabs ScopeTabs ScopeTabSub ScopeTabPluginSub Chip SettingTextArea
    OWN ${own_qml})
target_include_directories(WinShunGesturesEditor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/editor ${PROJECT_SOURCE_DIR}/src/plugins-sdk)

# Embedded English and Russian translations, as in the host.
# cmake --build --preset release --target gestures_lupdate
qt_add_lupdate(WinShunGesturesEditor LUPDATE_TARGET gestures_lupdate
    TS_FILES editor/i18n/gestures_en.ts editor/i18n/gestures_ru.ts editor/i18n/gestures_zh_TW.ts
    OPTIONS -source-language zh_CN -no-obsolete -locations none)
winshun_translations(WinShunGesturesEditor gestures_translation editor/i18n/gestures)

winshun_library_plugin(winshun.gestures PROGRAMS WinShunGestures WinShunGesturesEditor
    FILES third_party/phosphor/LICENSE licenses/phosphor.txt)
