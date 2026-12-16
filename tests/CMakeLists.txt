find_package(Qt6 6.8 REQUIRED COMPONENTS Test QuickTest)

qt_add_executable(tst_windowsearch tst_windowsearch.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/WindowSearch.cpp)
target_include_directories(tst_windowsearch PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_windowsearch PRIVATE wscore Qt6::Test user32 dwmapi)
set_target_properties(tst_windowsearch PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_windowsearch COMMAND tst_windowsearch -o -,txt)
set_tests_properties(tst_windowsearch PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_queryhistory tst_queryhistory.cpp)
target_link_libraries(tst_queryhistory PRIVATE wscore Qt6::Test)
# The programs kept in the notification area, listed in 应用 › 运行 (GitHub #738).
qt_add_executable(tst_trayprograms tst_trayprograms.cpp)
target_link_libraries(tst_trayprograms PRIVATE wscore Qt6::Test)
qt_add_executable(tst_pluginreadme tst_pluginreadme.cpp ${PROJECT_SOURCE_DIR}/src/app/PluginReadme.cpp)
target_include_directories(tst_pluginreadme PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_pluginreadme PRIVATE wscore winshun_options Qt6::Gui Qt6::Test)
# Paths and names garbled by UTF-8 read in the ANSI code page, undone (GitHub #346).
qt_add_executable(tst_mojibake tst_mojibake.cpp)
target_link_libraries(tst_mojibake PRIVATE wscore Qt6::Test)
# No mojibake: text files are UTF-8, PowerShell scripts with Chinese carry a
# BOM, and only listed sources meet the ANSI / OEM code page.
qt_add_executable(tst_encoding tst_encoding.cpp)
target_compile_definitions(tst_encoding PRIVATE WS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(tst_encoding PRIVATE Qt6::Core Qt6::Test)
# Exercise the same embedded catalogs as the application and plugin processes.
qt_add_executable(tst_uilanguage tst_uilanguage.cpp)
target_compile_definitions(tst_uilanguage PRIVATE WS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(tst_uilanguage PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_uilanguage PRIVATE winshun_options Qt6::Core Qt6::Test)
foreach(catalog IN ITEMS app/i18n/winshun capture-plugin/i18n/capture devtools-plugin/i18n/devtools
        gestures-plugin/editor/i18n/gestures modelview-plugin/i18n/models ocr-search-plugin/i18n/ocr-search)
    get_filename_component(name "${catalog}" NAME)
    winshun_translations(tst_uilanguage "test_${name}" "../src/${catalog}")
endforeach()

# No QML-written type in a QML function's signature: an argument typed so is
# null once a second engine (the settings window's) has loaded that type.
qt_add_executable(tst_qmlsignatures tst_qmlsignatures.cpp)
target_compile_definitions(tst_qmlsignatures PRIVATE WS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(tst_qmlsignatures PRIVATE Qt6::Core Qt6::Test)
foreach(test IN ITEMS tst_queryhistory tst_trayprograms tst_pluginreadme tst_mojibake tst_encoding tst_uilanguage tst_qmlsignatures)
    set_target_properties(${test} PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
    add_test(NAME ${test} COMMAND ${test} -o -,txt)
    set_tests_properties(${test} PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()

# The pages that stay in memory while Win顺 sits idle (GitHub #280): the
# ranges' arithmetic, and Windows taking just those pages out, on this
# process's own memory.
qt_add_executable(tst_hotpages tst_hotpages.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/HotPages.cpp)
target_include_directories(tst_hotpages PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_hotpages PRIVATE winshun_options Qt6::Test psapi)
set_target_properties(tst_hotpages PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_hotpages COMMAND tst_hotpages -o -,txt)
set_tests_properties(tst_hotpages PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_idletrim tst_idletrim.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/HotPages.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/IdleTrim.cpp
    ${PROJECT_SOURCE_DIR}/src/app/TriggerJournal.cpp)
target_include_directories(tst_idletrim PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_idletrim PRIVATE wscore winshun_options Qt6::Gui Qt6::Test psapi user32)
set_target_properties(tst_idletrim PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_idletrim COMMAND tst_idletrim -o -,txt)
set_tests_properties(tst_idletrim PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_paster tst_paster.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/Paster.cpp)
target_include_directories(tst_paster PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_paster PRIVATE winshun_options Qt6::Test user32 comctl32)
set_target_properties(tst_paster PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_paster COMMAND tst_paster -o -,txt)
set_tests_properties(tst_paster PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The paste the index service presses in an administrator's window (GitHub
# #277): the keys, and the request (its live part needs the elevated harness).
qt_add_executable(tst_servicepaste tst_servicepaste.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/ServicePaste.cpp)
target_include_directories(tst_servicepaste PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_servicepaste PRIVATE wscore Qt6::Test user32)
set_target_properties(tst_servicepaste PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_servicepaste COMMAND tst_servicepaste)
set_tests_properties(tst_servicepaste PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The request that takes an administrator's file dialog to a folder (GitHub
# #104, #143): with no service; its live part needs the elevated harness.
qt_add_executable(tst_servicedialognav tst_servicedialognav.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/ServiceDialogNav.cpp)
target_include_directories(tst_servicedialognav PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_servicedialognav PRIVATE wscore Qt6::Test user32)
set_target_properties(tst_servicedialognav PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_servicedialognav COMMAND tst_servicedialognav)
set_tests_properties(tst_servicedialognav PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_pluginhotkeys tst_pluginhotkeys.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/PluginHotkeys.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/PlainHotkeys.cpp)
target_include_directories(tst_pluginhotkeys PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_pluginhotkeys PRIVATE winshun_options Qt6::Test user32)
set_target_properties(tst_pluginhotkeys PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_pluginhotkeys COMMAND tst_pluginhotkeys -o -,txt)
set_tests_properties(tst_pluginhotkeys PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The OCR worker stub loads Qt, its plugins and QML imports, ONNX Runtime and
# the models from Win顺's folder alone (no PATH: ocr-search-plugin/stub), so
# the tests that start it get a deployed Win顺 folder, not the build folder
# (which has no Qt: the process could not start).
set(ocr_app_dir "${CMAKE_CURRENT_BINARY_DIR}/ocr-app")
set(ocr_app_stamp "${ocr_app_dir}/deployed.stamp")
add_custom_command(OUTPUT "${ocr_app_stamp}"
    COMMAND Qt6::windeployqt --dir "${ocr_app_dir}" --qmldir "${PROJECT_SOURCE_DIR}/src" --no-translations
        --no-compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw
        --skip-plugin-types qmltooling,generic,networkinformation,tls,iconengines
        --exclude-plugins qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql
        $<IF:$<CONFIG:Debug>,--debug,--release> "$<TARGET_FILE:WinShunOcrSearchApp>"
    # WinShun.exe: the plugin window takes its icon from it.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinShun>" "${ORT_DIR}/lib/onnxruntime.dll"
        "$<TARGET_FILE:pdfium>" "${ocr_app_dir}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${ocr_app_dir}/ocr"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OCR_MODEL_FILES} "${ocr_app_dir}/ocr"
    COMMAND ${CMAKE_COMMAND} -E touch "${ocr_app_stamp}"
    DEPENDS WinShunOcrSearchApp WinShun ${OCR_MODEL_FILES}
    COMMENT "Deploying a Win顺 folder for the OCR worker tests into ${ocr_app_dir}"
    VERBATIM)
add_custom_target(tst_ocrsearch_app DEPENDS "${ocr_app_stamp}")

# winshun.devtools: the JSON reader and writer, the window's tree and tool
# (compiled in: in the plugin they are its QML module's types), the search
# box's rows, and that Win顺 takes its manifest.
qt_add_executable(tst_devtools tst_devtools.cpp
    ${PROJECT_SOURCE_DIR}/src/devtools-plugin/JsonTree.cpp ${PROJECT_SOURCE_DIR}/src/devtools-plugin/JsonTool.cpp)
target_link_libraries(tst_devtools PRIVATE wsdevtools wsplugin Qt6::Gui Qt6::QmlIntegration Qt6::Test)
target_compile_definitions(tst_devtools PRIVATE WINSHUN_DEVTOOLS_MANIFEST="${DEVTOOLS_PLUGIN_MANIFEST}")
set_target_properties(tst_devtools PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_devtools COMMAND tst_devtools -o -,txt)
set_tests_properties(tst_devtools PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.models: the FBX loader (variants of a cube fixture), the camera,
# what the renderer draws, the tabs, the .fbx switch -- and the built window
# itself, started from a deployed Qt folder as it would be from Win顺's.
set(models_app_dir "${CMAKE_CURRENT_BINARY_DIR}/models-app")
add_custom_command(OUTPUT "${models_app_dir}/deployed.stamp"
    COMMAND Qt6::windeployqt --dir "${models_app_dir}" --qmldir "${PROJECT_SOURCE_DIR}/src/modelview-plugin/qml"
        --qmldir "${PROJECT_SOURCE_DIR}/src/app/qml" # the shared controls and 界面风格
        --no-translations --no-compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw
        --skip-plugin-types qmltooling,generic,networkinformation,tls,iconengines,sqldrivers
        $<IF:$<CONFIG:Debug>,--debug,--release> "$<TARGET_FILE:WinShunModelsApp>"
    COMMAND ${CMAKE_COMMAND} -E touch "${models_app_dir}/deployed.stamp"
    DEPENDS WinShunModelsApp "${PROJECT_SOURCE_DIR}/src/modelview-plugin/qml/ModelWindow.qml"
    COMMENT "Deploying Qt for the model preview's window test into ${models_app_dir}"
    VERBATIM)
add_custom_target(tst_modelview_app DEPENDS "${models_app_dir}/deployed.stamp")
qt_add_executable(tst_modelview tst_modelview.cpp
    ${PROJECT_SOURCE_DIR}/src/modelview-plugin/ModelTool.cpp ${PROJECT_SOURCE_DIR}/src/modelview-plugin/ModelTool.h)
target_link_libraries(tst_modelview PRIVATE wsmodelview wsplugin Qt6::QmlIntegration Qt6::Test advapi32)
add_dependencies(tst_modelview tst_modelview_app WinShunModels)
target_compile_definitions(tst_modelview PRIVATE
    WS_MODELVIEW_FIXTURE="${PROJECT_SOURCE_DIR}/src/modelview-plugin/tests/data/cube.fbx"
    WS_MODELS_EXE="$<TARGET_FILE:WinShunModels>" WS_MODELS_APP_DIR="${models_app_dir}"
    WS_MODELS_MANIFEST="${MODELS_PLUGIN_MANIFEST}")
set_target_properties(tst_modelview PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_modelview COMMAND tst_modelview -o -,txt)
set_tests_properties(tst_modelview PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_ocrsearch tst_ocrsearch.cpp)
target_link_libraries(tst_ocrsearch PRIVATE wsocrsearch wsplugin miniz Qt6::Test)
target_compile_definitions(tst_ocrsearch PRIVATE WINSHUN_OCR_MANIFEST="${OCR_PLUGIN_MANIFEST}"
    WINSHUN_OCR_APP_DIR="${ocr_app_dir}" WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_dependencies(tst_ocrsearch WinShunOcrSearch WinShunOcrSearchApp WinShunPluginHost tst_ocrsearch_app)
set_target_properties(tst_ocrsearch PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_ocrsearch COMMAND tst_ocrsearch -o -,txt)
set_tests_properties(tst_ocrsearch PROPERTIES TIMEOUT 180
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_contentdetails tst_contentdetails.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ContentReportPrint.cpp)
target_include_directories(tst_contentdetails PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_contentdetails PRIVATE wscore Qt6::Test miniz comdlg32 gdi32 ole32)
set_target_properties(tst_contentdetails PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_contentdetails COMMAND tst_contentdetails -o -,txt)
set_tests_properties(tst_contentdetails PROPERTIES TIMEOUT 90
    ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_contentpane COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/content-pane" --content-pane --renderer d3d11)
set_tests_properties(tst_contentpane PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# 内容 for real files in the real window: kinds of file (#447), and where a
# match is (第 1 行) on the current row beside its buttons.
add_test(NAME tst_contentkinds COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/content-kinds" --content-kinds --renderer d3d11)
set_tests_properties(tst_contentkinds PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The file types and the quick filters: the editor's checks, the rows in the real window.
add_test(NAME tst_settingsfilters COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-filters" --file-types)
# The window at its narrowest: a filter's prefix and sort on a line of their own (#392).
add_test(NAME tst_settingsfilters_compact COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-filters-compact" --file-types --compact)
set_tests_properties(tst_settingsfilters tst_settingsfilters_compact PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_appvisibility COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/app-visibility" --app-visibility --renderer d3d11)
set_tests_properties(tst_appvisibility PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_settingsindexservice COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-index-service" --service-blocked --renderer d3d11)
add_test(NAME tst_settingsindexservice_scaled COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-index-service-scaled" --service-blocked
    --renderer d3d11 --scale 1.75 --dark --english --compact)
set_tests_properties(tst_settingsindexservice tst_settingsindexservice_scaled PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_favoriteslocations COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/favorite-system-locations" --favorite-system-locations --renderer d3d11)
add_test(NAME tst_favoriteslocations_scaled COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/favorite-system-locations-scaled" --favorite-system-locations
    --renderer d3d11 --scale 1.75 --dark --english)
set_tests_properties(tst_favoriteslocations tst_favoriteslocations_scaled PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# A favorite's own shortcut that works anywhere (#619): recorded in its form
# as a hand presses it and in force at once, another favorite's same keys
# refused, why it does not work shown in red, Backspace takes it away.
add_test(NAME tst_favoritehotkey COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/favorite-hotkey" --favorite-hotkey --renderer d3d11)
set_tests_properties(tst_favoritehotkey PROPERTIES RUN_SERIAL TRUE TIMEOUT 420
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_favoriteappspicker COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/favorite-apps-picker" --favorite-apps-picker --renderer d3d11)
add_test(NAME tst_favoriteappspicker_scaled COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/favorite-apps-picker-scaled" --favorite-apps-picker
    --renderer d3d11 --scale 1.75 --dark --english)
set_tests_properties(tst_favoriteappspicker tst_favoriteappspicker_scaled PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_searchfavoritesmenu COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/search-favorites-menu" --search-favorites-menu --renderer d3d11)
add_test(NAME tst_searchfavoritesmenu_scaled COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/search-favorites-menu-scaled" --search-favorites-menu
    --renderer d3d11 --scale 1.75 --dark --english)
set_tests_properties(tst_searchfavoritesmenu tst_searchfavoritesmenu_scaled PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# #111: the settings window keeps its Screen attached objects few; each one is
# work on every move to another monitor (docs/pitfalls.md).
add_test(NAME tst_settingsscreen COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-screen" --screen-objects)
set_tests_properties(tst_settingsscreen PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# #163: the settings page header stays; rows reached by search, scrolling or Tab land below it.
add_test(NAME tst_settingsscroll COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-scroll" --page-scroll)
set_tests_properties(tst_settingsscroll PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# #230: a plugin's 管理员 确认 that fails says why on its card, with 再试一次 there.
add_test(NAME tst_pluginconfirm COMMAND $<TARGET_FILE:WinShun>
    --preview-plugins "${CMAKE_CURRENT_BINARY_DIR}/plugin-confirm.png" --elevated --confirm)
set_tests_properties(tst_pluginconfirm PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# #248: an entry of the plugin library offers 主页 beside its name where the
# list gives an address of the web, and not where it gives none or something
# else (a file, a program); its tip would name where it leads; it is faint
# until the pointer is on it. The pointer is put over one, never pressed.
add_test(NAME tst_pluginhomepage COMMAND $<TARGET_FILE:WinShun>
    --preview-plugins "${CMAKE_CURRENT_BINARY_DIR}/plugin-homepage.png" --homepage-check --scale 1.5)
set_tests_properties(tst_pluginhomepage PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# A command's keywords typed in its card (GitHub #282): several words, a
# quote refused with the reason under the box, the plugin's own typed again,
# none, and 默认, each followed to the INI and to the catalog's index.
# Then the command's own shortcut (GitHub #466): recorded, refused with the
# reason under the row, cleared; the INI and where the recorder stands.
add_test(NAME tst_pluginkeywords COMMAND $<TARGET_FILE:WinShun>
    --preview-plugins "${CMAKE_CURRENT_BINARY_DIR}/plugin-keywords.png" --keyword-check --scale 1.5)
set_tests_properties(tst_pluginkeywords PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# Numbers with a range (GitHub #359): a card's sliders moved by keys (the
# focus kept, a held key saved once) and by the pointer, their boxes typed
# into, a value the plugin sends, a box with a minimum only; the tracks and
# boxes lined up; each time the box, the slider, the INI and the plugin.
# Also a row for one choice (showWhen): there with it, gone with another.
add_test(NAME tst_pluginsliders COMMAND $<TARGET_FILE:WinShun>
    --preview-plugins "${CMAKE_CURRENT_BINARY_DIR}/plugin-sliders.png" --slider-check --scale 1.5)
set_tests_properties(tst_pluginsliders PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# A plugin's page says all it has to say (PR #693): its description, a
# command's name, a setting's title and the running plugin's own line, none of
# them cut; its tile may cut them short.
add_test(NAME tst_plugintexts COMMAND $<TARGET_FILE:WinShun>
    --preview-plugins "${CMAKE_CURRENT_BINARY_DIR}/plugin-texts.png" --text-check --scale 1.5)
set_tests_properties(tst_plugintexts PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Combo menus share the theme frame, corner setting, inner padding and control gap.
foreach(combo_style IN ITEMS fluent brand tactile liquid)
    foreach(combo_corners IN ITEMS round square)
        set(combo_test "tst_combopopup_${combo_style}_${combo_corners}")
        add_test(NAME ${combo_test} COMMAND $<TARGET_FILE:WinShun>
            --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/${combo_test}" --combo-popup
            --style ${combo_style} --corners ${combo_corners} --dark --scale 1.5 --renderer d3d11)
        set_tests_properties(${combo_test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endforeach()
endforeach()

# #235: the fourth style is reachable, saved and keyboard-operable in the
# actual settings view. Controls also run against the production launcher.
foreach(liquid_mode IN ITEMS light dark square)
    set(liquid_args --style liquid --renderer d3d11)
    if(NOT liquid_mode STREQUAL "light")
        list(APPEND liquid_args --dark --scale 1.5)
    endif()
    if(liquid_mode STREQUAL "square")
        list(APPEND liquid_args --corners square)
    endif()
    add_test(NAME tst_liquid_buttons_${liquid_mode} COMMAND $<TARGET_FILE:WinShun>
        --preview-results "${CMAKE_CURRENT_BINARY_DIR}/liquid-buttons-${liquid_mode}" --style-buttons ${liquid_args})
    add_test(NAME tst_liquid_picker_${liquid_mode} COMMAND $<TARGET_FILE:WinShun>
        --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/liquid-picker-${liquid_mode}" --style-picker ${liquid_args})
    set_tests_properties(tst_liquid_buttons_${liquid_mode} tst_liquid_picker_${liquid_mode} PROPERTIES
        RUN_SERIAL TRUE TIMEOUT 90
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()

foreach(glass_mode IN ITEMS light dark_english)
    set(glass_args --style liquid --renderer d3d11)
    if(glass_mode STREQUAL "dark_english")
        list(APPEND glass_args --dark --english --scale 1.5)
    endif()
    add_test(NAME tst_glass_controls_${glass_mode} COMMAND $<TARGET_FILE:WinShun>
        --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/glass-controls-${glass_mode}" --glass-controls ${glass_args})
    set_tests_properties(tst_glass_controls_${glass_mode} PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")
endforeach()

# The screenshot hotkey row and its 按键一览 entry follow the capture plugin's state.
add_test(NAME tst_settingscapturehotkey COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-capture-hotkey" --capture-hotkey --scale 1.5)
set_tests_properties(tst_settingscapturehotkey PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_settingsclipboardscreenshots COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-clipboard-screenshots" --clipboard-screenshots --scale 1.5)
set_tests_properties(tst_settingsclipboardscreenshots PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# 功能一览: its rows with the screenshot plugin there and not, and what each 试一下 asks App to try.
add_test(NAME tst_settingsguide COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-guide" --guide-page --scale 1.5)
set_tests_properties(tst_settingsguide PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The settings window is kept briefly once made: closed, it hides and comes back
# as new (first page, no search, no dialogs, no recording, nothing running while
# hidden), and after the idle unload timer its window and dedicated QML engine
# are torn down cleanly; the ways in from elsewhere still land; the real App,
# isolated (--probe-runtime), shown without activation.
add_test(NAME tst_settingsreopen COMMAND $<TARGET_FILE:WinShun>
    --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/settings-reopen" --settings-reopen-check --settle-ms 1500
    --renderer d3d11)
set_tests_properties(tst_settingsreopen PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# What the settings window leaves behind once it was closed a while (GitHub
# #500): every page made, closed, then its window, dedicated QML engine, what it
# draws with and the heap's freed blocks have gone back. No more than 120 MB
# over an App that never opened it (242 MB originally, ~110 MB with shared
# engine, ~72 MB now), none of the card's memory, and opened again it draws what
# it drew. The real App, isolated, shown without activation.
add_test(NAME tst_settingsmemory COMMAND $<TARGET_FILE:WinShun>
    --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/settings-memory" --settings-memory-check --settings-memory-left 120
    --settle-ms 1500 --renderer d3d11)
set_tests_properties(tst_settingsmemory PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# ws plugin (GitHub #251), end to end: the real ws.exe against the real App,
# isolated (--probe-runtime) and on a pipe of the probe's own, through the
# server, PluginCommands and the 插件 page's dialogs.
add_test(NAME tst_wsplugin COMMAND $<TARGET_FILE:WinShun>
    --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/ws-plugin" --ws-plugin-check $<TARGET_FILE:ws>)
set_tests_properties(tst_wsplugin PROPERTIES RUN_SERIAL TRUE TIMEOUT 180
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The 插件 page's 更新 and 卸载 answered while the plugin's program takes its
# time to leave (GitHub #715): the real App, isolated, its window cloaked.
add_test(NAME tst_pluginexit COMMAND $<TARGET_FILE:WinShun>
    --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/plugin-exit" --plugin-exit-check $<TARGET_FILE:plugin_fake>)
set_tests_properties(tst_pluginexit PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The settings pages are made when needed: opening makes the page on show only
# (and does not eagerly fill other pages in the background), each way in from
# elsewhere makes its own, and a word typed builds all of them (results in page
# order, as many as before).
add_test(NAME tst_settingslazy COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-lazy" --lazy-pages)
set_tests_properties(tst_settingslazy PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# The settings search box: each word (Preview.cpp checkSettingsSearch) finds a
# row, and Enter lands on its page and tab, in Chinese and in English.
add_test(NAME tst_settingssearch COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-search" --search-probes)
add_test(NAME tst_settingssearch_english COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-search-english" --search-probes --english)
add_test(NAME tst_settingssearch_russian COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/settings-search-russian" --search-probes --russian --language-only)
set_tests_properties(tst_settingssearch tst_settingssearch_english tst_settingssearch_russian PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# The same probe as tst_settingsreopen, first opened on the 剪贴板 page (as
# App::showClipboardSettings opens it): that page alone made for the first frame.
add_test(NAME tst_settingsopenlink COMMAND $<TARGET_FILE:WinShun>
    --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/settings-open-link" --settings-reopen-check --settle-ms 1500
    --renderer d3d11 --settings-first-open clipboard --settings-opens 1)
set_tests_properties(tst_settingsopenlink PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The search panel left filling the screen (F11) fills it again however it is
# opened next, and one F11 puts it back at its own size (GitHub #560); the
# real App, isolated (--probe-runtime), its panel shown for real.
add_test(NAME tst_panelfill COMMAND $<TARGET_FILE:WinShun>
    --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/panel-fill" --panel-fill-check --renderer d3d11)
set_tests_properties(tst_panelfill PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Clipboard sizing uses the production QML/native frame with temporary history.
add_test(NAME tst_clipboardsizing COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/clipboard-sizing" --clipboard-sizing --renderer d3d11)
set_tests_properties(tst_clipboardsizing PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# #324: one copied file in the preview beside the list, as the search's preview.
add_test(NAME tst_clipboardfile COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/clipboard-file" --clipboard-file --renderer d3d11)
set_tests_properties(tst_clipboardfile PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# #539: the clipboard's hotkey held, a number key or a click picks a row and
# letting go pastes it (Ctrl+click several); unheld, Ctrl+2 pastes at once.
add_test(NAME tst_clipboardholdpick COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/clipboard-hold-pick" --clipboard-hold-pick --renderer d3d11)
set_tests_properties(tst_clipboardholdpick PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# A pinned clipboard (Ctrl+T, 打开时钉住) closes on Esc; its hotkey again only
# gives the keys back.
add_test(NAME tst_clipboardpinnedesc COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/clipboard-pinned-esc" --clipboard-pinned-esc --renderer d3d11)
set_tests_properties(tst_clipboardpinnedesc PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# The clipboard's 清空 key: what is in no group goes, 固定 and the groups stay,
# Ctrl+Z brings it back.
add_test(NAME tst_clipboardclear COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/clipboard-clear" --clipboard-clear --renderer d3d11)
set_tests_properties(tst_clipboardclear PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# Screen readers: clipboard and launcher rows carry a name, a folder or source,
# and a press action; the row the keyboard comes to is said aloud.
add_test(NAME tst_listrownames COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/list-row-names" --list-row-names --renderer d3d11)
set_tests_properties(tst_listrownames PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# #414: a copied picture large beside the window; its words folded until asked for.
add_test(NAME tst_clipboardpictureview COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/clipboard-picture-view" --clipboard-picture-view --renderer d3d11)
set_tests_properties(tst_clipboardpictureview PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# #111: the clipboard rows have no Screen attached objects of their own; a
# resize that frees rows then never walks the screen's connections per row.
add_test(NAME tst_clipboardscreen COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/clipboard-screen" --clipboard-scroll --screen-objects --clips 200)
set_tests_properties(tst_clipboardscreen PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_querysyntax tst_querysyntax.cpp)
target_link_libraries(tst_querysyntax PRIVATE wscore Qt6::Test)
set_target_properties(tst_querysyntax PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_querysyntax COMMAND tst_querysyntax)
set_tests_properties(tst_querysyntax PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_fuzzymatch tst_fuzzymatch.cpp)
target_link_libraries(tst_fuzzymatch PRIVATE wscore Qt6::Test)
set_target_properties(tst_fuzzymatch PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_fuzzymatch COMMAND tst_fuzzymatch)
set_tests_properties(tst_fuzzymatch PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_syntax tst_syntax.cpp)
target_link_libraries(tst_syntax PRIVATE wscore Qt6::Test)
set_target_properties(tst_syntax PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_syntax COMMAND tst_syntax)
set_tests_properties(tst_syntax PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_panelcolumns tst_panelcolumns.cpp ${PROJECT_SOURCE_DIR}/src/app/PanelColumns.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp)
target_include_directories(tst_panelcolumns PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_panelcolumns PRIVATE wscore Qt6::Qml Qt6::Test)
set_target_properties(tst_panelcolumns PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_panelcolumns COMMAND tst_panelcolumns)
set_tests_properties(tst_panelcolumns PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_opusfocus tst_opusfocus.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/FolderViewHit.cpp)
target_include_directories(tst_opusfocus PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_opusfocus PRIVATE winshun_options Qt6::Test oleacc oleaut32 ole32 user32)
set_target_properties(tst_opusfocus PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_opusfocus COMMAND tst_opusfocus)
set_tests_properties(tst_opusfocus PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_explorerview tst_explorerview.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/FolderViewHit.cpp)
target_include_directories(tst_explorerview PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_explorerview PRIVATE winshun_options Qt6::Test oleacc oleaut32 ole32 user32)
set_target_properties(tst_explorerview PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_explorerview COMMAND tst_explorerview)
set_tests_properties(tst_explorerview PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_previewplacement tst_previewplacement.cpp)
add_test(NAME tst_previewinteractions COMMAND WinShun --preview-results
    "${CMAKE_CURRENT_BINARY_DIR}/preview-interactions" --preview-interactions)
add_test(NAME tst_previewinteractions_scaled COMMAND WinShun --preview-results
    "${CMAKE_CURRENT_BINARY_DIR}/preview-interactions-scaled" --preview-interactions --scale 1.5 --english)
set_tests_properties(tst_previewinteractions tst_previewinteractions_scaled PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# The preview of archives in its window (GitHub #739): the tree of a zip, a
# folder opening and closing on a click, the notes (cut short, a password, rows
# left out), the facts of one that cannot be listed; narrow, 1.5 times, in English.
add_test(NAME tst_archivepreviewwindow COMMAND WinShun --preview-results
    "${CMAKE_CURRENT_BINARY_DIR}/archive-preview" --archive-preview --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/archives")
add_test(NAME tst_archivepreviewwindow_scaled COMMAND WinShun --preview-results
    "${CMAKE_CURRENT_BINARY_DIR}/archive-preview-scaled" --archive-preview --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/archives"
    --scale 1.5 --english --narrow)
set_tests_properties(tst_archivepreviewwindow tst_archivepreviewwindow_scaled PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE
    ENVIRONMENT "QT_FONT_DPI=96"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
target_include_directories(tst_previewplacement PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_previewplacement PRIVATE Qt6::Core Qt6::Test)
set_target_properties(tst_previewplacement PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_previewplacement COMMAND tst_previewplacement -o -,txt)
set_tests_properties(tst_previewplacement PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# A Markdown file's preview (GitHub #691): no picture from the internet, the
# document styled, a table's lines even as a TextEdit draws them (GitHub #732:
# Direct3D, on the real platform, the window off the screen).
qt_add_executable(tst_markdownpreview tst_markdownpreview.cpp ${PROJECT_SOURCE_DIR}/src/app/MarkdownPreview.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ReadingStyle.cpp ${PROJECT_SOURCE_DIR}/src/app/ReadingStyle.h)
target_include_directories(tst_markdownpreview PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_markdownpreview PRIVATE winshun_options Qt6::Quick Qt6::Test)
set_target_properties(tst_markdownpreview PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_markdownpreview COMMAND tst_markdownpreview -o -,txt)
set_tests_properties(tst_markdownpreview PROPERTIES ENVIRONMENT "QSG_RHI_BACKEND=d3d11;QT_QUICK_BACKEND="
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

# The preview's name for a kind of file, a type left behind by a removed
# program among them (types of the test's own under HKCU, taken out again).
qt_add_executable(tst_filetypename tst_filetypename.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FileTypeName.cpp)
target_include_directories(tst_filetypename PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_filetypename PRIVATE winshun_options Qt6::Core Qt6::Test advapi32 ole32 shell32)
set_target_properties(tst_filetypename PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_filetypename COMMAND tst_filetypename -o -,txt)
set_tests_properties(tst_filetypename PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# A preview handler whose program has gone (Word closed behind Win顺's back) is
# started again: a handler of the test's own, served by a second process.
qt_add_executable(tst_previewhost tst_previewhost.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/PreviewHost.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/PreviewHost.h
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_previewhost PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_previewhost PRIVATE winshun_options Qt6::Gui Qt6::Test comctl32 gdi32 dwmapi ole32 shell32 shlwapi user32)
set_target_properties(tst_previewhost PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_previewhost COMMAND tst_previewhost -o -,txt)
set_tests_properties(tst_previewhost PROPERTIES TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_spacepreview tst_spacepreview.cpp) # 空格预览's keys (GitHub #637)
target_include_directories(tst_spacepreview PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_spacepreview PRIVATE Qt6::Core Qt6::Test)
set_target_properties(tst_spacepreview PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_spacepreview COMMAND tst_spacepreview -o -,txt)
set_tests_properties(tst_spacepreview PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_pinnedstacking tst_pinnedstacking.cpp)
target_include_directories(tst_pinnedstacking PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_pinnedstacking PRIVATE Qt6::Core Qt6::Test)
set_target_properties(tst_pinnedstacking PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_pinnedstacking COMMAND tst_pinnedstacking -o -,txt)
set_tests_properties(tst_pinnedstacking PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_launchernavigation tst_launchernavigation.cpp)
target_include_directories(tst_launchernavigation PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_launchernavigation PRIVATE wscore Qt6::Test)
set_target_properties(tst_launchernavigation PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_launchernavigation COMMAND tst_launchernavigation)
set_tests_properties(tst_launchernavigation PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

add_test(NAME tst_searchlogo COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/search-logo" --search-logo --renderer d3d11)
set_tests_properties(tst_searchlogo PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# GitHub #501: the search box's caret in every 界面风格, empty and after words,
# at 125 % (where 品牌色彩 and 轻拟物质感 lost it), and a click putting it there.
add_test(NAME tst_searchcaret COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/search-caret" --search-caret --scale 1.25 --renderer d3d11)
set_tests_properties(tst_searchcaret PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# GitHub #505: an app's name in Win顺 typed over its row (设置别名, F2), in the real search box.
add_test(NAME tst_appalias COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/app-alias" --app-alias --renderer d3d11)
set_tests_properties(tst_appalias PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 文件's type chips with how many of what is typed each lists: the tag, its room, switched off.
# More kinds than the strip has room for: cut-off chips take no click; a click
# on a chip is that kind alone, Ctrl+click one more or one less.
add_test(NAME tst_typestripscroll COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/type-strip-scroll" --type-strip-scroll --renderer d3d11)
set_tests_properties(tst_typestripscroll PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_typestripcounts COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/type-strip-counts" --type-strip-counts --renderer d3d11)
set_tests_properties(tst_typestripcounts PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

add_test(NAME tst_shortcutpanel COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/shortcut-panel" --shortcut-panel --renderer d3d11)
set_tests_properties(tst_shortcutpanel PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The program users get has no previews or probes, and says so: were the switch passed over, it would
# come up as a Win顺 of its own (src/app/NoProbes.cpp).
add_test(NAME build_shippedprogram COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target WinShunShipped)
set_tests_properties(build_shippedprogram PROPERTIES FIXTURES_SETUP shippedprogram RUN_SERIAL TRUE)
add_test(NAME tst_shippedprogram COMMAND $<TARGET_FILE:WinShunShipped>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/shipped" --profile "${CMAKE_CURRENT_BINARY_DIR}/shipped-profile")
set_tests_properties(tst_shippedprogram PROPERTIES FIXTURES_REQUIRED shippedprogram RUN_SERIAL TRUE TIMEOUT 30
    PASS_REGULAR_EXPRESSION "it has no previews or probes"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 打开即直达 (GitHub #494, #508): the clipboard, the launcher and the dialog bar
# on throwaway data, keys sent to their own fields; nothing pasted or opened.
add_test(NAME tst_letterjumpopen COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/letter-jump-open" --letter-jump-open --renderer d3d11)
set_tests_properties(tst_letterjumpopen PROPERTIES RUN_SERIAL TRUE TIMEOUT 60
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_letterjumpopen_settings COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/letter-jump-open-settings" --letter-jump-open-settings --renderer d3d11)
set_tests_properties(tst_letterjumpopen_settings PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Real QML windows, real name searches, temporary files, process-local input.
add_test(NAME tst_searchnavigation COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/search-navigation" --search-navigation --renderer d3d11)
set_tests_properties(tst_searchnavigation PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The launcher's controller on a temporary index: scopes and kinds of file,
# Tab into folders and back, what Enter does and says for a row typed in a
# folder's window (a terminal opens there, GitHub #430). Nothing is opened in
# the shell.
add_test(NAME tst_launcherfilters COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/launcher-filters" --file-type-folder --renderer d3d11)
set_tests_properties(tst_launcherfilters PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

add_test(NAME tst_foregroundmemory COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/foreground-memory" --foreground-memory --require-lazy-panel --renderer d3d11 --scale 1.5)
set_tests_properties(tst_foregroundmemory PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# The same, with the panel made ahead in the background, as the app does.
add_test(NAME tst_foregroundpreload COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/foreground-preload" --foreground-memory --require-lazy-panel --preload-panel --renderer d3d11 --scale 1.5)
set_tests_properties(tst_foregroundpreload PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# #153: production Main.qml/Launcher/SearchEngine over temporary OOXML/text
# files and content indexes, including the explicit continuation action.
add_test(NAME tst_searchworkload COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/search-workload" --search-workload --renderer d3d11)
set_tests_properties(tst_searchworkload PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Excluded-folder / skipped-file recovery hints, one-off walks, everythingCompat
# hidden reveals, and typed excluded paths in real Main.qml / Panel.qml / Launcher.
add_test(NAME tst_excludedrecovery COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/excluded-recovery" --excluded-recovery --renderer d3d11)
set_tests_properties(tst_excludedrecovery PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Nothing found, and one of this computer's own disks is not in the index
# (unchecked, no chosen folder on it, excluded whole): the empty state names
# it, walks it on request and says where to keep it (feedback 2026-11-30).
add_test(NAME tst_unindexeddrives COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/unindexed-drives" --unindexed-drives --renderer d3d11)
set_tests_properties(tst_unindexeddrives PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 自动刷新结果 (on as it comes): with the window open, files added or removed
# show in the list by themselves, the chosen row stays chosen, a click on a
# row that has just changed is held back, turned off the list is left as it
# was found, and a shut window is left alone.
add_test(NAME tst_liverefresh COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/live-refresh" --live-refresh --renderer d3d11)
set_tests_properties(tst_liverefresh PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# What it costs: a million files in the index and a busy writer, the setting
# off and on: searches made, CPU spent, the longest the window waited.
add_test(NAME tst_liverefreshstress COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/live-refresh-stress" --live-refresh-stress --renderer d3d11)
set_tests_properties(tst_liverefreshstress PROPERTIES RUN_SERIAL TRUE TIMEOUT 180
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# A plugin's function kept in the favorites is listed once, however often
# the window is closed and opened again (feedback 2026-11-30: one more
# 局域网传输 tile each time), with nothing typed and typed.
add_test(NAME tst_pluginfavoritereopen COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/plugin-favorite-reopen" --plugin-favorite-reopen --renderer d3d11)
set_tests_properties(tst_pluginfavoritereopen PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Web pages in the favorites (添加网址): an address typed kept from its row's
# menu and named by its page, a site's row listed once, its favorite; then
# the settings page, its form and dropped links. Titles are stand-ins; the
# sites' icons are the real ones.
add_test(NAME tst_webfavorite COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/web-favorite" --web-favorite --renderer d3d11)
add_test(NAME tst_webfavorites_page COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/web-favorites-page" --web-favorites --renderer d3d11)
set_tests_properties(tst_webfavorite tst_webfavorites_page PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 设置全局快捷键 from a result's row (GitHub #678): recorded over the row in
# the search window, kept as a favorite, refused keys change nothing.
add_test(NAME tst_rowhotkey COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/row-hotkey" --row-hotkey --renderer d3d11)
set_tests_properties(tst_rowhotkey PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The keys for a row (Ctrl+Enter, F2, Ctrl+O; Delete in the clipboard) go to
# the row under the pointer when the mouse moved there after the keyboard
# last did; arrows, typing, a tremor and picked rows keep the keyboard's. The
# search window, its panel and tiles, the clipboard and the dialog bar, with
# a stand-in pointer (the real mouse never moves) and an isolated history.
add_test(NAME tst_pointerrowkeys COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/pointer-row-keys" --pointer-row-keys --renderer d3d11)
set_tests_properties(tst_pointerrowkeys PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# First-run gating and draft/commit behavior in the real App and QML, with
# temporary profiles and process-local HKCU redirection. No clipboard writes.
foreach(case IN ITEMS fresh later apply legacy)
    add_test(NAME tst_onboarding_${case} COMMAND $<TARGET_FILE:WinShun>
        --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/onboarding-${case}"
        --onboarding-probe ${case} --renderer d3d11)
    set_tests_properties(tst_onboarding_${case} PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()

qt_add_executable(tst_notificationturns tst_notificationturns.cpp)
target_include_directories(tst_notificationturns PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform)
target_link_libraries(tst_notificationturns PRIVATE winshun_options Qt6::Test)
set_target_properties(tst_notificationturns PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_notificationturns COMMAND tst_notificationturns)
set_tests_properties(tst_notificationturns PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_admintaphint tst_admintaphint.cpp)
target_include_directories(tst_admintaphint PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_admintaphint PRIVATE winshun_options Qt6::Test)
set_target_properties(tst_admintaphint PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_admintaphint COMMAND tst_admintaphint)
set_tests_properties(tst_admintaphint PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# When a portable copy offers to update the index service it installed (GitHub #243).
qt_add_executable(tst_serviceupdate tst_serviceupdate.cpp)
target_include_directories(tst_serviceupdate PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_serviceupdate PRIVATE winshun_options Qt6::Test)
set_target_properties(tst_serviceupdate PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_serviceupdate COMMAND tst_serviceupdate)
set_tests_properties(tst_serviceupdate PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The same for file dialogs of such programs (GitHub #216).
qt_add_executable(tst_admindialoghint tst_admindialoghint.cpp)
target_include_directories(tst_admindialoghint PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_admindialoghint PRIVATE winshun_options Qt6::Test)
set_target_properties(tst_admindialoghint PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_admindialoghint COMMAND tst_admindialoghint)
set_tests_properties(tst_admindialoghint PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_wsl tst_wsl.cpp)
target_link_libraries(tst_wsl PRIVATE wscore Qt6::Test)
set_target_properties(tst_wsl PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_wsl COMMAND tst_wsl)
set_tests_properties(tst_wsl PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_displaygeometry tst_displaygeometry.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Placement.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SavedWindowSize.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SystemTheme.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Phosphor.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_displaygeometry PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_displaygeometry PRIVATE winshun_options Qt6::Gui Qt6::Qml Qt6::Test
    comctl32 dwmapi ole32 shell32 user32 advapi32)
set_target_properties(tst_displaygeometry PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_displaygeometry COMMAND tst_displaygeometry -o -,txt)
set_tests_properties(tst_displaygeometry PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

set(file_dialog_backend
    ${PROJECT_SOURCE_DIR}/src/app/platform/FileDialog.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/DialogRules.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/BlenderFileDialog.cpp)
qt_add_executable(tst_filedialog tst_filedialog.cpp ${file_dialog_backend})
target_include_directories(tst_filedialog PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_filedialog PRIVATE wscore Qt6::Test comctl32 ole32 oleaut32 uiautomationcore user32)
# Process identity is part of the CAD adapter's guard. This is a copy of our
# native protocol fixture, never AutoCAD; no Autodesk software is installed.
set(cad_dialog_fixture "$<TARGET_FILE_DIR:tst_filedialog>/cad-dialog-fixture/acad.exe")
add_custom_command(TARGET tst_filedialog POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:tst_filedialog>/cad-dialog-fixture"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tst_filedialog>" "${cad_dialog_fixture}")
add_test(NAME tst_filedialog COMMAND "${cad_dialog_fixture}" -o -,txt)
add_test(NAME tst_filedialog_other_program COMMAND tst_filedialog customRejectsOtherProgram -o -,txt)
set_tests_properties(tst_filedialog tst_filedialog_other_program PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The user's rules for file windows programs draw themselves (GitHub #272):
# a native stand-in on a thread of its own and a WPF one in PowerShell.
qt_add_executable(tst_dialogrules tst_dialogrules.cpp ${file_dialog_backend})
target_include_directories(tst_dialogrules PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_dialogrules PRIVATE wscore Qt6::Test ole32 oleaut32 uiautomationcore user32)
add_test(NAME tst_dialogrules COMMAND tst_dialogrules)
set_tests_properties(tst_dialogrules PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The Qt-free dialog-navigation classifier used by the #104 service helper,
# its folder-request check and command-line quoting.
qt_add_executable(tst_dialognav tst_dialognav.cpp)
target_include_directories(tst_dialognav PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_dialognav PRIVATE wscore Qt6::Test comctl32 ole32 oleaut32 shell32 user32)
add_test(NAME tst_dialognav COMMAND tst_dialognav)
# AutoCAD's own file window is taken only in acad.exe / acadlt.exe (GitHub
# #143): a copy of the test under that name, with the stand-in window. It
# contains nothing of AutoCAD.
set(cad_nav_fixture "$<TARGET_FILE_DIR:tst_dialognav>/cad-nav-fixture/acad.exe")
add_custom_command(TARGET tst_dialognav POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:tst_dialognav>/cad-nav-fixture"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tst_dialognav>" "${cad_nav_fixture}")
add_test(NAME tst_dialognav_cad COMMAND "${cad_nav_fixture}" cadByName cadLeftAlone)
set_tests_properties(tst_dialognav tst_dialognav_cad PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Windows that take a folder in a box of their own (core/PathBoxDialog):
# Bandizip's kind by what it is made of; 7-Zip's and WinRAR's only in those
# programs, so copies of the test under their names run those two cases. The
# copies contain nothing of either program.
qt_add_executable(tst_pathbox tst_pathbox.cpp)
target_include_directories(tst_pathbox PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_pathbox PRIVATE wscore Qt6::Test comctl32 user32)
set(pathbox_fixture_dir "$<TARGET_FILE_DIR:tst_pathbox>/pathbox-fixture")
add_custom_command(TARGET tst_pathbox POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${pathbox_fixture_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tst_pathbox>" "${pathbox_fixture_dir}/7zG.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tst_pathbox>" "${pathbox_fixture_dir}/WinRAR.exe")
add_test(NAME tst_pathbox COMMAND tst_pathbox)
add_test(NAME tst_pathbox_7zip COMMAND "${pathbox_fixture_dir}/7zG.exe" sevenZip sevenZipAddToArchive)
add_test(NAME tst_pathbox_winrar COMMAND "${pathbox_fixture_dir}/WinRAR.exe" winRar)
set_tests_properties(tst_pathbox tst_pathbox_7zip tst_pathbox_winrar PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Launch only a short-lived copy of this test, writing into QTemporaryDir.
qt_add_executable(tst_shelllaunch WIN32 tst_shelllaunch.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Shell.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ShellDialogs.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/DragOut.cpp
    ${file_dialog_backend}
    ${PROJECT_SOURCE_DIR}/src/app/platform/FileManagers.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FolderViewHit.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Integrity.cpp)
target_include_directories(tst_shelllaunch PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_shelllaunch PRIVATE wscore Qt6::Gui Qt6::Test
    ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd uiautomationcore userenv)
add_test(NAME tst_shelllaunch COMMAND tst_shelllaunch -o -,txt)
set_tests_properties(tst_shelllaunch PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Folder-menu commands use the production shell worker and temporary files.
qt_add_executable(tst_foldermenu tst_foldermenu.cpp
    ${PROJECT_SOURCE_DIR}/src/app/FolderMenu.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PointerAim.cpp ${PROJECT_SOURCE_DIR}/src/app/PointerAim.h
    ${PROJECT_SOURCE_DIR}/src/app/PieGeometry.cpp
    ${PROJECT_SOURCE_DIR}/src/app/WindowFrame.cpp
    ${PROJECT_SOURCE_DIR}/src/app/FileIconProvider.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ThumbnailProvider.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ThumbnailHost.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SiteIconImage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SvgIcon.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SystemTheme.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PhosphorGlyph.cpp
    ${PROJECT_SOURCE_DIR}/src/app/StyleHook.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Phosphor.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/SiteIcons.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp
    ${PROJECT_SOURCE_DIR}/src/app/RecentFolders.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ComWorker.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/KeyRouter.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Shell.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ShellDialogs.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/DragOut.cpp
    ${file_dialog_backend}
    ${PROJECT_SOURCE_DIR}/src/app/platform/FileManagers.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FolderViewHit.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Integrity.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Power.cpp) # the power commands a places row runs
target_include_directories(tst_foldermenu PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_foldermenu PRIVATE wscore wsplugin Qt6::Quick Qt6::Svg Qt6::Test
    ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd uiautomationcore userenv dwmapi comctl32 shcore gdi32 winhttp)
target_compile_definitions(tst_foldermenu PRIVATE WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
qt_add_resources(tst_foldermenu "menu_icons"
    PREFIX /fonts BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf"
          "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")
set_target_properties(tst_foldermenu PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_foldermenu COMMAND tst_foldermenu -o -,txt)
set_tests_properties(tst_foldermenu PROPERTIES
    RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The command line ws as the settings page sees it (src/app/CommandLine,
# McpClients): the PATH as text, where ws is, the user's PATH written in keys
# of the test's own, and Claude Code's Skill installed through a stand-in for
# ws.exe (fake_ws.cpp).
add_executable(fake_ws fake_ws.cpp)
set_target_properties(fake_ws PROPERTIES AUTOMOC OFF)
qt_add_executable(tst_commandline tst_commandline.cpp
    ${PROJECT_SOURCE_DIR}/src/app/CommandLine.cpp
    ${PROJECT_SOURCE_DIR}/src/app/McpClients.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Shell.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FileManagers.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FolderViewHit.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Integrity.cpp)
target_include_directories(tst_commandline PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_commandline PRIVATE wscore Qt6::Gui Qt6::Test
    ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd userenv)
target_compile_definitions(tst_commandline PRIVATE WINSHUN_FAKE_WS="$<TARGET_FILE:fake_ws>")
add_dependencies(tst_commandline fake_ws WinShunMcp)
set_target_properties(tst_commandline PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_commandline COMMAND tst_commandline)
set_tests_properties(tst_commandline PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_windowvisibility tst_windowvisibility.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_windowvisibility PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_windowvisibility PRIVATE winshun_options Qt6::Gui Qt6::Test comctl32 gdi32 dwmapi ole32 shell32 user32)
set_target_properties(tst_windowvisibility PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_windowvisibility COMMAND tst_windowvisibility)
set_tests_properties(tst_windowvisibility PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The launcher pinned as a window of its own (GitHub #418): real windows.
# Embeds app.rc (IDI_ICON1) so taskbar/frameless window icon wiring is tested
# against the real executable resource, just like WinShun.exe and plugin hosts.
# Text another program hands over in the wrong medium, read without Qt's
# crash (GitHub #513): a data object of the test's own, no system clipboard.
qt_add_executable(tst_clipboardtext tst_clipboardtext.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/ClipboardTextMime.cpp)
target_include_directories(tst_clipboardtext PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipboardtext PRIVATE winshun_options Qt6::Gui Qt6::Test ole32 shell32)
set_target_properties(tst_clipboardtext PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_clipboardtext COMMAND tst_clipboardtext -o -,txt)
set_tests_properties(tst_clipboardtext PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=windows"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_taskbarwindow tst_taskbarwindow.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp
    ${PROJECT_SOURCE_DIR}/resources/app.rc)
target_include_directories(tst_taskbarwindow PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_taskbarwindow PRIVATE winshun_options Qt6::Gui Qt6::Test comctl32 gdi32 dwmapi ole32 shell32 user32)
set_target_properties(tst_taskbarwindow PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_taskbarwindow COMMAND tst_taskbarwindow)
set_tests_properties(tst_taskbarwindow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=windows"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# A frameless window's dark mode after Qt's palette changes (GitHub #120): real windows.
qt_add_executable(tst_darkframe tst_darkframe.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_darkframe PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_darkframe PRIVATE winshun_options Qt6::Gui Qt6::Test comctl32 gdi32 dwmapi ole32 shell32 user32)
set_target_properties(tst_darkframe PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_darkframe COMMAND tst_darkframe)
set_tests_properties(tst_darkframe PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The real passive window lifecycle: render/GUI ordering, stale frames,
# native visibility, and native window identity across Qt close/hide.
qt_add_executable(tst_dialogbarvisibility tst_dialogbarvisibility.cpp
    ${PROJECT_SOURCE_DIR}/src/app/DialogBarVisibility.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_dialogbarvisibility PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_dialogbarvisibility PRIVATE winshun_options Qt6::Quick Qt6::Test comctl32 gdi32 dwmapi ole32 shell32 user32)
set_target_properties(tst_dialogbarvisibility PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
foreach(renderer IN ITEMS gpu software)
    add_test(NAME tst_dialogbarvisibility_${renderer} COMMAND tst_dialogbarvisibility -o -,txt)
    set_tests_properties(tst_dialogbarvisibility_${renderer} PROPERTIES
        RUN_SERIAL TRUE
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()
set_tests_properties(tst_dialogbarvisibility_gpu PROPERTIES ENVIRONMENT "QSG_RHI_BACKEND=d3d11;QT_QUICK_BACKEND=")
set_tests_properties(tst_dialogbarvisibility_software PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")

# Shared by the launcher and clipboard: only a current opening's fresh
# frame may reveal it, and a stale frame cannot cancel its fallback.
qt_add_executable(tst_framereveal tst_framereveal.cpp ${PROJECT_SOURCE_DIR}/src/app/FrameReveal.cpp)
target_include_directories(tst_framereveal PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_framereveal PRIVATE winshun_options Qt6::Quick Qt6::Test)
set_target_properties(tst_framereveal PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
foreach(renderer IN ITEMS gpu software)
    add_test(NAME tst_framereveal_${renderer} COMMAND tst_framereveal -o -,txt)
    set_tests_properties(tst_framereveal_${renderer} PROPERTIES
        RUN_SERIAL TRUE
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()
set_tests_properties(tst_framereveal_gpu PROPERTIES ENVIRONMENT "QSG_RHI_BACKEND=d3d11;QT_QUICK_BACKEND=")
set_tests_properties(tst_framereveal_software PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")

# Menus and tips: shown cloaked until their frame is drawn (never white while
# a first frame sets up the graphics), and drawn ahead unseen (prewarm).
qt_add_executable(tst_popupreveal tst_popupreveal.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PopupReveal.cpp
    ${PROJECT_SOURCE_DIR}/src/app/FrameReveal.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_popupreveal PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_popupreveal PRIVATE winshun_options wscore Qt6::Quick Qt6::Test comctl32 gdi32 dwmapi ole32 shell32 user32)
set_target_properties(tst_popupreveal PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
foreach(renderer IN ITEMS gpu software)
    add_test(NAME tst_popupreveal_${renderer} COMMAND tst_popupreveal -o -,txt)
    set_tests_properties(tst_popupreveal_${renderer} PROPERTIES
        RUN_SERIAL TRUE
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()
set_tests_properties(tst_popupreveal_gpu PROPERTIES ENVIRONMENT "QSG_RHI_BACKEND=d3d11;QT_QUICK_BACKEND=")
set_tests_properties(tst_popupreveal_software PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")

# A right-click on the top-left pixel of a window without an active focus
# item (our menus) crashed Qt Quick (QTBUG-146671): the guard drops only that event.
qt_add_executable(tst_contextmenuguard tst_contextmenuguard.cpp ${PROJECT_SOURCE_DIR}/src/app/ContextMenuGuard.cpp)
target_include_directories(tst_contextmenuguard PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_contextmenuguard PRIVATE winshun_options Qt6::Quick Qt6::Test)
set_target_properties(tst_contextmenuguard PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_contextmenuguard COMMAND tst_contextmenuguard -o -,txt)
set_tests_properties(tst_contextmenuguard PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

# Qt's record of a screen's scale, stale after a sleep (platform/ScreenScale):
# the comparison, and that Qt still has the window that is told to look again
# (its name is Qt's own: a new Qt that renames it fails here, not at a user's).
# On the real platform, with no scale set by hand.
qt_add_executable(tst_screenscale tst_screenscale.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/ScreenScale.cpp)
target_include_directories(tst_screenscale PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_screenscale PRIVATE winshun_options Qt6::Gui Qt6::Test shcore user32 gdi32)
set_target_properties(tst_screenscale PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_screenscale COMMAND tst_screenscale -o -,txt)
set_tests_properties(tst_screenscale PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

qt_add_executable(tst_scrollalignment tst_scrollalignment.cpp)
target_compile_definitions(tst_scrollalignment PRIVATE WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
target_link_libraries(tst_scrollalignment PRIVATE Qt6::Quick Qt6::Test Qt6::QuickTest)
set_target_properties(tst_scrollalignment PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE WIN32_EXECUTABLE FALSE)
foreach(scale IN ITEMS 1 1.25 1.5 1.75 2)
    add_test(NAME tst_scrollalignment_${scale} COMMAND tst_scrollalignment -o -,txt)
    set_tests_properties(tst_scrollalignment_${scale} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=${scale}"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")
endforeach()

qt_add_executable(tst_numberhints tst_numberhints.cpp ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/OpeningKeys.cpp)
target_include_directories(tst_numberhints PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_numberhints PRIVATE wscore Qt6::Quick Qt6::Test)
target_compile_definitions(tst_numberhints PRIVATE WINSHUN_TEST_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(tst_numberhints PROPERTIES WIN32_EXECUTABLE FALSE)
if(QT6_IS_SHARED_LIBS_BUILD)
    set_target_properties(tst_numberhints PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
endif()
add_test(NAME tst_numberhints COMMAND tst_numberhints)
set_tests_properties(tst_numberhints PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The settings AI may read and change (src/app/AiSettings): the catalog's
# validation, what is never writable, and every writable entry through a
# save and a load.
qt_add_executable(tst_aisettings tst_aisettings.cpp
    ${PROJECT_SOURCE_DIR}/src/app/AiSettings.cpp ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp)
target_include_directories(tst_aisettings PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_aisettings PRIVATE WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
target_link_libraries(tst_aisettings PRIVATE wscore Qt6::Gui Qt6::Test)
set_target_properties(tst_aisettings PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_aisettings COMMAND tst_aisettings)
set_tests_properties(tst_aisettings PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_recording tst_recording.cpp)
target_link_libraries(tst_recording PRIVATE wscapture Qt6::Test)
set_target_properties(tst_recording PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_recording COMMAND tst_recording)
set_tests_properties(tst_recording PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The keys and mouse buttons a recording shows (GitHub #98, src/capture/Keycaps):
# what is never shown, names, rows, counts, timing and size.
qt_add_executable(tst_keycaps tst_keycaps.cpp)
target_include_directories(tst_keycaps PRIVATE ${PROJECT_SOURCE_DIR}/src/core) # OwnInput.h
target_link_libraries(tst_keycaps PRIVATE wscapture Qt6::Test)
set_target_properties(tst_keycaps PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_keycaps COMMAND tst_keycaps)
set_tests_properties(tst_keycaps PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The pin window's text pick (GitHub #258): the pill that says what to do
# stays while the words are read, then fades off them. A real (Win32) pin
# window for a few seconds.
qt_add_executable(tst_pinwindow tst_pinwindow.cpp ${PROJECT_SOURCE_DIR}/src/capture/PinWindow.cpp) # built into the capture plugin, not wscapture
target_link_libraries(tst_pinwindow PRIVATE wscapture Qt6::Test dwmapi gdi32 imm32 shcore user32)
set_target_properties(tst_pinwindow PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_pinwindow COMMAND tst_pinwindow)
set_tests_properties(tst_pinwindow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Network shares, WSL and WebDAV: their files' contents (GitHub #114).
qt_add_executable(tst_remotecontent tst_remotecontent.cpp)
target_link_libraries(tst_remotecontent PRIVATE wscore Qt6::Test ws2_32)
set_target_properties(tst_remotecontent PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_remotecontent COMMAND tst_remotecontent)
set_tests_properties(tst_remotecontent PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_settings tst_settings.cpp ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp)
target_include_directories(tst_settings PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_settings PRIVATE WINSHUN_INSTALLER_SCRIPT="${PROJECT_SOURCE_DIR}/installer/WinShun.iss")
target_link_libraries(tst_settings PRIVATE wscore Qt6::Gui Qt6::Test)
set_target_properties(tst_settings PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_settings COMMAND tst_settings)
set_tests_properties(tst_settings PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

add_test(NAME tst_localcontentfolders_settings COMMAND tst_settings localContentFoldersPreference -o -,txt)
add_test(NAME tst_localcontentfolders_core COMMAND tst_core
    localContentFolders contentIntake contentAutoSearchReadsFreshText relocatedPersonalFoldersKeepPriority -o -,txt)
add_test(NAME tst_localcontentfolders_ui COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/local-content-folders" --content-folders --renderer d3d11)
add_test(NAME tst_localcontentfolders_ui_scaled COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/local-content-folders-scaled" --content-folders --renderer d3d11
    --scale 1.75 --dark --english)
set_tests_properties(tst_localcontentfolders_settings tst_localcontentfolders_core
    tst_localcontentfolders_ui tst_localcontentfolders_ui_scaled PROPERTIES TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
set_tests_properties(tst_localcontentfolders_ui tst_localcontentfolders_ui_scaled PROPERTIES RUN_SERIAL TRUE)

# The screenshot plugin's settings, capture.ini (src/capture-plugin/CaptureSettings).
qt_add_executable(tst_capturesettings tst_capturesettings.cpp
    ${PROJECT_SOURCE_DIR}/src/capture-plugin/CaptureSettings.cpp
    ${PROJECT_SOURCE_DIR}/src/capture-plugin/OcrBubbleWatch.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinGroups.cpp)
target_include_directories(tst_capturesettings PRIVATE ${PROJECT_SOURCE_DIR}/src/capture-plugin ${PROJECT_SOURCE_DIR}/src/capture ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_capturesettings PRIVATE winshun_options Qt6::Gui Qt6::Qml Qt6::Test user32)
set_target_properties(tst_capturesettings PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_capturesettings COMMAND tst_capturesettings)
set_tests_properties(tst_capturesettings PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# What the frozen picture shows as elements to pick (src/capture/PictureElements).
qt_add_executable(tst_pictureelements tst_pictureelements.cpp)
target_link_libraries(tst_pictureelements PRIVATE wscapture Qt6::Gui Qt6::Test)
set_target_properties(tst_pictureelements PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_pictureelements COMMAND tst_pictureelements)
set_tests_properties(tst_pictureelements PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The screen capture's geometry, HDR mapping and state machine (src/capture),
# without windows.
qt_add_executable(tst_capture tst_capture.cpp ${PROJECT_SOURCE_DIR}/src/capture/CaptureSession.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/AnnotationModel.cpp)
target_link_libraries(tst_capture PRIVATE wscapture Qt6::Qml Qt6::Test)
# Qt6::Qml only for QML_ELEMENT's macros: no QML imports to look for.
set_target_properties(tst_capture PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_capture COMMAND tst_capture)
set_tests_properties(tst_capture PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The Band-2 UIAccess capture surface protocol and plugin-side bridge.
qt_add_executable(tst_capturesurface tst_capturesurface.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/CaptureSurfaceBridge.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/CaptureSurfaceBridge.h)
target_include_directories(tst_capturesurface PRIVATE
    ${PROJECT_SOURCE_DIR}/src/capture ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_capturesurface PRIVATE winshun_options Qt6::Quick Qt6::Test user32 advapi32)
set_target_properties(tst_capturesurface PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_capturesurface COMMAND tst_capturesurface)
set_tests_properties(tst_capturesurface PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The live loupe and the picture area's native alpha cursor, without App or user data.
qt_add_executable(tst_captureui tst_captureui.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/CaptureImage.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/CapturePointer.cpp)
target_include_directories(tst_captureui PRIVATE ${PROJECT_SOURCE_DIR}/src/capture)
target_link_libraries(tst_captureui PRIVATE winshun_options Qt6::Quick Qt6::Test)
set_target_properties(tst_captureui PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
foreach(scale IN ITEMS 1 1.25 1.5 1.75 2)
    add_test(NAME tst_captureui_${scale} COMMAND tst_captureui -o -,txt)
    set_tests_properties(tst_captureui_${scale} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=${scale}"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    add_test(NAME tst_captureui_d3d11_${scale} COMMAND tst_captureui
        crosshairIsAlphaAndKeepsItsHotspot loupeKeepsExactPixelsAtTheScreenEdges loupeReusesItsTextureWhileMoving -o -,txt)
    set_tests_properties(tst_captureui_d3d11_${scale} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND=;QSG_RHI_BACKEND=d3d11;QSG_RENDER_LOOP=basic;QT_SCALE_FACTOR=1;QT_SCREEN_SCALE_FACTORS=${scale}"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()

add_test(NAME tst_captureui_idle_graphics COMMAND tst_captureui
    hiddenGraphicsAreReleasedAndTheWindowReopens -o -,txt)
set_tests_properties(tst_captureui_idle_graphics PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND=;QSG_RHI_BACKEND=d3d11;QSG_RENDER_LOOP=threaded;QT_SCALE_FACTOR=1;QT_SCREEN_SCALE_FACTORS=1.5"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Annotating a screenshot (src/capture/Annotation*): geometry, crisp strokes,
# tiles equal to the whole picture, the command stack, numbers, redactions
# that cannot be undone, the project format with its v1 sample, the overlay
# turned into a project, the remembered styles and the tool table.
qt_add_executable(tst_annotate tst_annotate.cpp)
target_link_libraries(tst_annotate PRIVATE wscapture Qt6::Test)
target_compile_definitions(tst_annotate PRIVATE WINSHUN_ANNOTATE_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data/annotate")
set_target_properties(tst_annotate PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_annotate COMMAND tst_annotate)
set_tests_properties(tst_annotate PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Smart redaction's rules (src/capture/SmartRedact): numbers with their check
# digits, keys, placeholders, names, boxes from the characters' places.
qt_add_executable(tst_smartredact tst_smartredact.cpp)
target_link_libraries(tst_smartredact PRIVATE wscapture Qt6::Test)
set_target_properties(tst_smartredact PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_smartredact COMMAND tst_smartredact)
set_tests_properties(tst_smartredact PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 公式识别's LaTeX (src/capture/Latex*): the formula model's spelling tidied,
# what is written read back unchanged, odd sources, MathML and Typst.
qt_add_executable(tst_formula tst_formula.cpp)
target_link_libraries(tst_formula PRIVATE wscapture wsformula Qt6::Test)
set_target_properties(tst_formula PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_formula COMMAND tst_formula -o -,txt)
# Windows' own platform, not offscreen: \text{} is drawn with Windows' fonts.
set_tests_properties(tst_formula PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 公式识别's reader (FormulaReader): the picture made as Pillow makes it, and
# read as Python read it with the model in formula-model\ here (or where
# WINSHUN_FORMULA_MODEL says; not downloaded by the build, ~120 MB).
qt_add_executable(tst_formulareader tst_formulareader.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FormulaReader.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/OcrFiles.cpp)
target_include_directories(tst_formulareader PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_formulareader PRIVATE winshun_options Qt6::Gui Qt6::Test wsonnx)
target_compile_definitions(tst_formulareader PRIVATE
    WINSHUN_FORMULA_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data/formula" WINSHUN_FORMULA_MODEL_DIR="${CMAKE_BINARY_DIR}/formula-model")
set_target_properties(tst_formulareader PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_formulareader COMMAND tst_formulareader -o -,txt)
set_tests_properties(tst_formulareader PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Stage 7 (src/capture: PinTools, CaptureTools, QrCode): a pin's turns,
# collapsed forms, corner drags and picked text, the colour formats, the
# delayed capture's countdown, Shift+R's monitor, the cursor drawn into a
# picture, the rules for UI Automation, and QR codes made by zxing-cpp's writer.
qt_add_executable(tst_stage7 tst_stage7.cpp)
target_link_libraries(tst_stage7 PRIVATE wscapture ZXing::ZXing Qt6::Test)
set_target_properties(tst_stage7 PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_stage7 COMMAND tst_stage7)
set_tests_properties(tst_stage7 PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The long screenshot's stitching (src/capture/ScrollStitcher) replayed on a
# made-up long page cut into frames, and its diagnostics' text.
qt_add_executable(tst_stitch tst_stitch.cpp)
target_link_libraries(tst_stitch PRIVATE wscapture Qt6::Test)
set_target_properties(tst_stitch PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_stitch COMMAND tst_stitch)
set_tests_properties(tst_stitch PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The editing window's controller (src/capture/CaptureEditor): the zoom and
# where the picture lies, the mouse as image pixels, the ways out, Esc, the
# crop, the window emptying on close; and a pin's new picture (PinWindow).
qt_add_executable(tst_editor tst_editor.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/CaptureEditor.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/AnnotationModel.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/AnnotationCanvas.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinWindow.cpp)
target_link_libraries(tst_editor PRIVATE wscapture Qt6::Qml Qt6::Quick Qt6::Test imm32)
set_target_properties(tst_editor PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_editor COMMAND tst_editor)

set_tests_properties(tst_editor PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The overlay's annotations (AnnotationModel, AnnotationCanvas): every tool
# drawn with the mouse, undo and redo, the keys, numbers, text, the style
# panel and the wheel; the canvas's tiles grabbed from an offscreen window on
# the software scene graph, equal to the compositor's pixels.
qt_add_executable(tst_annotmodel tst_annotmodel.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/AnnotationModel.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/AnnotationCanvas.cpp)
target_link_libraries(tst_annotmodel PRIVATE wscapture Qt6::Qml Qt6::Quick Qt6::Test)
target_compile_definitions(tst_annotmodel PRIVATE
    WINSHUN_CAPTURE_QML="${PROJECT_SOURCE_DIR}/src/capture-plugin/qml")
# Qt6::Qml only for QML_ELEMENT's macros: no QML imports to look for.
set_target_properties(tst_annotmodel PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_annotmodel COMMAND tst_annotmodel)
set_tests_properties(tst_annotmodel PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The presenter (GitHub #189): its rules
# (PresenterState), the session with no window (Presenter: boards, back,
# through, undo across screens, styles), the transparent compositor, and how
# long a pen move takes on a 4K canvas (the long stroke's cost).
qt_add_executable(tst_presenter tst_presenter.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/Presenter.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/AnnotationModel.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/AnnotationCanvas.cpp)
target_link_libraries(tst_presenter PRIVATE wscapture Qt6::Qml Qt6::Quick Qt6::Test)
set_target_properties(tst_presenter PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_presenter COMMAND tst_presenter)
set_tests_properties(tst_presenter PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The laser pointer's trail (LaserTrail): its taper, its life, its outline.
qt_add_executable(tst_lasertrail tst_lasertrail.cpp)
target_link_libraries(tst_lasertrail PRIVATE wscapture Qt6::Test)
set_target_properties(tst_lasertrail PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_lasertrail COMMAND tst_lasertrail)
set_tests_properties(tst_lasertrail PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_traymenu tst_traymenu.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinManager.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinWindow.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ShellDialogs.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/DragOut.cpp
    ${PROJECT_SOURCE_DIR}/src/app/TrayMenu.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SystemTheme.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Phosphor.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_traymenu PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_traymenu PRIVATE WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
qt_add_resources(tst_traymenu "phosphor"
    PREFIX /fonts
    BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf"
          "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")
target_link_libraries(tst_traymenu PRIVATE wscore wscapture Qt6::Test Qt6::Quick comctl32 dwmapi gdi32 imm32 ole32 oleacc oleaut32 shcore shell32 user32)
set_target_properties(tst_traymenu PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_traymenu COMMAND tst_traymenu)
set_tests_properties(tst_traymenu PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_appearance tst_appearance.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/WindowFrame.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SystemTheme.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PhosphorGlyph.cpp
    ${PROJECT_SOURCE_DIR}/src/app/StyleHook.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Phosphor.cpp
    ${PROJECT_SOURCE_DIR}/src/app/FileFacts.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PopupReveal.cpp
    ${PROJECT_SOURCE_DIR}/src/app/FrameReveal.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_appearance PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_compile_definitions(tst_appearance PRIVATE WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
qt_add_resources(tst_appearance "phosphor"
    PREFIX /fonts
    BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf"
          "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")
target_link_libraries(tst_appearance PRIVATE wscore Qt6::Test Qt6::Quick comctl32 gdi32 dwmapi ole32 shell32 user32)
get_target_property(appearance_qt_type Qt6::Core TYPE)
if(appearance_qt_type STREQUAL "SHARED_LIBRARY")
    set_target_properties(tst_appearance PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
endif()
foreach(scale IN ITEMS 1 1.25 1.5 2)
    add_test(NAME tst_appearance_${scale} COMMAND tst_appearance)
    set_tests_properties(tst_appearance_${scale} PROPERTIES
        ENVIRONMENT "QT_QUICK_BACKEND=software;QT_ENABLE_HIGHDPI_SCALING=0;QT_SCALE_FACTOR=${scale}"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()

qt_add_executable(tst_core tst_core.cpp)
# The file grew past the object-file format's 65 536 sections (a Debug compile
# has no /GL to pack them): C1128 stopped the whole Debug build.
target_compile_options(tst_core PRIVATE /bigobj)
target_link_libraries(tst_core PRIVATE wscore wsextract miniz Qt6::Test)

qt_add_executable(tst_activity tst_activity.cpp ${PROJECT_SOURCE_DIR}/src/app/ActivityText.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ProcessUsage.cpp)
target_include_directories(tst_activity PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_activity PRIVATE winshun_options Qt6::Test psapi)
set_target_properties(tst_activity PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_activity COMMAND tst_activity -o -,txt)
set_tests_properties(tst_activity PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_diagnostics tst_diagnostics.cpp ${PROJECT_SOURCE_DIR}/src/app/Diagnostics.cpp
    ${PROJECT_SOURCE_DIR}/src/service/Log.cpp)
target_include_directories(tst_diagnostics PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/service)
target_link_libraries(tst_diagnostics PRIVATE wscore miniz Qt6::Test)
add_test(NAME tst_diagnostics COMMAND tst_diagnostics)
set_tests_properties(tst_diagnostics PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_clipboard tst_clipboard.cpp)
target_link_libraries(tst_clipboard PRIVATE wscore Qt6::Test)

# Image codecs, persistence, real Win32 clipboard round trips on a private
# window station, and the production QML preview (offscreen).
qt_add_executable(tst_clipimage tst_clipimage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipImage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipThumbnailProvider.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PictureFile.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ColorSwatch.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SystemTheme.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PhosphorGlyph.cpp
    ${PROJECT_SOURCE_DIR}/src/app/StyleHook.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Phosphor.cpp
    ${PROJECT_SOURCE_DIR}/src/app/TextLineSpacing.cpp
    ${PROJECT_SOURCE_DIR}/src/app/WindowPlacer.cpp
    ${PROJECT_SOURCE_DIR}/src/app/FrameReveal.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ClipboardWatcher.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_clipimage PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_clipimage PRIVATE
    WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
    WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
target_link_libraries(tst_clipimage PRIVATE wscore Qt6::Quick Qt6::Test user32 gdi32 comctl32 shell32 ole32 version dwmapi windowscodecs)
set_target_properties(tst_clipimage PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_clipimage COMMAND tst_clipimage -o -,txt)
set_tests_properties(tst_clipimage PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# A picture made on a pool thread reaches its Image whenever the thread is done.
qt_add_executable(tst_pooledimageresponse tst_pooledimageresponse.cpp ${PROJECT_SOURCE_DIR}/src/app/PooledImageResponse.h)
target_include_directories(tst_pooledimageresponse PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_pooledimageresponse PRIVATE Qt6::Quick Qt6::Test)
set_target_properties(tst_pooledimageresponse PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_pooledimageresponse COMMAND tst_pooledimageresponse -o -,txt)
set_tests_properties(tst_pooledimageresponse PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Native worker lifecycle only: never writes the system clipboard or loads OCR models.
qt_add_executable(tst_cliplifecycle tst_cliplifecycle.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ClipboardWatcher.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/TextRecognizer.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/PaddleOcr.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/OcrTable.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/OcrFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/CrashRecord.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/CodeAddress.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipImage.cpp)
target_include_directories(tst_cliplifecycle PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_cliplifecycle PRIVATE winshun_options wscore wscapture Qt6::Gui Qt6::Test
    wsonnx windowsapp user32 gdi32 shell32 ole32 version)
set_target_properties(tst_cliplifecycle PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_cliplifecycle COMMAND tst_cliplifecycle -o -,txt
    -o "${CMAKE_CURRENT_BINARY_DIR}/cliplifecycle.txt,txt")
set_tests_properties(tst_cliplifecycle PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Copies as Remote Desktop brings them (delayed rendering, another computer's
# Win顺 mark), on a window station and so a clipboard of the test's own.
qt_add_executable(tst_clipremote tst_clipremote.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ClipboardWatcher.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/TextRecognizer.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/PaddleOcr.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/OcrTable.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/OcrFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/CrashRecord.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/CodeAddress.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipImage.cpp)
target_include_directories(tst_clipremote PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipremote PRIVATE winshun_options wscore wscapture Qt6::Gui Qt6::Test
    wsonnx windowsapp user32 gdi32 shell32 ole32 version)
set_target_properties(tst_clipremote PROPERTIES WIN32_EXECUTABLE FALSE)
target_compile_definitions(tst_clipremote PRIVATE WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME tst_clipremote COMMAND tst_clipremote)
set_tests_properties(tst_clipremote PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The index service (src/service) through its pipe client (ServiceVolumeAccess),
# started as `WinShunService.exe --console --pipe <random>` on a real volume
# (as administrator): the MFT the same as read directly, the journal
# followed, volumes let go of, the service gone and back, the handshake.
qt_add_executable(tst_service tst_service.cpp)
target_link_libraries(tst_service PRIVATE wscore Qt6::Test)
target_compile_definitions(tst_service PRIVATE WINSHUN_SERVICE_EXE="$<TARGET_FILE:WinShunService>")
add_dependencies(tst_service WinShunService)

qt_add_executable(tst_keylistener tst_keylistener.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/KeyListener.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/NumberKeys.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/PlainHotkeys.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ServiceKeyListener.cpp)
target_include_directories(tst_keylistener PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform)
target_link_libraries(tst_keylistener PRIVATE wscore Qt6::Test user32 advapi32 shcore)
target_compile_definitions(tst_keylistener PRIVATE WINSHUN_SERVICE_EXE="$<TARGET_FILE:WinShunService>")
add_dependencies(tst_keylistener WinShunService)

qt_add_executable(tst_keyrouter tst_keyrouter.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/KeyRouter.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/HoldWatch.cpp ${PROJECT_SOURCE_DIR}/src/app/Diagnostics.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FolderViewHit.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_keyrouter PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_keyrouter PRIVATE wscore miniz Qt6::Test user32 imm32 oleacc oleaut32 ole32)
set_target_properties(tst_keyrouter PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_keyrouter COMMAND tst_keyrouter -o -,txt)
set_tests_properties(tst_keyrouter PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The screenshot's count of graphics thrown away under its overlays (a lost
# device, TDR), on the real D3D11 renderer: a small window shown for a moment.
qt_add_executable(tst_graphicsloss tst_graphicsloss.cpp)
target_include_directories(tst_graphicsloss PRIVATE ${PROJECT_SOURCE_DIR}/src/capture)
target_link_libraries(tst_graphicsloss PRIVATE winshun_options Qt6::Quick Qt6::Test)
set_target_properties(tst_graphicsloss PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_graphicsloss COMMAND tst_graphicsloss -o -,txt)
# A real window on D3D11: offscreen never gives its graphics up.
set_tests_properties(tst_graphicsloss PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND="
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The screen's vertical blanks and the desktop's compositions beside the
# capture (DisplayPulse.h, GitHub #325), on this PC's monitors.
qt_add_executable(tst_displaypulse tst_displaypulse.cpp ${PROJECT_SOURCE_DIR}/src/capture/DisplayPulse.cpp)
target_include_directories(tst_displaypulse PRIVATE ${PROJECT_SOURCE_DIR}/src/capture)
target_link_libraries(tst_displaypulse PRIVATE winshun_options Qt6::Core Qt6::Test dwmapi gdi32 user32)
set_target_properties(tst_displaypulse PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_displaypulse COMMAND tst_displaypulse -o -,txt)
set_tests_properties(tst_displaypulse PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# How this PC's displays are set up, for an export's summary (DisplaySetup.h,
# GitHub #325): monitors, Windows' graphics switches, the drivers' frame
# pacing switches, the System log's graphics events, read from this PC.
qt_add_executable(tst_displaysetup tst_displaysetup.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/DisplaySetup.cpp)
target_include_directories(tst_displaysetup PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform)
target_link_libraries(tst_displaysetup PRIVATE winshun_options Qt6::Core Qt6::Test advapi32 setupapi user32 wevtapi
    windowsapp) # windowEffects: Windows.UI.Composition and ViewManagement, through C++/WinRT
set_target_properties(tst_displaysetup PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_displaysetup COMMAND tst_displaysetup -o -,txt)
set_tests_properties(tst_displaysetup PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# What may refuse to start Win顺's programs, for an export's summary
# (SecuritySetup.h): Security Center's antivirus products, Windows' guards'
# events about Win顺's files, read from this PC.
qt_add_executable(tst_securitysetup tst_securitysetup.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/SecuritySetup.cpp)
target_include_directories(tst_securitysetup PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform)
target_link_libraries(tst_securitysetup PRIVATE winshun_options Qt6::Core Qt6::Test ole32 oleaut32 wevtapi)
set_target_properties(tst_securitysetup PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_securitysetup COMMAND tst_securitysetup -o -,txt)
set_tests_properties(tst_securitysetup PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Win顺's INI files written without the caller waiting (diagnostics
# 2026-11-30: 12–25 s in ~QSettings → QLockFile::tryLock on the GUI thread):
# a lock held by this test, and one left behind with a live process's id.
qt_add_executable(tst_inistore tst_inistore.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp)
target_include_directories(tst_inistore PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_inistore PRIVATE winshun_options Qt6::Core Qt6::Test)
set_target_properties(tst_inistore PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_inistore COMMAND tst_inistore -o -,txt)
set_tests_properties(tst_inistore PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The bound on the way out (main, ExitWatch.h): a teardown stuck for good
# (2026-12-03: an icon lookup in a hung thumbnail cache) is cut short once.
qt_add_executable(tst_exitwatch tst_exitwatch.cpp)
target_include_directories(tst_exitwatch PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_exitwatch PRIVATE winshun_options Qt6::Core Qt6::Test)
set_target_properties(tst_exitwatch PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_exitwatch COMMAND tst_exitwatch -o -,txt)
set_tests_properties(tst_exitwatch PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Where the interface was when it stopped answering (GitHub #111): the watch
# on this test's own thread, made to compute and to wait.
qt_add_executable(tst_uistall tst_uistall.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/UiStall.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ThreadCalls.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/CodeAddress.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/CrashRecord.cpp)
target_include_directories(tst_uistall PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_uistall PRIVATE Qt6::Core Qt6::Test user32)
set_target_properties(tst_uistall PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_uistall COMMAND tst_uistall -o -,txt)
set_tests_properties(tst_uistall PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# What keeps the processor busy at rest: a thread of this test's made to
# compute on and on, its name and calls written down, and when it was over.
qt_add_executable(tst_cpubusy tst_cpubusy.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/CpuBusy.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ThreadCalls.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/CodeAddress.cpp)
target_include_directories(tst_cpubusy PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_cpubusy PRIVATE Qt6::Core Qt6::Test user32)
set_target_properties(tst_cpubusy PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_cpubusy COMMAND tst_cpubusy -o -,txt)
set_tests_properties(tst_cpubusy PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Win顺 answering Everything's queries (GitHub #40): the query read into
# Win顺's own search, the rows from an index, the bytes of both kinds of
# list, and the window asked as a program asks Everything's (under a class of
# the test's own: never the real one).
qt_add_executable(tst_everything tst_everything.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/EverythingServer.cpp)
target_include_directories(tst_everything PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_everything PRIVATE wscore miniz Qt6::Test user32)
set_target_properties(tst_everything PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_everything COMMAND tst_everything -o -,txt)
set_tests_properties(tst_everything PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The drop pie (DropPie): its chips round the middle, the direction that
# chooses one, and the folders' names shortened to fit.
qt_add_executable(tst_piegeometry tst_piegeometry.cpp ${PROJECT_SOURCE_DIR}/src/app/PieGeometry.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PointerAim.cpp)
target_include_directories(tst_piegeometry PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_piegeometry PRIVATE winshun_options Qt6::Gui Qt6::Qml Qt6::Test)
set_target_properties(tst_piegeometry PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
qt_add_executable(tst_pielabels tst_pielabels.cpp ${PROJECT_SOURCE_DIR}/src/app/PieLabels.cpp)
target_include_directories(tst_pielabels PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_pielabels PRIVATE winshun_options Qt6::Gui Qt6::Test)
# 粘贴为文件 (core/PasteFile): which clipboards Ctrl+V takes, the kind, CSV, names.
qt_add_executable(tst_pastefile tst_pastefile.cpp ${PROJECT_SOURCE_DIR}/src/core/PasteFile.cpp)
target_include_directories(tst_pastefile PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_pastefile PRIVATE winshun_options Qt6::Core Qt6::Test)
foreach(test IN ITEMS tst_piegeometry tst_pielabels tst_pastefile)
    set_target_properties(${test} PROPERTIES WIN32_EXECUTABLE FALSE)
    add_test(NAME ${test} COMMAND ${test})
    set_tests_properties(${test} PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endforeach()
# Its helper process for an elevated Win顺 (DropPieHelper), for real: started,
# favorites and appearance passed on, started again after it is ended, stopped.
add_test(NAME tst_droppiehelper COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/drop-pie-helper" --drop-pie-check --renderer d3d11)
set_tests_properties(tst_droppiehelper PROPERTIES RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# GitHub #505: 收藏 past the drop pie's line, adding and taking out favorites, off the screen.
add_test(NAME tst_droppiefavorite COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/drop-pie-favorite" --drop-pie-favorite --renderer d3d11)
set_tests_properties(tst_droppiefavorite PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# A drop on the drop pie from a source that deletes its files once Drop returns
# (a mail program's attachments), and from an asynchronous one (File Explorer).
add_test(NAME tst_droppiesources COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/drop-pie-sources" --drop-pie-sources --renderer d3d11)
set_tests_properties(tst_droppiesources PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# Whether Windows takes every point over the pie's window for the pie's
# (GitHub #150): a drag reaches it only there. By both renderers, revealed
# and as it waits for a drag with nothing of it drawn. Each shows the real
# window at the middle of the primary screen for under a second, never
# active, and sends no input; at 150 %, the scale it was measured at.
# Skipped (5) while a mouse button is held; not measured (6) fails.
foreach(renderer IN ITEMS d3d11 software)
    foreach(state IN ITEMS revealed unrevealed)
        set(test tst_droppiehit_${state}_${renderer})
        set(arguments --preview-results "${CMAKE_CURRENT_BINARY_DIR}/drop-pie-hit/${state}-${renderer}"
            --drop-pie-hit --renderer ${renderer} --scale 1.5)
        if(state STREQUAL "unrevealed")
            list(APPEND arguments --unrevealed)
        endif()
        add_test(NAME ${test} COMMAND $<TARGET_FILE:WinShun> ${arguments})
        set_tests_properties(${test} PROPERTIES RUN_SERIAL TRUE TIMEOUT 60 SKIP_RETURN_CODE 5
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endforeach()
endforeach()

# The favorites: their file, the store, and the search's list with nothing typed.
qt_add_executable(tst_favorites tst_favorites.cpp)
target_link_libraries(tst_favorites PRIVATE wscore Qt6::Test)

# What is read of a drag onto the settings (platform/DropData): a browser's
# link, Explorer's files.
qt_add_executable(tst_dropdata tst_dropdata.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/DropData.cpp)
target_include_directories(tst_dropdata PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_dropdata PRIVATE wscore Qt6::Test ole32 shell32)
set_target_properties(tst_dropdata PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_dropdata COMMAND tst_dropdata)
set_tests_properties(tst_dropdata PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# How a custom command is started without a console window (GitHub #112): the
# kinds of program, the command lines, and real runs of a .bat and a .ps1.
qt_add_executable(tst_commandlaunch tst_commandlaunch.cpp)
target_link_libraries(tst_commandlaunch PRIVATE wscore Qt6::Test)

# winshun:// links (GitHub #358): what a link asks for (core/WinShunUri).
qt_add_executable(tst_winshunuri tst_winshunuri.cpp)
target_link_libraries(tst_winshunuri PRIVATE wscore Qt6::Test)

# The plugins that left the setup for the plugin library (GitHub #138,
# src/app/MovedPlugins): the screenshot's settings moved to its plugin.
qt_add_executable(tst_movedplugins tst_movedplugins.cpp ${PROJECT_SOURCE_DIR}/src/app/MovedPlugins.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp)
target_include_directories(tst_movedplugins PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_movedplugins PRIVATE wscore wsplugin Qt6::Test winhttp ws2_32)
target_compile_definitions(tst_movedplugins PRIVATE WINSHUN_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
set_target_properties(tst_movedplugins PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_movedplugins COMMAND tst_movedplugins)
set_tests_properties(tst_movedplugins PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The plugin updates' background service (src/app/PluginUpdates): the signed
# list, what is installed, kept aside, told once.
qt_add_executable(tst_pluginupdates tst_pluginupdates.cpp ${PROJECT_SOURCE_DIR}/src/app/PluginUpdates.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp)
target_include_directories(tst_pluginupdates PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_pluginupdates PRIVATE wscore wsplugin miniz Qt6::Test winhttp ws2_32 bcrypt)
set_target_properties(tst_pluginupdates PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_pluginupdates COMMAND tst_pluginupdates)
set_tests_properties(tst_pluginupdates PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# ws plugin's side in the app (src/app/PluginCommands, GitHub #251), over a
# real plugin host on folders of the test's own; the page it hands the user's
# questions to is the test's.
qt_add_executable(tst_plugincommands tst_plugincommands.cpp ${PROJECT_SOURCE_DIR}/src/app/PluginCommands.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PluginUpdates.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp)
target_include_directories(tst_plugincommands PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_plugincommands PRIVATE wscore wsmcp wsplugin miniz Qt6::Test winhttp ws2_32 bcrypt)
set_target_properties(tst_plugincommands PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_plugincommands COMMAND tst_plugincommands -o -,txt)
set_tests_properties(tst_plugincommands PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The proxy setting (GitHub #84): the address check, and WinHTTP going where
# the setting says, against two small servers of the test's own.
qt_add_executable(tst_proxy tst_proxy.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp)
target_include_directories(tst_proxy PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_proxy PRIVATE wscore Qt6::Test winhttp ws2_32)
add_test(NAME tst_proxy COMMAND tst_proxy)
set_tests_properties(tst_proxy PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The actual shell/image-provider path: resolve commands, decode custom
# pictures and fall back immediately for offline programs. Never executes a command.
qt_add_executable(tst_commandicons tst_commandicons.cpp
    ${PROJECT_SOURCE_DIR}/src/app/FileIconProvider.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ThumbnailProvider.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ThumbnailHost.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SiteIconImage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SvgIcon.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SystemTheme.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Phosphor.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/SiteIcons.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Shell.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ShellDialogs.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/DragOut.cpp
    ${file_dialog_backend}
    ${PROJECT_SOURCE_DIR}/src/app/platform/FileManagers.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FolderViewHit.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Integrity.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_commandicons PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_commandicons PRIVATE wscore wsplugin Qt6::Quick Qt6::Svg Qt6::Test
    comctl32 gdi32 dwmapi ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd uiautomationcore userenv winhttp)
set_target_properties(tst_commandicons PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_dependencies(tst_commandicons WinShunExtract) # thumbnails are made in it (ThumbnailHost)
add_test(NAME tst_commandicons COMMAND tst_commandicons)
set_tests_properties(tst_commandicons PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Colour values as text: app code that needs nothing but QColor.
qt_add_executable(tst_color tst_color.cpp ${PROJECT_SOURCE_DIR}/src/app/ColorText.cpp)
target_include_directories(tst_color PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_color PRIVATE Qt6::Gui Qt6::Test)

# Long names and paths shortened for a row: extension, end and matches kept.
qt_add_executable(tst_elide tst_elide.cpp ${PROJECT_SOURCE_DIR}/src/app/Elide.cpp)
target_include_directories(tst_elide PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_elide PRIVATE Qt6::Gui Qt6::Test)

# When the index is written to its file again: what only a walk brings back
# within half an hour, what the change journals keep once it is a lot.
qt_add_executable(tst_savedue tst_savedue.cpp)
target_include_directories(tst_savedue PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_savedue PRIVATE Qt6::Core Qt6::Test)

# What a click on the "截图已保存" notification shows: file, folder or nothing.
qt_add_executable(tst_savedfile tst_savedfile.cpp)
target_include_directories(tst_savedfile PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_savedfile PRIVATE Qt6::Core Qt6::Test)

# The diagnostics' glyph self-check (GitHub #70): clean in the fonts drawn
# with, a font's glyph numbers drawn with another reported; the display part
# of an export's summary.
qt_add_executable(tst_textcheck tst_textcheck.cpp ${PROJECT_SOURCE_DIR}/src/app/TextCheck.cpp
    ${PROJECT_SOURCE_DIR}/src/app/DisplayDiagnostics.cpp)
target_include_directories(tst_textcheck PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_textcheck PRIVATE WINSHUN_FONTS_DIR="${PROJECT_SOURCE_DIR}/resources/fonts")
target_link_libraries(tst_textcheck PRIVATE wscore Qt6::Quick Qt6::Test dxgi)
set_target_properties(tst_textcheck PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_textcheck COMMAND tst_textcheck)
# And in the font engines the app runs with (main.cpp): 显卡加速 FreeType, 省内存 GDI.
add_test(NAME tst_textcheck_freetype COMMAND tst_textcheck)
add_test(NAME tst_textcheck_gdi COMMAND tst_textcheck)
set_tests_properties(tst_textcheck tst_textcheck_freetype tst_textcheck_gdi PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
set_tests_properties(tst_textcheck_freetype PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows:fontengine=freetype")
set_tests_properties(tst_textcheck_gdi PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows:fontengine=gdi")

# Which side of a box (the text caret, a search box) the clipboard window
# opens on, as Placement decides it (BoxSide.h, GitHub #38).
qt_add_executable(tst_placement tst_placement.cpp)
target_include_directories(tst_placement PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_placement PRIVATE winshun_options Qt6::Core Qt6::Test)

# Which end of the taskbar Win顺's search box goes to (TaskbarRoom.h, GitHub #271).
qt_add_executable(tst_taskbarroom tst_taskbarroom.cpp)
target_include_directories(tst_taskbarroom PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_taskbarroom PRIVATE winshun_options Qt6::Core Qt6::Test)
add_test(NAME tst_taskbarroom COMMAND tst_taskbarroom)
set_tests_properties(tst_taskbarroom PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The folders used lately (the dialog bar's and the folder menu's): Windows'
# Recent shortcuts listed newest first without touching their targets.
qt_add_executable(tst_recentfolders tst_recentfolders.cpp ${PROJECT_SOURCE_DIR}/src/app/RecentFolders.cpp)
target_include_directories(tst_recentfolders PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_recentfolders PRIVATE winshun_options Qt6::Core Qt6::Test ole32 shell32)
set_target_properties(tst_recentfolders PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_recentfolders COMMAND tst_recentfolders)
set_tests_properties(tst_recentfolders PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Backups of the settings: what goes in, unchanged ones skipped, old ones
# removed, and restoring (a path leaving the folder refused), some parts only
# (GitHub #502); the plugins' passwords sealed with the backup password, in
# credentials of the test's own.
qt_add_executable(tst_backup tst_backup.cpp ${PROJECT_SOURCE_DIR}/src/app/BackupFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/BackupSecrets.cpp)
target_include_directories(tst_backup PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_backup PRIVATE winshun_options miniz Qt6::Core Qt6::Test advapi32 bcrypt)

# Sites' icons as read from what a site sends (PNG, ICO), damaged ones too;
# SVG icons (SvgIcon) drawn, and those naming anything outside turned away.
qt_add_executable(tst_siteicon tst_siteicon.cpp ${PROJECT_SOURCE_DIR}/src/app/SiteIconImage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SvgIcon.cpp)
target_include_directories(tst_siteicon PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_siteicon PRIVATE Qt6::Gui Qt6::Svg Qt6::Test)

# The words in pictures: PP-OCRv6 through ONNX Runtime, the real models.
qt_add_executable(tst_ocr tst_ocr.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/PaddleOcr.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/OcrTable.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/OcrFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/CaptureOcr.cpp)
target_include_directories(tst_ocr PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform)
target_include_directories(tst_ocr PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_include_directories(tst_ocr PRIVATE ${PROJECT_SOURCE_DIR}/src/core) # CfHtml.h
target_link_libraries(tst_ocr PRIVATE winshun_options wscapture Qt6::Qml Qt6::Test wsonnx)
set_target_properties(tst_ocr PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
target_compile_definitions(tst_ocr PRIVATE WINSHUN_TABLE_MODEL="${WS_TABLE_MODEL}") # tableReadWithModel

# The larger reading model a user may install (ocr::preciseModel), for the
# test that reads Japanese with it: fetched once per build folder.
set(precise_ocr_model "${CMAKE_BINARY_DIR}/ocr-precise/PP-OCRv6_rec_small.onnx")
if(NOT EXISTS "${precise_ocr_model}")
    winshun_download("https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv6/rec/PP-OCRv6_rec_small.onnx"
        "${precise_ocr_model}" "6f327246b50388f3c176ae304bd95767ea6dc0c9ae92153ef8cbe210b3c14884")
endif()
qt_add_executable(tst_ocrpackage tst_ocrpackage.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/CaptureOcr.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/OcrPackage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/FormulaModel.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/OcrFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/PaddleOcr.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/OcrTable.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp)
target_include_directories(tst_ocrpackage PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_ocrpackage PRIVATE winshun_options wscore wscapture miniz Qt6::Gui Qt6::Qml Qt6::Network Qt6::Test wsonnx winhttp)
set_target_properties(tst_ocrpackage PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
set_source_files_properties("${PROJECT_SOURCE_DIR}/resources/ocr/package.json" PROPERTIES QT_RESOURCE_ALIAS ocr.json)
set_source_files_properties("${PROJECT_SOURCE_DIR}/third_party/ppocr/LICENSE" PROPERTIES QT_RESOURCE_ALIAS paddleocr-license.txt)
qt_add_resources(tst_ocrpackage "ocr_package_test"
    PREFIX /components
    FILES
        "${PROJECT_SOURCE_DIR}/resources/ocr/package.json"
        "${PROJECT_SOURCE_DIR}/third_party/ppocr/LICENSE")
add_test(NAME tst_ocrpackage COMMAND tst_ocrpackage)
add_test(NAME tst_ocrpackage_publish_runtime COMMAND tst_ocrpackage runtimeInstallRetriesAfterDirectoryUse
    noPartialInstallation failedReplacementKeepsInstalledFiles realPinnedPackageInstallsAndReadsOffline
    -o "${CMAKE_CURRENT_BINARY_DIR}/ocr-publish-runtime.txt,txt")
add_test(NAME tst_ocrpackage_publish_formula COMMAND tst_ocrpackage formulaInstallRetriesAfterDirectoryUse
    formulaModelFetchesTheRuntimeFirst -o "${CMAKE_CURRENT_BINARY_DIR}/ocr-publish-formula.txt,txt")
set_tests_properties(tst_ocrpackage_publish_runtime tst_ocrpackage_publish_formula PROPERTIES TIMEOUT 60
    ENVIRONMENT "QTEST_FUNCTION_TIMEOUT=60000"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_uifont tst_uifont.cpp ${PROJECT_SOURCE_DIR}/src/app/UiFont.cpp)
target_include_directories(tst_uifont PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
set_target_properties(tst_uifont PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
target_link_libraries(tst_uifont PRIVATE winshun_options Qt6::Quick Qt6::Test dwrite gdi32 user32)
target_compile_definitions(tst_uifont PRIVATE WINSHUN_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME tst_uifont_freetype COMMAND tst_uifont)
set_tests_properties(tst_uifont_freetype PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows:fontengine=freetype")
add_test(NAME tst_uifont_gdi COMMAND tst_uifont)
set_tests_properties(tst_uifont_gdi PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows:fontengine=gdi")
set_tests_properties(tst_ocrpackage tst_uifont_freetype tst_uifont_gdi PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(tst_download tst_download.cpp)
target_link_libraries(tst_download PRIVATE winshun_options wsplugin Qt6::Test)
add_test(NAME tst_download COMMAND tst_download)
set_tests_properties(tst_download PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_download_cmake COMMAND ${CMAKE_COMMAND}
    "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/download-cmake" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tst_download.cmake")
add_test(NAME tst_onnxruntime_cmake COMMAND ${CMAKE_COMMAND}
    "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/onnxruntime-cmake" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tst_onnxruntime.cmake")

# What a drop target gets when results are dragged out of Win顺.
qt_add_executable(tst_dragout tst_dragout.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/DragOut.cpp)
target_include_directories(tst_dragout PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform)
target_link_libraries(tst_dragout PRIVATE winshun_options Qt6::Gui Qt6::Test)

# The system switches' cache (Switches): toggles turned into On and Off, writes
# coalesced, failures, changes made elsewhere, through a fake backend on the
# real switch thread. Nothing of the system is read or changed.
qt_add_executable(tst_switches tst_switches.cpp ${PROJECT_SOURCE_DIR}/src/app/Switches.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Switches.h ${PROJECT_SOURCE_DIR}/src/app/platform/ComWorker.cpp
    ${PROJECT_SOURCE_DIR}/src/switches-plugin/platform/SwitchKeepAwake.cpp # keep awake is built in, over a fake clock
    ${PROJECT_SOURCE_DIR}/src/switches-plugin/platform/LidOverride.cpp) # and fake power plans
target_include_directories(tst_switches PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/app/platform ${PROJECT_SOURCE_DIR}/src/switches-plugin)
target_compile_definitions(tst_switches PRIVATE
    WINSHUN_SWITCH_MANIFEST="${PROJECT_SOURCE_DIR}/src/switches-plugin/package/plugin.json") # its 音量每次调整 against the app's steps
target_link_libraries(tst_switches PRIVATE wscore Qt6::Test ole32 powrprof)
set_target_properties(tst_switches PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_switches COMMAND tst_switches)
set_tests_properties(tst_switches PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Host -> runner -> production service, with isolated fake hardware writes;
# the actual bundled plugin is also read and its own power request released.
qt_add_executable(tst_switchplugin tst_switchplugin.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SwitchPlugin.cpp ${PROJECT_SOURCE_DIR}/src/app/SwitchPlugin.h
    ${PROJECT_SOURCE_DIR}/src/app/Switches.cpp ${PROJECT_SOURCE_DIR}/src/app/Switches.h
    ${PROJECT_SOURCE_DIR}/src/app/platform/SettingBroadcast.cpp)
target_link_libraries(tst_switchplugin PRIVATE wsplugin wsswitch_service Qt6::Test psapi)
target_compile_definitions(tst_switchplugin PRIVATE
    WINSHUN_PLUGIN_HOST="$<TARGET_FILE:WinShunPluginHost>"
    WINSHUN_QT_BIN="$<TARGET_FILE_DIR:Qt6::Core>"
    WINSHUN_SWITCH_EXE="$<TARGET_FILE:WinShunSwitches>"
    WINSHUN_SWITCH_DLL="$<TARGET_FILE:WinShunSwitchesApp>"
    WINSHUN_SWITCH_MANIFEST="${PROJECT_SOURCE_DIR}/src/switches-plugin/package/plugin.json")
add_dependencies(tst_switchplugin WinShunPluginHost WinShunSwitches WinShunSwitchesApp)
set_target_properties(tst_switchplugin PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_switchplugin COMMAND tst_switchplugin -o -,txt)
set_tests_properties(tst_switchplugin PROPERTIES TIMEOUT 180
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_switchprovider_ui COMMAND WinShun --preview-results
    "${CMAKE_CURRENT_BINARY_DIR}/switch-provider-ui" --switch-provider-probe)
set_tests_properties(tst_switchprovider_ui PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# The scope the user chose comes back at the next start (GitHub #263): kept
# when chosen by a tab (the property, as QML writes it), by Tab or by a chip;
# not when a prefix typed or the program itself sets it. 文件夹 comes back with
# the strip's choice; 全部 where the tabs have no 文件, or 内容 is not searched.
# The real Launcher and a state.ini of the run, each "start" a new Launcher
# set up in App's order.
add_test(NAME tst_scopememory COMMAND $<TARGET_FILE:WinShun> --preview-results
    "${CMAKE_CURRENT_BINARY_DIR}/scope-memory" --scope-memory)
set_tests_properties(tst_scopememory PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# App's part of it: the real App, isolated (--probe-runtime), started on a
# profile whose state.ini says where the scope was left, has the launcher
# there; and in 全部 all the same with 每次打开时清空搜索 on.
foreach(scope_left IN ITEMS files content)
    add_test(NAME tst_scoperestore_${scope_left} COMMAND $<TARGET_FILE:WinShun>
        --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/scope-restore-${scope_left}" --scope-restore-check ${scope_left}
        --settle-ms 1500 --renderer d3d11)
endforeach()
add_test(NAME tst_scoperestore_clearonopen COMMAND $<TARGET_FILE:WinShun>
    --probe-runtime "${CMAKE_CURRENT_BINARY_DIR}/scope-restore-clearonopen" --scope-restore-check files --clear-on-open
    --settle-ms 1500 --renderer d3d11)
set_tests_properties(tst_scoperestore_files tst_scoperestore_content tst_scoperestore_clearonopen PROPERTIES
    RUN_SERIAL TRUE TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Win+S / Win+V and Explorer's DisabledHotkeys (platform/WinV): the decision and
# the registry writes, in HKCU redirected to a scratch key (never the real one).
qt_add_executable(tst_winkeys tst_winkeys.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/WinV.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Integrity.cpp)
target_include_directories(tst_winkeys PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform)
target_link_libraries(tst_winkeys PRIVATE wscore Qt6::Test advapi32)
set_target_properties(tst_winkeys PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_winkeys COMMAND tst_winkeys)
set_tests_properties(tst_winkeys PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Explorer's 贴到屏幕（Win顺）(src/app/platform/ShellMenu): a verb for each
# picture extension, earlier versions' taken away, nothing empty left behind.
# In a scratch key that stands in for HKCU; with the stub beside the test, as
# the verbs are written only for a copy that has it.
qt_add_executable(tst_shellmenu tst_shellmenu.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/ShellMenu.cpp)
target_include_directories(tst_shellmenu PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_shellmenu PRIVATE wscore Qt6::Gui Qt6::Test advapi32 ole32 shell32)
set_target_properties(tst_shellmenu PROPERTIES WIN32_EXECUTABLE FALSE)
add_dependencies(tst_shellmenu WinShunSearch)
add_test(NAME tst_shellmenu COMMAND tst_shellmenu)
set_tests_properties(tst_shellmenu PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The shell's own context menu on results (platform/ShellContextMenu): the
# menu for files of one folder and of several, and a command of it run on
# scratch files (deleted for good, nothing of the user's touched). It loads
# the shell extensions installed on this PC, as the launcher does.
qt_add_executable(tst_shellcontext tst_shellcontext.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/ShellContextMenu.cpp)
target_include_directories(tst_shellcontext PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_shellcontext PRIVATE winshun_options Qt6::Gui Qt6::Test comctl32 imm32 ole32 shell32 shlwapi user32)
set_target_properties(tst_shellcontext PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_shellcontext COMMAND tst_shellcontext)
set_tests_properties(tst_shellcontext PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The MCP server (src/mcp): the protocol, the tools on a hand-made index, the
# pipe, and the relay WinShunMcp.exe, whose path it is told; and the
# plugins' commands as tools (plugin::AiBridge), with plugin_fake.exe through
# the runner as in tst_plugin.
qt_add_executable(tst_mcp tst_mcp.cpp)
target_link_libraries(tst_mcp PRIVATE wsmcp wsplugin Qt6::Test)
target_compile_definitions(tst_mcp PRIVATE
    WINSHUN_MCP_RELAY="$<TARGET_FILE:WinShunMcp>"
    WINSHUN_PLUGIN_HOST="$<TARGET_FILE:WinShunPluginHost>"
    WINSHUN_PLUGIN_FAKE="$<TARGET_FILE:plugin_fake>")
add_dependencies(tst_mcp WinShunMcp WinShunPluginHost plugin_fake)

# The command line ws.exe (src/cli): its pieces built in again (the option
# table, the parser, the encoder, the start decision), and the real ws.exe,
# whose path it is told, against the MCP server in the test on a test pipe.
# The runner's JSON and Launch.cpp are built in as ws has them (wsplugin
# would bring the JSON in twice).
qt_add_executable(tst_cli tst_cli.cpp ${WS_CLI_SOURCES}
    ${PROJECT_SOURCE_DIR}/src/plugin/runner/Json.cpp ${PROJECT_SOURCE_DIR}/src/mcp/Launch.cpp)
target_include_directories(tst_cli PRIVATE ${PROJECT_SOURCE_DIR}/src/cli ${PROJECT_SOURCE_DIR}/src/plugin/runner ${PROJECT_SOURCE_DIR}/src/mcp)
target_link_libraries(tst_cli PRIVATE wsmcp Qt6::Test ntdll shell32 ole32 oleaut32 uuid advapi32)
target_compile_definitions(tst_cli PRIVATE
    WINSHUN_CLI="$<TARGET_FILE:ws>"
    WINSHUN_CLI_SKILL="${PROJECT_SOURCE_DIR}/skills/winshun/SKILL.md")
add_dependencies(tst_cli ws)

# The pieces of the tools plugin that compute (src/tools-plugin), built in
# again: the calculator and the conversions have edges (division by zero,
# overflow, bad input) worth pinning down.
qt_add_executable(tst_tools tst_tools.cpp
    ${PROJECT_SOURCE_DIR}/src/tools-plugin/Calc.cpp ${PROJECT_SOURCE_DIR}/src/tools-plugin/Units.cpp
    ${PROJECT_SOURCE_DIR}/src/tools-plugin/CalcHistory.cpp
    ${PROJECT_SOURCE_DIR}/src/tools-plugin/Color.cpp ${PROJECT_SOURCE_DIR}/src/tools-plugin/Codec.cpp)
target_include_directories(tst_tools PRIVATE ${PROJECT_SOURCE_DIR}/src/tools-plugin)
target_compile_definitions(tst_tools PRIVATE WINSHUN_TOOLS_MANIFEST="${PROJECT_SOURCE_DIR}/plugins/winshun.tools/plugin.json")
target_link_libraries(tst_tools PRIVATE winshun_options Qt6::Test bcrypt)

# winshun.semantic's pieces (src/semantic-plugin), built in again: passages,
# the vector store, the model services' settings; and WinShunSemantic.exe.
qt_add_executable(tst_semantic tst_semantic.cpp
    ${PROJECT_SOURCE_DIR}/src/semantic-plugin/Chunker.cpp ${PROJECT_SOURCE_DIR}/src/semantic-plugin/Store.cpp
    ${PROJECT_SOURCE_DIR}/src/semantic-plugin/Embedder.cpp)
target_include_directories(tst_semantic PRIVATE ${PROJECT_SOURCE_DIR}/src/semantic-plugin ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(tst_semantic PRIVATE winshun_options Qt6::Test Qt6::Network winhttp)
add_dependencies(tst_semantic WinShunSemantic) # its process is spoken to too

# winshun.localsend's pieces (src/localsend-plugin, the wslocalsend library):
# names from other devices made safe, files written whole or not at all,
# LocalSend's HTTP and JSON, a receiver and a sender talking TLS on 127.0.0.1.
qt_add_executable(tst_localsend tst_localsend.cpp)
target_link_libraries(tst_localsend PRIVATE wslocalsend Qt6::Test)
target_compile_definitions(tst_localsend PRIVATE WINSHUN_LOCALSEND_EXE="$<TARGET_FILE:WinShunLocalSend>")
add_dependencies(tst_localsend WinShunLocalSend)
set_target_properties(tst_localsend PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_localsend COMMAND tst_localsend)
set_tests_properties(tst_localsend PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.sync's pieces (src/sync-plugin, the wsshunsync library): ShunSync v1
# against the test vectors Mac顺 runs too (docs/shunsync-test-vectors.json),
# then three engines on 127.0.0.1 pairing, sharing and revoking.
qt_add_executable(tst_shunsync tst_shunsync.cpp)
target_link_libraries(tst_shunsync PRIVATE wsshunsync Qt6::Test)
target_compile_definitions(tst_shunsync PRIVATE SHUNSYNC_VECTORS="${PROJECT_SOURCE_DIR}/docs/shunsync-test-vectors.json")
set_target_properties(tst_shunsync PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_shunsync COMMAND tst_shunsync)
set_tests_properties(tst_shunsync PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.break's clock (src/break-plugin/Schedule), built in again: the
# notice, the wait for a pause in typing, long breaks, time away, quiet
# times, postpone, skip and strict, with made-up times.
qt_add_executable(tst_break tst_break.cpp ${PROJECT_SOURCE_DIR}/src/break-plugin/Schedule.cpp)
target_include_directories(tst_break PRIVATE ${PROJECT_SOURCE_DIR}/src/break-plugin)
target_link_libraries(tst_break PRIVATE winshun_options Qt6::Test)
set_target_properties(tst_break PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_break COMMAND tst_break)
set_tests_properties(tst_break PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.explorer-tabs's rules (src/explorer-tabs-plugin/Rules), built in
# again: which new folder windows become tabs, where they go, the same
# folder already open, Ctrl+Shift, a tab dragged out, Control Panel, the
# integrity level and the test-root restriction, with made-up windows.
qt_add_executable(tst_explorertabs tst_explorertabs.cpp ${PROJECT_SOURCE_DIR}/src/explorer-tabs-plugin/Rules.cpp
    ${PROJECT_SOURCE_DIR}/src/explorer-tabs-plugin/Hider.cpp ${PROJECT_SOURCE_DIR}/src/explorer-tabs-plugin/Closer.cpp
    ${PROJECT_SOURCE_DIR}/src/explorer-tabs-plugin/Session.cpp ${PROJECT_SOURCE_DIR}/src/explorer-tabs-plugin/Modules.cpp)
target_include_directories(tst_explorertabs PRIVATE ${PROJECT_SOURCE_DIR}/src/explorer-tabs-plugin)
target_link_libraries(tst_explorertabs PRIVATE winshun_options Qt6::Test psapi)
set_target_properties(tst_explorertabs PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_explorertabs COMMAND tst_explorertabs)
set_tests_properties(tst_explorertabs PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.gestures's rules (src/gestures-plugin/Gesture), built in again:
# the directions and circles a drag draws, the actions as written, the
# rules kept as JSON and which holds where, 1.0's settings read in, the
# corners and edges of the screen, the programs left alone.
qt_add_executable(tst_gestures tst_gestures.cpp ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Gesture.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/BlackScreen.cpp)
target_include_directories(tst_gestures PRIVATE ${PROJECT_SOURCE_DIR}/src/gestures-plugin ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(tst_gestures PRIVATE winshun_options Qt6::Gui Qt6::Test user32 gdi32 powrprof)
set_target_properties(tst_gestures PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_gestures COMMAND tst_gestures)
set_tests_properties(tst_gestures PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The gestures' 生成二维码: every version of code it makes, read back by zxing.
qt_add_executable(tst_qrencode tst_qrencode.cpp ${PROJECT_SOURCE_DIR}/src/gestures-plugin/QrEncode.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/QrCode.cpp)
target_include_directories(tst_qrencode PRIVATE ${PROJECT_SOURCE_DIR}/src/gestures-plugin ${PROJECT_SOURCE_DIR}/src/capture)
target_link_libraries(tst_qrencode PRIVATE winshun_options Qt6::Gui Qt6::Test ZXing)
set_target_properties(tst_qrencode PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_qrencode COMMAND tst_qrencode)
set_tests_properties(tst_qrencode PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The gestures' engine with the real mouse hook: a click held back is sent
# again as a hand clicks (GitHub #588). It moves the pointer onto a window of
# its own and skips itself while someone is using the PC.
qt_add_executable(tst_gestureclick tst_gestureclick.cpp)
target_sources(tst_gestureclick PRIVATE ${PROJECT_SOURCE_DIR}/src/gestures-plugin/BlackScreen.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Brightness.cpp ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Cards.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/EdgeMark.cpp ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Engine.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Gesture.cpp ${PROJECT_SOURCE_DIR}/src/gestures-plugin/QrEncode.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Selection.cpp ${PROJECT_SOURCE_DIR}/src/capture/QrCode.cpp)
target_include_directories(tst_gestureclick PRIVATE ${PROJECT_SOURCE_DIR}/src/gestures-plugin ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/capture)
target_link_libraries(tst_gestureclick PRIVATE winshun_options Qt6::Gui Qt6::Test ZXing
    user32 gdi32 gdiplus shcore shell32 advapi32 ole32 oleaut32 dwmapi dxva2 wbemuuid powrprof)
# The icons the engine's cards draw, as the plugin's exe has them.
target_sources(tst_gestureclick PRIVATE ${PROJECT_SOURCE_DIR}/resources/WinShunGestures.rc)
set_target_properties(tst_gestureclick PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_gestureclick COMMAND tst_gestureclick)
set_tests_properties(tst_gestureclick PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The gestures' translation bubble with the dictionary under the translation
# (GitHub #731): its size, its cut after a few lines, and that an error has none.
# A real window for a moment: skipped while someone uses the PC.
qt_add_executable(tst_gesturebubble tst_gesturebubble.cpp)
target_sources(tst_gesturebubble PRIVATE ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Cards.cpp ${PROJECT_SOURCE_DIR}/src/gestures-plugin/QrEncode.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/QrCode.cpp ${PROJECT_SOURCE_DIR}/resources/WinShunGestures.rc)
target_include_directories(tst_gesturebubble PRIVATE ${PROJECT_SOURCE_DIR}/src/gestures-plugin ${PROJECT_SOURCE_DIR}/src/capture)
target_link_libraries(tst_gesturebubble PRIVATE winshun_options Qt6::Gui Qt6::Test ZXing
    user32 gdi32 gdiplus shcore shell32 advapi32 ole32 oleaut32 dwmapi)
set_target_properties(tst_gesturebubble PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_gesturebubble COMMAND tst_gesturebubble)
set_tests_properties(tst_gesturebubble PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The gestures' settings window: its drawing pad takes a press only where the
# pad is what is pressed (not under the page's tabs, nor under an open panel);
# and every setting it saves is one the plugin passes on to Win顺.
qt_add_executable(tst_gesturepad tst_gesturepad.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/editor/GestureEditor.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/editor/RuleModels.cpp
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/editor/PadReader.cpp ${PROJECT_SOURCE_DIR}/src/gestures-plugin/Gesture.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ShellDialogs.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/DragOut.cpp) # GestureEditor's file picker
target_include_directories(tst_gesturepad PRIVATE ${PROJECT_SOURCE_DIR}/src/gestures-plugin
    ${PROJECT_SOURCE_DIR}/src/gestures-plugin/editor ${PROJECT_SOURCE_DIR}/src/plugins-sdk ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_gesturepad PRIVATE winshun_options wscore Qt6::Quick Qt6::Test dwmapi)
set_target_properties(tst_gesturepad PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
# The plugin's manifest: Win顺 keeps only the settings declared in it (the test reads its list of them).
target_compile_definitions(tst_gesturepad PRIVATE GESTURES_MANIFEST="${PROJECT_SOURCE_DIR}/src/gestures-plugin/package/plugin.json")
add_test(NAME tst_gesturepad COMMAND tst_gesturepad -o -,txt)
set_tests_properties(tst_gesturepad PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

# winshun.expander's rules (src/expander-plugin/Expander), built in again:
# the abbreviations its setting lists, the one typed text ends with (its
# case, the longest, after a word or not) and the programs left alone.
qt_add_executable(tst_expander tst_expander.cpp ${PROJECT_SOURCE_DIR}/src/expander-plugin/Expander.cpp)
target_include_directories(tst_expander PRIVATE ${PROJECT_SOURCE_DIR}/src/expander-plugin)
target_link_libraries(tst_expander PRIVATE winshun_options Qt6::Test user32)
set_target_properties(tst_expander PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_expander COMMAND tst_expander)
set_tests_properties(tst_expander PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.topmost's windows (src/topmost-plugin/Pins) and the line round one
# on top (Border), built in again: which windows are the user's, the switch
# itself and the line's pieces, on windows of the test's own.
qt_add_executable(tst_topmost tst_topmost.cpp
    ${PROJECT_SOURCE_DIR}/src/topmost-plugin/Pins.cpp
    ${PROJECT_SOURCE_DIR}/src/topmost-plugin/Border.cpp
    ${PROJECT_SOURCE_DIR}/src/topmost-plugin/Note.cpp)
target_include_directories(tst_topmost PRIVATE ${PROJECT_SOURCE_DIR}/src/topmost-plugin)
target_link_libraries(tst_topmost PRIVATE winshun_options Qt6::Test user32 gdi32 dwmapi d2d1 dwrite shcore advapi32)
target_compile_definitions(tst_topmost PRIVATE WINSHUN_TOPMOST_EXE="$<TARGET_FILE:WinShunTopmost>")
add_dependencies(tst_topmost WinShunTopmost)
set_target_properties(tst_topmost PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_topmost COMMAND tst_topmost)
set_tests_properties(tst_topmost PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.archive (src/archive-plugin): its index of the names inside archives
# (Index), built in again; the reading of archives (libarchive, linked into
# the plugin's program with the C runtime) is asked of WinShunArchive.exe
# itself, on the small archives of fixtures/archives.
qt_add_executable(tst_archive tst_archive.cpp ${PROJECT_SOURCE_DIR}/src/archive-plugin/Index.cpp)
target_include_directories(tst_archive PRIVATE ${PROJECT_SOURCE_DIR}/src/archive-plugin ${PROJECT_SOURCE_DIR}/src/archive-reader
    ${PROJECT_SOURCE_DIR}/src/plugins-common)
target_link_libraries(tst_archive PRIVATE winshun_options Qt6::Test)
target_compile_definitions(tst_archive PRIVATE WINSHUN_ARCHIVE_EXE="$<TARGET_FILE:WinShunArchive>"
    WINSHUN_ARCHIVE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/archives")
add_dependencies(tst_archive WinShunArchive)
set_target_properties(tst_archive PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_archive COMMAND tst_archive)
set_tests_properties(tst_archive PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The preview of archives (GitHub #739): the list the document reader makes of
# what is inside one (WinShunExtract.exe itself, asked through DocExtractor,
# on the small archives of fixtures/archives and some made by the test) and the
# tree the preview shows of it (src/core/ArchiveTree).
qt_add_executable(tst_archivepreview tst_archivepreview.cpp)
target_link_libraries(tst_archivepreview PRIVATE wscore miniz Qt6::Test psapi)
target_compile_definitions(tst_archivepreview PRIVATE WINSHUN_ARCHIVE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/archives")
add_dependencies(tst_archivepreview WinShunExtract)
set_target_properties(tst_archivepreview PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_archivepreview COMMAND tst_archivepreview)
set_tests_properties(tst_archivepreview PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.bookmarks (src/bookmarks-plugin/Bookmarks), built in again: reading
# Bookmarks files, the folder text, percent-decoding, matching, scoring,
# the 50-row cap and the "nothing found" rows.
qt_add_executable(tst_bookmarks tst_bookmarks.cpp ${PROJECT_SOURCE_DIR}/src/bookmarks-plugin/Bookmarks.cpp
    ${PROJECT_SOURCE_DIR}/src/bookmarks-plugin/History.cpp ${PROJECT_SOURCE_DIR}/src/bookmarks-plugin/Firefox.cpp
    ${PROJECT_SOURCE_DIR}/src/core/Pinyin.cpp ${PROJECT_SOURCE_DIR}/src/core/PinyinTable.cpp)
target_include_directories(tst_bookmarks PRIVATE ${PROJECT_SOURCE_DIR}/src/bookmarks-plugin ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_bookmarks PRIVATE winshun_options Qt6::Test winsqlite3)
set_target_properties(tst_bookmarks PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_bookmarks COMMAND tst_bookmarks)
set_tests_properties(tst_bookmarks PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.kill's processes (src/kill-plugin/Processes, GitHub #517), built in
# again: which are listed for the words typed, what a row says, and ending one
# or a tree of processes the test starts itself (in a job ended with it).
qt_add_executable(tst_kill tst_kill.cpp ${PROJECT_SOURCE_DIR}/src/kill-plugin/Processes.cpp)
target_include_directories(tst_kill PRIVATE ${PROJECT_SOURCE_DIR}/src/kill-plugin)
target_link_libraries(tst_kill PRIVATE winshun_options Qt6::Test ntdll dwmapi version)
set_target_properties(tst_kill PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_kill COMMAND tst_kill)
set_tests_properties(tst_kill PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.translate's logic (src/translate-plugin/Translate), built in again:
# the target language, the DeepL and chat requests, reading the answers and
# the services' errors, and the rows in both languages; the production HTTP
# path against local servers that stall before headers or in the body.
qt_add_executable(tst_translate tst_translate.cpp ${PROJECT_SOURCE_DIR}/src/translate-plugin/Translate.cpp ${PROJECT_SOURCE_DIR}/src/translate-plugin/Dictionary.cpp
    ${PROJECT_SOURCE_DIR}/src/translate-plugin/Http.cpp)
add_dependencies(tst_translate WinShunTranslate)
target_include_directories(tst_translate PRIVATE ${PROJECT_SOURCE_DIR}/src/translate-plugin ${PROJECT_SOURCE_DIR}/src/plugins-sdk ${PROJECT_SOURCE_DIR}/src/plugins-common ${PROJECT_SOURCE_DIR}/third_party/miniz)
target_link_libraries(tst_translate PRIVATE winshun_options Qt6::Test Qt6::Network winhttp iphlpapi winsqlite3 miniz)
target_compile_definitions(tst_translate PRIVATE WINSHUN_TRANSLATE_MANIFEST="${PROJECT_SOURCE_DIR}/src/translate-plugin/package/plugin.json")
set_target_properties(tst_translate PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_translate COMMAND tst_translate)
set_tests_properties(tst_translate PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.localmodel's pieces (src/localmodel-plugin, the wslocalmodel
# library), with no model: GGUF files of the test's own, the recommended
# models against the manifest, llama-server's arguments and log, the relay
# on 127.0.0.1 (passed on, refused, answered itself), the engine without a
# model, and a download that breaks off and goes on, against local servers.
qt_add_executable(tst_localmodel tst_localmodel.cpp)
target_include_directories(tst_localmodel PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(tst_localmodel PRIVATE wslocalmodel Qt6::Test)
add_dependencies(tst_localmodel WinShunLocalModel)
target_compile_definitions(tst_localmodel PRIVATE WINSHUN_LOCALMODEL_MANIFEST="${PROJECT_SOURCE_DIR}/src/localmodel-plugin/package/plugin.json"
    WINSHUN_LOCALMODEL_EXE="$<TARGET_FILE:WinShunLocalModel>")
set_target_properties(tst_localmodel PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_localmodel COMMAND tst_localmodel)
set_tests_properties(tst_localmodel PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The backup service (src/app/Backup) as Win顺's tools backup_export and
# backup_restore use it for the cloud backup plugin (GitHub #276), and the
# restore that waits for the parts to be chosen (GitHub #502), on a profile
# in a temporary folder and credentials of the test's own.
qt_add_executable(tst_backupservice tst_backupservice.cpp ${PROJECT_SOURCE_DIR}/src/app/Backup.cpp
    ${PROJECT_SOURCE_DIR}/src/app/BackupFiles.cpp ${PROJECT_SOURCE_DIR}/src/app/BackupSecrets.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp)
# Backup.h is a QML element: QtQml's headers for the macros, not the module
# (linking it has CMake scan this target for QML imports, of which it has none).
target_include_directories(tst_backupservice PRIVATE ${PROJECT_SOURCE_DIR}/src/app
    $<TARGET_PROPERTY:Qt6::Qml,INTERFACE_INCLUDE_DIRECTORIES>)
target_link_libraries(tst_backupservice PRIVATE wscore miniz Qt6::Gui Qt6::Test advapi32 bcrypt)
set_target_properties(tst_backupservice PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_backupservice COMMAND tst_backupservice)
set_tests_properties(tst_backupservice PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 多台电脑同步 (src/app/SettingsSync): two profiles in temporary folders, with
# real settings and favorites, through a shared folder and the plugin's tools.
qt_add_executable(tst_settingssync tst_settingssync.cpp ${PROJECT_SOURCE_DIR}/src/app/SettingsSync.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SettingsSyncFiles.cpp ${PROJECT_SOURCE_DIR}/src/app/BackupFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp)
target_include_directories(tst_settingssync PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_settingssync PRIVATE wscore miniz Qt6::Gui Qt6::Test)
set_target_properties(tst_settingssync PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_settingssync COMMAND tst_settingssync)
set_tests_properties(tst_settingssync PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# winshun.cloudbackup (src/cloudbackup-plugin, GitHub #276), built in again:
# the backups' names, WebDAV and GitHub against a local server that keeps the
# files in memory, and WinShunCloudBackup.exe over its protocol with the test
# as Win顺 (backup_export, backup_restore from the plugin's worker thread).
qt_add_executable(tst_cloudbackup tst_cloudbackup.cpp ${PROJECT_SOURCE_DIR}/src/cloudbackup-plugin/Cloud.cpp
    ${PROJECT_SOURCE_DIR}/src/cloudbackup-plugin/Http.cpp)
add_dependencies(tst_cloudbackup WinShunCloudBackup)
target_include_directories(tst_cloudbackup PRIVATE ${PROJECT_SOURCE_DIR}/src/cloudbackup-plugin ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(tst_cloudbackup PRIVATE winshun_options Qt6::Test Qt6::Network winhttp)
set_target_properties(tst_cloudbackup PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_cloudbackup COMMAND tst_cloudbackup)
set_tests_properties(tst_cloudbackup PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The plugin system (src/plugin): manifests, items, zero-code, the catalog,
# and plugin processes started through the runner WinShunPluginHost.exe,
# played by plugin_fake.exe (no Qt, as a plugin would be); both paths are
# told to the test.
add_executable(plugin_fake plugin_fake.cpp)
target_link_libraries(plugin_fake PRIVATE wsplugin_lite)
set_target_properties(plugin_fake PROPERTIES AUTOMOC OFF MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_executable(sdk_settings_demo sdk_settings_demo.cpp)
target_include_directories(sdk_settings_demo PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(sdk_settings_demo PRIVATE winshun_options)
set_target_properties(sdk_settings_demo PROPERTIES AUTOMOC OFF WIN32_EXECUTABLE FALSE
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
qt_add_executable(tst_pluginsdk tst_pluginsdk.cpp)
target_include_directories(tst_pluginsdk PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(tst_pluginsdk PRIVATE winshun_options Qt6::Test)
target_compile_definitions(tst_pluginsdk PRIVATE WINSHUN_SDK_SETTINGS_DEMO="$<TARGET_FILE:sdk_settings_demo>")
add_dependencies(tst_pluginsdk sdk_settings_demo)
set_target_properties(tst_pluginsdk PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
qt_add_executable(tst_plugin tst_plugin.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/Power.cpp # Power: the power tool, with the test's performer
    ${PROJECT_SOURCE_DIR}/src/app/platform/SelectedText.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/ComWorker.cpp # the selected_text tool
    ${PROJECT_SOURCE_DIR}/src/app/platform/ScintillaText.cpp) # ... and a Scintilla editor's selection
qt_add_executable(plugin_qt plugin_qt.cpp)
target_link_libraries(plugin_qt PRIVATE winshun_options Qt6::Quick)
set_target_properties(plugin_qt PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
set(shared_qt_dir "${CMAKE_CURRENT_BINARY_DIR}/shared-qt-runtime")
add_custom_command(OUTPUT "${shared_qt_dir}/deployed.stamp"
    COMMAND Qt6::windeployqt --dir "${shared_qt_dir}" --qmldir "${PROJECT_SOURCE_DIR}/src/app/qml"
        --no-translations --no-compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw
        --include-plugins qoffscreen $<IF:$<CONFIG:Debug>,--debug,--release> "$<TARGET_FILE:plugin_qt>"
    COMMAND ${CMAKE_COMMAND} -E touch "${shared_qt_dir}/deployed.stamp"
    DEPENDS plugin_qt
    VERBATIM)
add_custom_target(tst_plugin_qt_runtime DEPENDS "${shared_qt_dir}/deployed.stamp")
target_compile_definitions(tst_plugin PRIVATE WINSHUN_PLUGIN_QT="$<TARGET_FILE:plugin_qt>" WINSHUN_SHARED_QT_DIR="${shared_qt_dir}")
add_dependencies(tst_plugin tst_plugin_qt_runtime)
add_test(NAME tst_puresearch COMMAND $<TARGET_FILE:WinShun>
    --preview-results "${CMAKE_CURRENT_BINARY_DIR}/pure-search" --pure-search --renderer d3d11 --scale 1.5)
add_test(NAME tst_pluginreviewsettings COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/plugin-review-settings" --plugin-review-settings --renderer d3d11 --scale 1.5)
add_test(NAME tst_plugingallerysettings COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/plugin-gallery-settings" --plugin-gallery-settings --renderer d3d11 --scale 1.5)
set_tests_properties(tst_puresearch tst_pluginreviewsettings tst_plugingallerysettings PROPERTIES RUN_SERIAL TRUE TIMEOUT 90
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
target_include_directories(tst_plugin PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_plugin PRIVATE wsplugin miniz Qt6::Test advapi32 powrprof) # miniz: the test writes zips to install; the others: Power
target_compile_definitions(tst_plugin PRIVATE
    WINSHUN_PLUGIN_HOST="$<TARGET_FILE:WinShunPluginHost>"
    WINSHUN_PLUGIN_FAKE="$<TARGET_FILE:plugin_fake>"
    WINSHUN_TEST_PLUGINS="${CMAKE_CURRENT_SOURCE_DIR}/plugins"
    WINSHUN_SOURCE_PLUGINS="${PROJECT_SOURCE_DIR}/plugins"
    WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_dependencies(tst_plugin WinShunPluginHost plugin_fake)

add_test(NAME tst_core COMMAND tst_core)
add_test(NAME tst_service COMMAND tst_service)
add_test(NAME tst_keylistener COMMAND tst_keylistener)
add_test(NAME tst_clipboard COMMAND tst_clipboard)
add_test(NAME tst_favorites COMMAND tst_favorites)
add_test(NAME tst_commandlaunch COMMAND tst_commandlaunch)
set_tests_properties(tst_commandlaunch PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_winshunuri COMMAND tst_winshunuri)
set_tests_properties(tst_winshunuri PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
add_test(NAME tst_color COMMAND tst_color)
add_test(NAME tst_elide COMMAND tst_elide)
add_test(NAME tst_savedfile COMMAND tst_savedfile)
add_test(NAME tst_savedue COMMAND tst_savedue)
add_test(NAME tst_placement COMMAND tst_placement)
add_test(NAME tst_dragout COMMAND tst_dragout)
add_test(NAME tst_siteicon COMMAND tst_siteicon)
add_test(NAME tst_backup COMMAND tst_backup)
add_test(NAME tst_ocr COMMAND tst_ocr)
add_test(NAME tst_tools COMMAND tst_tools)
add_test(NAME tst_semantic COMMAND tst_semantic)
add_test(NAME tst_mcp COMMAND tst_mcp)
add_test(NAME tst_cli COMMAND tst_cli)
add_test(NAME tst_plugin COMMAND tst_plugin -o -,txt)
add_test(NAME tst_pluginsdk COMMAND tst_pluginsdk -o -,txt)
set_tests_properties(tst_pluginsdk PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# The Python SDK (src/plugins-sdk/winshun.py), driven over its pipes as Win顺
# drives a resident plugin; left out where the build finds no Python.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME tst_pysdk COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/tst_pysdk.py
        ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
    # The repository's rules that need no build (tools/check_repo.py), and that each of them catches something.
    add_test(NAME check_repo COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tools/check_repo.py)
    add_test(NAME tst_check_repo COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tst_check_repo.py)
endif()
# Importing clipboard history (Ditto, text, CSV): the reader with a real store.
qt_add_executable(tst_clipimport tst_clipimport.cpp ${PROJECT_SOURCE_DIR}/src/app/ClipImport.cpp
    ${PROJECT_SOURCE_DIR}/src/app/CopyQFiles.cpp ${PROJECT_SOURCE_DIR}/src/app/ClipImage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipImportJob.cpp)
target_include_directories(tst_clipimport PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipimport PRIVATE wscore Qt6::Gui Qt6::Test)
target_compile_definitions(tst_clipimport PRIVATE WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME tst_clipimport COMMAND tst_clipimport)
set_tests_properties(tst_clipimport PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# Backing the clipboard history up and restoring it: a real store through a
# zip and into another's place; what is no backup turned away.
qt_add_executable(tst_clipbackup tst_clipbackup.cpp ${PROJECT_SOURCE_DIR}/src/app/ClipBackupFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/BackupFiles.cpp)
target_include_directories(tst_clipbackup PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipbackup PRIVATE wscore miniz Qt6::Gui Qt6::Test)
add_test(NAME tst_clipbackup COMMAND tst_clipbackup)
set_tests_properties(tst_clipbackup PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# A native file picker, enabled explicitly with WINSHUN_TEST_NATIVE_DIALOG=1.
qt_add_executable(tst_filepaste tst_filepaste.cpp ${PROJECT_SOURCE_DIR}/src/app/ClipFiles.cpp
    ${file_dialog_backend})
target_include_directories(tst_filepaste PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_filepaste PRIVATE wscore Qt6::Test)
set_target_properties(tst_filepaste PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_filepaste COMMAND tst_filepaste)
set_tests_properties(tst_filepaste PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Image exports and upload file names, with a real store and Shell data object.
qt_add_executable(tst_clipfiles tst_clipfiles.cpp ${PROJECT_SOURCE_DIR}/src/app/ClipFiles.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/DragOut.cpp)
target_include_directories(tst_clipfiles PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipfiles PRIVATE wscore Qt6::Gui Qt6::Test)
set_target_properties(tst_clipfiles PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_clipfiles COMMAND tst_clipfiles)
set_tests_properties(tst_clipfiles PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# picture_edit: a plugin's picture lent to the annotation editor and written back.
qt_add_executable(tst_pictureedits tst_pictureedits.cpp ${PROJECT_SOURCE_DIR}/src/app/PictureEdits.cpp)
target_include_directories(tst_pictureedits PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_pictureedits PRIVATE Qt6::Gui Qt6::Test)
set_target_properties(tst_pictureedits PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_pictureedits COMMAND tst_pictureedits)
set_tests_properties(tst_pictureedits PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Picking the whole clipboard list (Ctrl+A, delete all): ClipModel with a real store.
qt_add_executable(tst_clipselect tst_clipselect.cpp ${PROJECT_SOURCE_DIR}/src/app/ClipModel.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipThumbnailProvider.cpp ${PROJECT_SOURCE_DIR}/src/app/PictureFile.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ColorText.cpp)
target_include_directories(tst_clipselect PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipselect PRIVATE wscore Qt6::Quick Qt6::Test ole32 windowscodecs)
set_target_properties(tst_clipselect PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_clipselect COMMAND tst_clipselect)
set_tests_properties(tst_clipselect PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# Let ctest find the Qt DLLs without a deploy step.
set_tests_properties(tst_core tst_service tst_keylistener tst_clipboard tst_favorites tst_backup tst_color tst_elide tst_savedfile tst_savedue tst_placement tst_dragout tst_siteicon tst_ocr tst_tools tst_semantic tst_mcp tst_cli tst_plugin PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The in-app update (Updater): the update service's answer, downloads from
# mirrors then GitHub checked by size and SHA-256 (a fake server on
# 127.0.0.1), the version resource, unpacking a portable zip safely, and
# WinShunUpdate.exe's swap of a portable copy's files (data kept, rolled back),
# and a whole run of it: the new version started, also one that asks for
# administrator rights (GitHub #274).
qt_add_executable(tst_updater tst_updater.cpp ${PROJECT_SOURCE_DIR}/src/app/UpdatePackage.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp ${PROJECT_SOURCE_DIR}/src/updater/Swap.cpp)
target_include_directories(tst_updater PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/updater)
target_link_libraries(tst_updater PRIVATE wscore miniz Qt6::Test version winhttp ws2_32)
# WinShun.exe as the helper sees it, for its whole run (tst_updater_fakeapp.cpp);
# no Qt and the C runtime linked in, so that a copy runs from any folder.
add_executable(tst_updater_fakeapp WIN32 tst_updater_fakeapp.cpp)
target_link_libraries(tst_updater_fakeapp PRIVATE winshun_options)
set_target_properties(tst_updater_fakeapp PROPERTIES AUTOMOC OFF MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(tst_updater PRIVATE WINSHUN_UPDATE_EXE="$<TARGET_FILE:WinShunUpdate>"
    WINSHUN_FAKE_APP_EXE="$<TARGET_FILE:tst_updater_fakeapp>")
set_target_properties(tst_updater PROPERTIES WIN32_EXECUTABLE FALSE)
add_dependencies(tst_updater WinShunUpdate tst_updater_fakeapp)
add_test(NAME tst_updater COMMAND tst_updater)
set_tests_properties(tst_updater PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The tray icon's update badge (platform/TrayBadge): red dot + transparent cutout across DPIs.
qt_add_executable(tst_traybadge tst_traybadge.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/TrayBadge.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/MonoLogo.cpp)
target_include_directories(tst_traybadge PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_traybadge PRIVATE WINSHUN_APP_ICO="${PROJECT_SOURCE_DIR}/resources/app.ico")
target_link_libraries(tst_traybadge PRIVATE winshun_options Qt6::Gui Qt6::Test advapi32 user32)
set_target_properties(tst_traybadge PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_traybadge COMMAND tst_traybadge)
set_tests_properties(tst_traybadge PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Delta updates (app/UpdateDelta): made with the release tool's code, applied
# with Win顺's, and refused cleanly when anything does not fit.
qt_add_executable(tst_updatedelta tst_updatedelta.cpp ${PROJECT_SOURCE_DIR}/src/app/UpdateDelta.cpp
    ${PROJECT_SOURCE_DIR}/src/app/UpdateDeltaMake.cpp ${PROJECT_SOURCE_DIR}/src/app/UpdatePackage.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Http.cpp)
target_include_directories(tst_updatedelta PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_updatedelta PRIVATE wscore miniz zstd_full Qt6::Test version winhttp ws2_32)
set_target_properties(tst_updatedelta PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_updatedelta COMMAND tst_updatedelta)
set_tests_properties(tst_updatedelta PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# A Scoop install (core/ScoopInstall): detection, the stable "current" path
# (real directory junctions), and bucket/winshun.json.
qt_add_executable(tst_scoopinstall tst_scoopinstall.cpp)
target_include_directories(tst_scoopinstall PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_scoopinstall PRIVATE wscore Qt6::Test)
target_compile_definitions(tst_scoopinstall PRIVATE WINSHUN_BUCKET_MANIFEST="${PROJECT_SOURCE_DIR}/bucket/winshun.json")
set_target_properties(tst_scoopinstall PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_scoopinstall COMMAND tst_scoopinstall)
set_tests_properties(tst_scoopinstall PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Clipboard pinning: real native formats on a private window station, WIC
# file decoding, asynchronous provenance and physical multi-monitor placement.
# The history's watcher and winshun.sync's (ClipboardWin) on the same station.
qt_add_executable(tst_pinclipboard tst_pinclipboard.cpp
    ${PROJECT_SOURCE_DIR}/src/capture-plugin/PinImage.cpp
    ${PROJECT_SOURCE_DIR}/src/capture-plugin/FileClip.cpp
    ${PROJECT_SOURCE_DIR}/src/app/PictureFile.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ClipImage.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/ClipboardWatcher.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Paster.cpp
    ${PROJECT_SOURCE_DIR}/src/sync-plugin/ClipboardWin.cpp)
target_include_directories(tst_pinclipboard PRIVATE ${PROJECT_SOURCE_DIR}/src/capture-plugin ${PROJECT_SOURCE_DIR}/src/capture ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_pinclipboard PRIVATE WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(tst_pinclipboard PRIVATE wscore wscapture wsshunsync Qt6::Gui Qt6::Test user32 gdi32 shell32 shcore ole32 windowscodecs version)
set_target_properties(tst_pinclipboard PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_pinclipboard COMMAND tst_pinclipboard -o -,txt)
set_tests_properties(tst_pinclipboard PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_FORCE_STDERR_LOGGING=1"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# GitHub #609: the real display process (its window never shown) and a
# history of 20,000 entries: only the list's top and the rows around the view
# are sent, and going to the end brings those rows.
add_test(NAME tst_clipboarddisplayrows COMMAND $<TARGET_FILE:WinShun>
    --preview-settings "${CMAKE_CURRENT_BINARY_DIR}/clipboard-display-rows" --clipboard-display-rows --clip-count 20000 --renderer d3d11)
set_tests_properties(tst_clipboarddisplayrows PROPERTIES RUN_SERIAL TRUE TIMEOUT 180
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The cross-process clipboard view rejects malformed/unbounded UI frames. Its list holds some of
# the rows only (DisplayRows).
qt_add_executable(tst_clipboarddisplay tst_clipboarddisplay.cpp
    ${PROJECT_SOURCE_DIR}/src/app/DisplayProfile.cpp
    ${PROJECT_SOURCE_DIR}/src/app/DisplayRows.cpp ${PROJECT_SOURCE_DIR}/src/app/DisplayRows.h)
target_include_directories(tst_clipboarddisplay PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipboarddisplay PRIVATE winshun_options Qt6::Core Qt6::Gui Qt6::Test)
add_test(NAME tst_clipboarddisplay COMMAND tst_clipboarddisplay)
set_tests_properties(tst_clipboarddisplay PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The capture's key map (src/capture/CaptureKeys.h): defaults, the settings text,
# matching, and which keys a user may give to which action (#187).
qt_add_executable(tst_capturekeys tst_capturekeys.cpp)
target_include_directories(tst_capturekeys PRIVATE ${PROJECT_SOURCE_DIR}/src/capture)
target_link_libraries(tst_capturekeys PRIVATE Qt6::Gui Qt6::Test)
set_target_properties(tst_capturekeys PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_capturekeys COMMAND tst_capturekeys -o -,txt)
set_tests_properties(tst_capturekeys PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Customizable clipboard panel shortcuts (#530): defaults, parsing, shifted
# matching, validation rules, virtual-key conversion, and INI persistence.
qt_add_executable(tst_clipboardkeys tst_clipboardkeys.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Settings.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/IniStore.cpp)
target_include_directories(tst_clipboardkeys PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_clipboardkeys PRIVATE wscore Qt6::Gui Qt6::Test)
set_target_properties(tst_clipboardkeys PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_clipboardkeys COMMAND tst_clipboardkeys -o -,txt)
set_tests_properties(tst_clipboardkeys PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# PrtScn taken from the Snipping Tool and kept (#322, src/capture/PrintScreen and
# the registry watch the screenshot plugin keeps it with): on a key of its own
# under HKCU\Software\WinShunTest, never the real Control Panel\Keyboard.
qt_add_executable(tst_printscreen tst_printscreen.cpp ${PROJECT_SOURCE_DIR}/src/app/platform/RegistryWatch.cpp)
target_include_directories(tst_printscreen PRIVATE ${PROJECT_SOURCE_DIR}/src/app/platform ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_printscreen PRIVATE wscapture Qt6::Core Qt6::Test advapi32 user32)
set_target_properties(tst_printscreen PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_printscreen COMMAND tst_printscreen -o -,txt)
set_tests_properties(tst_printscreen PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Browser-like Back/Forward history, WindowFrame XButton/WM_APPCOMMAND routing,
# and boundary-overscroll tab switching (src/app/SettingsNavigation.*).
qt_add_executable(tst_settingsnav tst_settingsnav.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SettingsNavigation.cpp
    ${PROJECT_SOURCE_DIR}/src/app/WindowFrame.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_settingsnav PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_compile_definitions(tst_settingsnav PRIVATE WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
target_link_libraries(tst_settingsnav PRIVATE wscore winshun_options Qt6::Quick Qt6::Test comctl32 dwmapi gdi32 ole32 shell32 user32)
set_target_properties(tst_settingsnav PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_settingsnav COMMAND tst_settingsnav -o -,txt)
set_tests_properties(tst_settingsnav PROPERTIES
    ENVIRONMENT "QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

# Pin history cycling (#446): recall ordering, edit/close refresh, PNG compression
# generation guard, eviction, and rendering on-disk CaptureHistory shots.
qt_add_executable(tst_pinhistory tst_pinhistory.cpp)
target_link_libraries(tst_pinhistory PRIVATE wscapture Qt6::Test)
set_target_properties(tst_pinhistory PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_pinhistory COMMAND tst_pinhistory -o -,txt)
set_tests_properties(tst_pinhistory PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# 晾衣绳 (src/capture/Clothesline): where the pictures hang, when the line comes
# down and goes back, and what hangs with its files (only its own are deleted).
qt_add_executable(tst_clothesline tst_clothesline.cpp)
target_link_libraries(tst_clothesline PRIVATE wscapture Qt6::Test)
set_target_properties(tst_clothesline PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_clothesline COMMAND tst_clothesline -o -,txt)
set_tests_properties(tst_clothesline PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Pin groups (#451): pure group store CRUD/cycling/JSON serialization plus real
# PinManager visibility switching, moving, non-destructive deletion, and closeOthers.
qt_add_executable(tst_pingroups tst_pingroups.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinManager.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinWindow.cpp)
target_include_directories(tst_pingroups PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_pingroups PRIVATE wscapture Qt6::Test dwmapi gdi32 imm32 shcore user32)
set_target_properties(tst_pingroups PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_pingroups COMMAND tst_pingroups -o -,txt)
set_tests_properties(tst_pingroups PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The pins come back after a restart (#629, src/capture/PinKeep): the folder
# and its list (only its own files are deleted), the files' round trip, where
# a pin goes when its monitor is gone, and the real PinManager keeping pins
# as they change and bringing them back without the focus.
qt_add_executable(tst_pinkeep tst_pinkeep.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinManager.cpp
    ${PROJECT_SOURCE_DIR}/src/capture/PinWindow.cpp)
target_include_directories(tst_pinkeep PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_pinkeep PRIVATE wscapture Qt6::Test dwmapi gdi32 imm32 shcore user32)
set_target_properties(tst_pinkeep PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_pinkeep COMMAND tst_pinkeep -o -,txt)
set_tests_properties(tst_pinkeep PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Save-back image writing (#427) and PDF export: format filter, atomic
# PNG/JPEG/BMP/TIFF/PDF encoding, multi-page slicing, and read-only protection.
qt_add_executable(tst_picturewrite tst_picturewrite.cpp ${PROJECT_SOURCE_DIR}/src/app/PictureFile.cpp)
target_include_directories(tst_picturewrite PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_picturewrite PRIVATE wscapture wsextract pdfium Qt6::Test ole32 windowscodecs)
set_target_properties(tst_picturewrite PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_picturewrite COMMAND tst_picturewrite -o -,txt)
set_tests_properties(tst_picturewrite PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Dialog search bar suggestion sources (#438): selective source filtering,
# deduplication, folder-picker gating, and all-off blocking focus and Down.
qt_add_executable(tst_dialogbarsuggestions tst_dialogbarsuggestions.cpp)
target_include_directories(tst_dialogbarsuggestions PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_dialogbarsuggestions PRIVATE wscore Qt6::Test)
set_target_properties(tst_dialogbarsuggestions PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_dialogbarsuggestions COMMAND tst_dialogbarsuggestions -o -,txt)
set_tests_properties(tst_dialogbarsuggestions PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# The frame over the file selected in File Explorer: its line alone, at
# every scale, nothing drawn over the file's name (#556).
qt_add_executable(tst_selectionmark tst_selectionmark.cpp)
target_include_directories(tst_selectionmark PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_selectionmark PRIVATE Qt6::Gui Qt6::Test)
set_target_properties(tst_selectionmark PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_selectionmark COMMAND tst_selectionmark -o -,txt)
set_tests_properties(tst_selectionmark PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Which file manager folder a file dialog goes to (Ctrl+G, by itself): the
# window used last first, minimized or in the tray too (#561), and the next
# one when Ctrl+G is pressed again (#553).
qt_add_executable(tst_jumptargets tst_jumptargets.cpp)
target_include_directories(tst_jumptargets PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_jumptargets PRIVATE wscore Qt6::Test)
set_target_properties(tst_jumptargets PROPERTIES WIN32_EXECUTABLE FALSE)
add_test(NAME tst_jumptargets COMMAND tst_jumptargets -o -,txt)
set_tests_properties(tst_jumptargets PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

# Host-rendered plugin UI (PluginUiSpec, PluginUiManager, native QML controls,
# and end-to-end Python SDK round trip through WinShunPluginHost).
set(pluginui_app_dir "${PROJECT_SOURCE_DIR}/src/app")
set(pluginui_qml)
foreach(name IN ITEMS Theme Hook UiScale WindowEdge TitleBar FlatButton FocusRing InputBox Caret ToggleSwitch ToggleGlow
    ChoiceBox ComboPopup SettingSlider PageTabs Glyph GlyphFont Tag HoverTip HoverTipBody HoverTipWindow DropMenu ListScrollBar ListWheelScroll
    ScrollPixelAlignment PluginReport PluginUiWindow PluginUiSlot PluginUiNode PluginUiList PluginUiSplit PluginUiCode)
    list(APPEND pluginui_qml "${pluginui_app_dir}/qml/${name}.qml")
endforeach()
foreach(file IN LISTS pluginui_qml)
    get_filename_component(name "${file}" NAME)
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
endforeach()
set_source_files_properties("${pluginui_app_dir}/qml/Theme.qml" PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
file(GLOB pluginui_theme_qml CONFIGURE_DEPENDS "${pluginui_app_dir}/qml/themes/*/*.qml")
foreach(file IN LISTS pluginui_theme_qml)
    file(RELATIVE_PATH alias "${pluginui_app_dir}/qml" "${file}")
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${alias}" QT_QML_SKIP_QMLDIR_ENTRY TRUE)
endforeach()
list(APPEND pluginui_qml ${pluginui_theme_qml})
file(GLOB pluginui_theme_images CONFIGURE_DEPENDS "${pluginui_app_dir}/qml/themes/*/*.png")
foreach(file IN LISTS pluginui_theme_images)
    file(RELATIVE_PATH alias "${pluginui_app_dir}/qml" "${file}")
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${alias}")
endforeach()

qt_add_executable(tst_pluginui tst_pluginui.cpp
    ${pluginui_app_dir}/Phosphor.cpp ${pluginui_app_dir}/Phosphor.h
    ${pluginui_app_dir}/platform/WindowEffects.cpp ${pluginui_app_dir}/platform/WindowEffects.h
    ${pluginui_app_dir}/platform/Foreground.cpp ${pluginui_app_dir}/platform/Foreground.h
    ${pluginui_app_dir}/platform/DragOut.cpp ${pluginui_app_dir}/platform/DragOut.h
    ${pluginui_app_dir}/platform/ShellDialogs.cpp
    ${pluginui_app_dir}/platform/IniStore.cpp ${pluginui_app_dir}/platform/IniStore.h)
qt_add_qml_module(tst_pluginui
    URI WinShun
    VERSION 1.0
    NO_PLUGIN
    NO_IMPORT_SCAN
    NO_GENERATE_EXTRA_QMLDIRS
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tst_pluginui_qml/WinShun"
    QML_FILES ${pluginui_qml}
    RESOURCES ${pluginui_theme_images}
    SOURCES
        ${pluginui_app_dir}/PluginUiManager.cpp ${pluginui_app_dir}/PluginUiManager.h
        ${pluginui_app_dir}/SystemTheme.cpp ${pluginui_app_dir}/SystemTheme.h
        ${pluginui_app_dir}/PhosphorGlyph.cpp ${pluginui_app_dir}/PhosphorGlyph.h
        ${pluginui_app_dir}/StyleHook.cpp ${pluginui_app_dir}/StyleHook.h
        ${pluginui_app_dir}/WindowFrame.cpp ${pluginui_app_dir}/WindowFrame.h
        ${pluginui_app_dir}/SavedWindowSize.cpp ${pluginui_app_dir}/SavedWindowSize.h)
qt_add_resources(tst_pluginui "pluginui_phosphor"
    PREFIX /fonts
    BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf"
          "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")
target_include_directories(tst_pluginui PRIVATE ${pluginui_app_dir})
target_compile_definitions(tst_pluginui PRIVATE
    WINSHUN_PLUGIN_HOST="$<TARGET_FILE:WinShunPluginHost>"
    WINSHUN_PY_SDK_FILE="${PROJECT_SOURCE_DIR}/src/plugins-sdk/winshun.py")
target_link_libraries(tst_pluginui PRIVATE wsplugin wscore Qt6::Quick Qt6::Test
    advapi32 comctl32 dwmapi gdi32 imm32 ole32 oleaut32 shell32 shcore shlwapi user32 uxtheme)
add_dependencies(tst_pluginui WinShunPluginHost)
set_target_properties(tst_pluginui PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_pluginui COMMAND tst_pluginui -o -,txt)
set_tests_properties(tst_pluginui PROPERTIES
    ENVIRONMENT "QT_QUICK_BACKEND=software"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")
