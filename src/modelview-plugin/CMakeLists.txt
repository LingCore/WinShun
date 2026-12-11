# winshun.models: FBX model preview. The loader, camera, renderer and the
# file association are a library without a window (the tests drive them); the
# window is the app DLL behind a small WinShunModels.exe, as 开发工具 is behind
# WinShunDevTools.exe.
set(app_dir ${PROJECT_SOURCE_DIR}/src/app)
set(ufbx_dir ${PROJECT_SOURCE_DIR}/third_party/ufbx)

qt_add_library(wsmodelview STATIC
    ModelScene.h
    FbxLoader.cpp FbxLoader.h
    Tga.cpp Tga.h
    Camera.cpp Camera.h
    Renderer.cpp Renderer.h
    Association.cpp Association.h
    ${ufbx_dir}/ufbx.c ${ufbx_dir}/ufbx.h
)
target_include_directories(wsmodelview PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(wsmodelview PRIVATE ${ufbx_dir})
target_link_libraries(wsmodelview PUBLIC winshun_options Qt6::Core Qt6::Gui PRIVATE d3d11 d3dcompiler advapi32 shell32)

add_executable(WinShunModels WIN32 stub/main.cpp ${PROJECT_SOURCE_DIR}/resources/WinShunModels.rc
    ${PROJECT_SOURCE_DIR}/resources/plugin.manifest)
target_link_libraries(WinShunModels PRIVATE winshun_options)
target_link_options(WinShunModels PRIVATE /ENTRY:wmainCRTStartup)
set_target_properties(WinShunModels PROPERTIES AUTOMOC OFF MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(models_qml)
foreach(name IN ITEMS Theme Hook UiScale WindowEdge HoverTip HoverTipBody HoverTipWindow DropMenu Glyph GlyphFont TitleBar
    ToggleSwitch ToggleGlow FlatButton FocusRing Caret ListScrollBar ListWheelScroll ScrollPixelAlignment)
    list(APPEND models_qml "${app_dir}/qml/${name}.qml")
endforeach()
foreach(name IN ITEMS ModelWindow ModelToolbar)
    list(APPEND models_qml "${CMAKE_CURRENT_SOURCE_DIR}/qml/${name}.qml")
endforeach()
foreach(file IN LISTS models_qml)
    get_filename_component(name "${file}" NAME)
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
endforeach()
set_source_files_properties("${app_dir}/qml/Theme.qml" PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
# The 界面风格, as WinShun's own module has them (src/app/CMakeLists.txt).
file(GLOB theme_qml CONFIGURE_DEPENDS "${app_dir}/qml/themes/*/*.qml")
foreach(file IN LISTS theme_qml)
    file(RELATIVE_PATH alias "${app_dir}/qml" "${file}")
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${alias}" QT_QML_SKIP_QMLDIR_ENTRY TRUE)
endforeach()
list(APPEND models_qml ${theme_qml})
file(GLOB theme_images CONFIGURE_DEPENDS "${app_dir}/qml/themes/*/*.png")
foreach(file IN LISTS theme_images)
    file(RELATIVE_PATH alias "${app_dir}/qml" "${file}")
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${alias}")
endforeach()

qt_add_library(WinShunModelsApp SHARED ModelsMain.cpp ModelTool.cpp ModelTool.h ModelViewItem.cpp ModelViewItem.h
    ${PROJECT_SOURCE_DIR}/src/capture-plugin/Protocol.cpp
    ${app_dir}/SystemTheme.cpp ${app_dir}/SystemTheme.h
    ${app_dir}/PhosphorGlyph.cpp ${app_dir}/PhosphorGlyph.h
    ${app_dir}/StyleHook.cpp ${app_dir}/StyleHook.h
    ${app_dir}/WindowFrame.cpp ${app_dir}/WindowFrame.h
    ${app_dir}/Phosphor.cpp ${app_dir}/platform/WindowEffects.cpp ${app_dir}/platform/ShellDialogs.cpp
    ${app_dir}/platform/Foreground.cpp ${app_dir}/platform/DragOut.cpp
    ${app_dir}/platform/HotPages.cpp ${app_dir}/platform/HotPages.h
    ${app_dir}/platform/IdleTrim.cpp ${app_dir}/platform/IdleTrim.h)
qt_add_qml_module(WinShunModelsApp URI WinShun VERSION 1.0 NO_PLUGIN NO_IMPORT_SCAN NO_GENERATE_EXTRA_QMLDIRS
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/WinShun" QML_FILES ${models_qml} RESOURCES ${theme_images})
set_target_properties(WinShunModelsApp PROPERTIES QT_QMLCACHEGEN_ARGUMENTS "--only-bytecode")
target_include_directories(WinShunModelsApp PRIVATE ${app_dir})
target_link_libraries(WinShunModelsApp PRIVATE wsmodelview wscore Qt6::Gui Qt6::Qml Qt6::Quick
    advapi32 comctl32 dwmapi gdi32 imm32 ole32 oleaut32 psapi shell32 shcore shlwapi user32 uxtheme)
qt_add_resources(WinShunModelsApp "models_icons" PREFIX /fonts BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf" "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")

qt_add_lupdate(WinShunModelsApp LUPDATE_TARGET models_lupdate
    TS_FILES i18n/models_en.ts i18n/models_ru.ts
    SOURCES ModelsMain.cpp ModelTool.cpp FbxLoader.cpp Renderer.cpp qml/ModelWindow.qml qml/ModelToolbar.qml)
set(qm_file "${CMAKE_CURRENT_BINARY_DIR}/models_en.qm")
file(RELATIVE_PATH qm_relative "${CMAKE_CURRENT_SOURCE_DIR}" "${qm_file}")
add_custom_command(OUTPUT "${qm_file}"
    COMMAND Qt6::lrelease i18n/models_en.ts -qm "${qm_relative}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/i18n/models_en.ts"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
set(qm_ru_file "${CMAKE_CURRENT_BINARY_DIR}/models_ru.qm")
file(RELATIVE_PATH qm_ru_relative "${CMAKE_CURRENT_SOURCE_DIR}" "${qm_ru_file}")
add_custom_command(OUTPUT "${qm_ru_file}"
    COMMAND Qt6::lrelease i18n/models_ru.ts -qm "${qm_ru_relative}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/i18n/models_ru.ts"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
qt_add_resources(WinShunModelsApp "models_translation" PREFIX /i18n
    BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES "${qm_file}" "${qm_ru_file}")
