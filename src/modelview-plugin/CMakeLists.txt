# winshun.models: FBX and OBJ model preview. The loaders, camera, renderer
# and the file association are a library without a window (the tests drive
# them); the window is the app DLL behind a small WinShunModels.exe, as
# 开发工具 is behind WinShunDevTools.exe.
set(ufbx_dir ${PROJECT_SOURCE_DIR}/third_party/ufbx)

qt_add_library(wsmodelview STATIC
    ModelScene.h
    FbxLoader.cpp FbxLoader.h
    ObjLoader.cpp ObjLoader.h
    Tga.cpp Tga.h
    Camera.cpp Camera.h
    Renderer.cpp Renderer.h
    Association.cpp Association.h
    ${ufbx_dir}/ufbx.c ${ufbx_dir}/ufbx.h
)
target_include_directories(wsmodelview PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(wsmodelview PRIVATE ${ufbx_dir})
target_link_libraries(wsmodelview PUBLIC winshun_options Qt6::Core Qt6::Gui PRIVATE d3d11 d3dcompiler advapi32 shell32)

winshun_window_starter(WinShunModels "Win顺 模型预览")

winshun_window(WinShunModelsApp
    SOURCES ModelsMain.cpp ModelTool.cpp ModelTool.h ModelViewItem.cpp ModelViewItem.h
            ${PROJECT_SOURCE_DIR}/src/capture-plugin/Protocol.cpp
    SHARED ToggleSwitch ToggleGlow
    OWN qml/ModelWindow.qml qml/ModelToolbar.qml
    LIBRARIES wsmodelview)

qt_add_lupdate(WinShunModelsApp LUPDATE_TARGET models_lupdate
    TS_FILES i18n/models_en.ts i18n/models_ru.ts i18n/models_zh_TW.ts
    SOURCES ModelsMain.cpp ModelTool.cpp FbxLoader.cpp ObjLoader.cpp Renderer.cpp qml/ModelWindow.qml
        qml/ModelToolbar.qml)
winshun_translations(WinShunModelsApp models_translation i18n/models)

winshun_library_plugin(winshun.models PROGRAMS WinShunModels WinShunModelsApp NEEDS_THIS_VERSION
    FILES third_party/ufbx/LICENSE licenses/ufbx.txt)
