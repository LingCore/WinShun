# What the tests read without a window: the reader, the writer, the rows.
qt_add_library(wsdevtools STATIC Json.cpp Json.h Launcher.cpp Launcher.h)
target_include_directories(wsdevtools PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wsdevtools PUBLIC winshun_options Qt6::Core)

winshun_window_starter(WinShunDevTools "Win顺 开发工具")

# JsonTree and JsonTool are QML types: in the module's own target (the tests compile them in too).
winshun_window(WinShunDevToolsApp
    SOURCES DevMain.cpp JsonTree.cpp JsonTree.h JsonTool.cpp JsonTool.h ${PROJECT_SOURCE_DIR}/src/capture-plugin/Protocol.cpp
    OWN qml/JsonWindow.qml qml/JsonToolbar.qml qml/JsonTextPane.qml qml/JsonTreePane.qml qml/JsonRow.qml
    LIBRARIES wsdevtools)

qt_add_lupdate(WinShunDevToolsApp LUPDATE_TARGET devtools_lupdate
    TS_FILES i18n/devtools_en.ts i18n/devtools_ru.ts i18n/devtools_zh_TW.ts SOURCES Json.cpp Launcher.cpp)
winshun_translations(WinShunDevToolsApp devtools_translation i18n/devtools)

winshun_library_plugin(winshun.devtools PROGRAMS WinShunDevTools WinShunDevToolsApp NEEDS_THIS_VERSION)
