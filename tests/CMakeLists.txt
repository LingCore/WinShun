find_package(Qt6 6.8 REQUIRED COMPONENTS Test QuickTest)

# winshun_test(<tst_name> [SOURCES <file>...] [INCLUDES <folder>...] [LIBRARIES <library>...] [DEFINITIONS <name=value>...]
#     [DEPENDS <target>...] [ARGUMENTS <argument>...] [PROPERTIES <test property> <value>...])
#
# A test program of <tst_name>.cpp, run as it is. SOURCES and INCLUDES are looked for under src/; the repository is
# WS_SOURCE_DIR to it (QFINDTESTDATA does not find a folder with a Chinese name).
# More than that is added to the target or the test as usual.
function(winshun_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCES;INCLUDES;LIBRARIES;DEFINITIONS;DEPENDS;ARGUMENTS;PROPERTIES")
    foreach(list IN ITEMS arg_SOURCES arg_INCLUDES)
        set(absolute "")
        foreach(entry IN LISTS ${list})
            cmake_path(ABSOLUTE_PATH entry BASE_DIRECTORY "${PROJECT_SOURCE_DIR}/src")
            list(APPEND absolute "${entry}")
        endforeach()
        set(${list} "${absolute}")
    endforeach()
    qt_add_executable(${name} ${name}.cpp ${arg_SOURCES})
    target_include_directories(${name} PRIVATE ${arg_INCLUDES})
    target_link_libraries(${name} PRIVATE winshun_options ${arg_LIBRARIES} Qt6::Test)
    target_compile_definitions(${name} PRIVATE WS_SOURCE_DIR="${PROJECT_SOURCE_DIR}" ${arg_DEFINITIONS})
    set_target_properties(${name} PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
    if(arg_DEPENDS)
        add_dependencies(${name} ${arg_DEPENDS})
    endif()
    add_test(NAME ${name} COMMAND ${name} ${arg_ARGUMENTS})
    if(arg_PROPERTIES)
        set_tests_properties(${name} PROPERTIES ${arg_PROPERTIES})
    endif()
endfunction()

# winshun_app_test(<tst_name> <seconds at most> <mode> <argument>...)
#
# WinShun.exe itself with a preview or a probe (src/app/probes), in a folder of its own name.
function(winshun_app_test name seconds mode)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    if(mode STREQUAL "--preview-plugins") # writes the one picture
        string(APPEND output ".png")
    endif()
    add_test(NAME ${name} COMMAND WinShun ${mode} "${output}" ${ARGN})
    set_tests_properties(${name} PROPERTIES TIMEOUT ${seconds})
endfunction()

winshun_test(tst_windowsearch SOURCES app/platform/WindowSearch.cpp INCLUDES app LIBRARIES wscore user32 dwmapi)

winshun_test(tst_queryhistory LIBRARIES wscore)
winshun_test(tst_seasonaltheme LIBRARIES wscore)
winshun_test(tst_startup SOURCES app/UiFont.cpp app/platform/ReadAhead.cpp INCLUDES app LIBRARIES wscore Qt6::Gui dwrite gdi32 user32)
# The programs kept in the notification area, listed in 应用 › 运行 (GitHub #738).
winshun_test(tst_trayprograms LIBRARIES wscore)
winshun_test(tst_pluginreadme SOURCES app/PluginReadme.cpp INCLUDES app LIBRARIES wscore Qt6::Gui)
# Paths and names garbled by UTF-8 read in the ANSI code page, undone (GitHub #346).
winshun_test(tst_mojibake LIBRARIES wscore)
# No mojibake: text files are UTF-8, PowerShell scripts with Chinese carry a
# BOM, and only listed sources meet the ANSI / OEM code page.
winshun_test(tst_encoding LIBRARIES Qt6::Core)
winshun_test(tst_clockreport SOURCES plugin/runner/Json.cpp INCLUDES . ../tools/clockreport)
# Exercise the same embedded catalogs as the application and plugin processes.
winshun_test(tst_uilanguage INCLUDES app LIBRARIES Qt6::Core)
foreach(catalog IN ITEMS app/i18n/winshun capture-plugin/i18n/capture devtools-plugin/i18n/devtools
        gestures-plugin/editor/i18n/gestures modelview-plugin/i18n/models ocr-search-plugin/i18n/ocr-search)
    get_filename_component(name "${catalog}" NAME)
    winshun_translations(tst_uilanguage "test_${name}" "../src/${catalog}")
endforeach()

# No QML-written type in a QML function's signature: an argument typed so is
# null once a second engine (the settings window's) has loaded that type.
winshun_test(tst_qmlsignatures LIBRARIES Qt6::Core)

winshun_test(tst_paster SOURCES app/platform/Paster.cpp app/platform/Foreground.cpp INCLUDES app core LIBRARIES user32 comctl32 ole32 uiautomationcore)

# The paste the index service presses in an administrator's window (GitHub
# #277): the keys, and the request (its live part needs the elevated harness).
winshun_test(tst_servicepaste SOURCES app/platform/ServicePaste.cpp INCLUDES app core LIBRARIES wscore user32)

# The request that takes an administrator's file dialog to a folder (GitHub
# #104, #143): with no service; its live part needs the elevated harness.
winshun_test(tst_servicedialognav SOURCES app/platform/ServiceDialogNav.cpp INCLUDES app core LIBRARIES wscore user32)

winshun_test(tst_pluginhotkeys
    SOURCES app/platform/PluginHotkeys.cpp app/platform/PlainHotkeys.cpp
    INCLUDES app core
    LIBRARIES user32
    PROPERTIES RESOURCE_LOCK hotkeys)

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
winshun_test(tst_devtools
    SOURCES devtools-plugin/JsonTree.cpp devtools-plugin/JsonTool.cpp
    LIBRARIES wsdevtools wsplugin Qt6::Gui Qt6::QmlIntegration
    DEFINITIONS WINSHUN_DEVTOOLS_MANIFEST="${CMAKE_BINARY_DIR}/generated/winshun.devtools.json")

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
winshun_test(tst_modelview
    SOURCES modelview-plugin/ModelTool.cpp modelview-plugin/ModelTool.h
    LIBRARIES wsmodelview wsplugin Qt6::QmlIntegration advapi32
    DEFINITIONS WS_MODELVIEW_FIXTURE="${PROJECT_SOURCE_DIR}/src/modelview-plugin/tests/data/cube.fbx"
                WS_MODELS_EXE="$<TARGET_FILE:WinShunModels>" WS_MODELS_APP_DIR="${models_app_dir}"
                WS_MODELS_MANIFEST="${CMAKE_BINARY_DIR}/generated/winshun.models.json"
    DEPENDS tst_modelview_app WinShunModels)

# winshun.media: MP4/hvcC/LPCM/WAV container probe, plugin manifest, and
# isolated FFmpeg fallback decoding (Sony 10-bit 4:2:2 HEVC + LPCM MP4, 32-bit float WAV, damaged files).
winshun_test(tst_mediapreview
    SOURCES app/MediaProbe.cpp app/MediaProbe.h app/MediaDecoderClient.cpp app/MediaDecoderClient.h
    INCLUDES app plugins-common
    LIBRARIES wsplugin Qt6::Gui
    DEFINITIONS WS_MEDIA_MANIFEST="${CMAKE_BINARY_DIR}/generated/winshun.media.json"
                WS_MEDIA_HELPER_EXE="$<TARGET_FILE:WinShunMediaDecode>"
    DEPENDS WinShunMediaDecode
    PROPERTIES TIMEOUT 90)

winshun_test(tst_ocrsearch
    LIBRARIES wsocrsearch wsplugin miniz
    DEFINITIONS WINSHUN_OCR_MANIFEST="${CMAKE_BINARY_DIR}/generated/winshun.ocr-search.json" WINSHUN_OCR_APP_DIR="${ocr_app_dir}"
                WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
    DEPENDS WinShunOcrSearch WinShunOcrSearchApp WinShunPluginHost tst_ocrsearch_app
    PROPERTIES TIMEOUT 180)

winshun_test(tst_contentdetails
    SOURCES app/platform/ContentReportPrint.cpp app/ContentTable.cpp app/ContentTable.h
    INCLUDES app extract
    LIBRARIES wscore wsextract miniz Qt6::Gui Qt6::Qml comdlg32 gdi32 ole32
    PROPERTIES TIMEOUT 90 ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1")
winshun_app_test(tst_contentpane 120 --preview-results --content-pane --renderer d3d11)
winshun_app_test(tst_spreadsheetpreview 60 --preview-results --spreadsheet-preview --renderer d3d11 --russian --size roomy --width 580)
winshun_app_test(tst_hexpreviewui 60 --preview-results --hex-preview --renderer d3d11)
winshun_app_test(tst_designpreview 45 --preview-results --design-preview "${CMAKE_BINARY_DIR}/generated/winshun.design.json" --renderer d3d11 --narrow)
winshun_app_test(tst_hexpreviewnarrow 60 --preview-results --hex-preview --renderer d3d11 --narrow --russian --size roomy)
winshun_app_test(tst_previewvolume 45 --preview-results --audio-preview --volume-controls --renderer d3d11 --narrow)

# ws plugin (GitHub #251), end to end: the real ws.exe against the real App,
# isolated (--probe-runtime) and on a pipe of the probe's own, through the
# server, PluginCommands and the 插件 page's dialogs.
winshun_app_test(tst_wsplugin 180 --probe-runtime --ws-plugin-check $<TARGET_FILE:ws>)

# The clipboard's 清空 key: what is in no group goes, 固定 and the groups stay,
# Ctrl+Z brings it back.
winshun_app_test(tst_clipboardclear 90 --preview-results --clipboard-clear --renderer d3d11)
winshun_app_test(tst_clipboardpaste 90 --preview-results --clipboard-hold-pick --renderer d3d11)
winshun_app_test(tst_searchmenukeys 60 --preview-results --search-navigation --menu-keys-only --renderer d3d11)
winshun_app_test(tst_revealrecorder 60 --preview-settings --reveal-recorder --russian --style tactile --scale 1.75 --renderer d3d11)
winshun_app_test(tst_dialogjumprecorder 60 --preview-settings --dialog-jump-recorder --width 760 --renderer d3d11)
winshun_app_test(tst_entryrecorder 90 --preview-settings --entry-recorder --width 760 --english --renderer d3d11)
winshun_app_test(tst_contentformats 60 --preview-settings --content-formats --width 760 --renderer d3d11)

winshun_test(tst_querysyntax LIBRARIES wscore)
winshun_app_test(tst_namefilters 45 --preview-results --navigation-workflows --name-filters --narrow --renderer d3d11)

winshun_test(tst_fuzzymatch LIBRARIES wscore)
winshun_test(tst_searchaccel LIBRARIES wscore)
winshun_test(tst_packagedapp LIBRARIES wscore)
# The types and folders listed first (Settings::preferredTypes, preferredFolders).
winshun_test(tst_preferred LIBRARIES wscore)

winshun_test(tst_panelcolumns SOURCES app/PanelColumns.cpp app/platform/IniStore.cpp INCLUDES app LIBRARIES wscore Qt6::Qml)

winshun_test(tst_explorerview SOURCES app/platform/FolderViewHit.cpp INCLUDES app LIBRARIES oleacc oleaut32 ole32 user32)
winshun_test(tst_explorerselection
    DEFINITIONS WINSHUN_ARCHIVE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/archives"
    SOURCES app/platform/ExplorerSelection.cpp app/platform/FileDialog.cpp app/platform/DialogRules.cpp
        app/platform/BlenderFileDialog.cpp app/platform/FileManagers.cpp app/platform/IniStore.cpp
        app/platform/FolderViewHit.cpp app/platform/Integrity.cpp app/platform/Shell.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Gui comctl32 ole32 oleaut32 oleacc shell32 shlwapi uiautomationcore user32 advapi32 taskschd userenv)

add_test(NAME tst_previewinteractions COMMAND WinShun --preview-results
    "${CMAKE_CURRENT_BINARY_DIR}/preview-interactions" --preview-interactions)
set_tests_properties(tst_previewinteractions PROPERTIES TIMEOUT 40)
# Reopening a hidden PreviewWindow stays cloaked until its fresh frame swaps (#844).
winshun_app_test(tst_previewreveal 60 --preview-results --preview-reveal --renderer d3d11)

winshun_test(tst_markdownpreview
    SOURCES app/MarkdownPreview.cpp app/MarkdownPreview.h core/SyntaxSpans.cpp core/SyntaxSpans.h
    INCLUDES app core
    LIBRARIES Qt6::Gui)

winshun_test(tst_hexpreview
    SOURCES app/HexRows.cpp app/HexRows.h
    INCLUDES app core
    LIBRARIES wscore Qt6::Qml)

# A preview handler whose program has gone (Word closed behind Win顺's back) is
# started again: a handler of the test's own, served by a second process.
# The cases share a COM class: one registers it for the user while another expects it to be missing.
winshun_test(tst_previewhost
    SOURCES app/platform/PreviewHost.cpp app/platform/PreviewHost.h app/platform/PreviewHelper.cpp
        app/platform/PreviewHelper.h app/platform/FrontKeeper.cpp app/platform/WindowEffects.cpp app/platform/Foreground.cpp
    INCLUDES app core
    LIBRARIES Qt6::Gui advapi32 comctl32 gdi32 dwmapi ole32 shell32 shlwapi user32
    PROPERTIES TIMEOUT 90 RESOURCE_LOCK preview_handler)

winshun_test(tst_spacepreview INCLUDES core LIBRARIES Qt6::Core) # 空格预览's keys (GitHub #637)

winshun_test(tst_launchernavigation INCLUDES app LIBRARIES wscore)

# Keyword transitions and the rendered command icon on the selected tab.
winshun_app_test(tst_keywordscope 90 --preview-results --keyword-scope --renderer d3d11)

# The launcher's controller on a temporary index: scopes and kinds of file,
# Tab into folders and back, what Enter does and says for a row typed in a
# folder's window (a terminal opens there, GitHub #430). Nothing is opened in
# the shell.
winshun_app_test(tst_launcherfilters 90 --preview-results --file-type-folder --renderer d3d11)
winshun_app_test(tst_emptyfooter 60 --preview-results --empty-footer --renderer d3d11)

# First-run gating and draft/commit behavior in the real App and QML, with
# temporary profiles and process-local HKCU redirection. No clipboard writes.
winshun_app_test(tst_onboarding 90 --probe-runtime --onboarding-probe fresh --renderer d3d11)

# The settings search finds, without their pages, what the pages have (GitHub #807); the last few pages stay, no more.
winshun_app_test(tst_settingssearch 90 --probe-runtime --settings-search-check --renderer d3d11)
winshun_app_test(tst_plugindetailscroll 90 --preview-settings --plugin-detail-scroll --renderer d3d11)

# When a portable copy offers to update the index service it installed (GitHub #243).
winshun_test(tst_serviceupdate INCLUDES app)

winshun_test(tst_wsl LIBRARIES wscore)

winshun_test(tst_displaygeometry
    SOURCES app/Placement.cpp app/platform/IniStore.cpp app/SavedWindowSize.cpp app/SystemTheme.cpp app/Phosphor.cpp
            app/platform/WindowEffects.cpp app/platform/Foreground.cpp
    INCLUDES app core
    LIBRARIES wscore Qt6::Gui Qt6::Qml comctl32 dwmapi ole32 shell32 user32 advapi32)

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
add_test(NAME tst_filedialog COMMAND "${cad_dialog_fixture}")
add_test(NAME tst_filedialog_other_program COMMAND tst_filedialog customRejectsOtherProgram)

# The user's rules for file windows programs draw themselves (GitHub #272):
# a native stand-in on a thread of its own and a WPF one in PowerShell.
winshun_test(tst_dialogrules SOURCES ${file_dialog_backend} INCLUDES app LIBRARIES wscore ole32 oleaut32 uiautomationcore user32)

# The Qt-free dialog-navigation classifier used by the #104 service helper,
# its folder-request check and command-line quoting.
winshun_test(tst_dialognav INCLUDES core LIBRARIES wscore comctl32 ole32 oleaut32 shell32 user32)
# AutoCAD's own file window is taken only in acad.exe / acadlt.exe (GitHub
# #143): a copy of the test under that name, with the stand-in window. It
# contains nothing of AutoCAD.
set(cad_nav_fixture "$<TARGET_FILE_DIR:tst_dialognav>/cad-nav-fixture/acad.exe")
add_custom_command(TARGET tst_dialognav POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:tst_dialognav>/cad-nav-fixture"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tst_dialognav>" "${cad_nav_fixture}")
add_test(NAME tst_dialognav_cad COMMAND "${cad_nav_fixture}" cadByName cadLeftAlone)

# Windows that take a folder in a box of their own (core/PathBoxDialog):
# Bandizip's kind by what it is made of; 7-Zip's and WinRAR's only in those
# programs, so copies of the test under their names run those two cases. The
# copies contain nothing of either program.
winshun_test(tst_pathbox INCLUDES core LIBRARIES wscore comctl32 user32)
set(pathbox_fixture_dir "$<TARGET_FILE_DIR:tst_pathbox>/pathbox-fixture")
add_custom_command(TARGET tst_pathbox POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${pathbox_fixture_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tst_pathbox>" "${pathbox_fixture_dir}/7zG.exe"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:tst_pathbox>" "${pathbox_fixture_dir}/WinRAR.exe")
add_test(NAME tst_pathbox_7zip COMMAND "${pathbox_fixture_dir}/7zG.exe" sevenZip sevenZipAddToArchive)
add_test(NAME tst_pathbox_winrar COMMAND "${pathbox_fixture_dir}/WinRAR.exe" winRar)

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
add_test(NAME tst_shelllaunch COMMAND tst_shelllaunch)

# Folder-menu commands use the production shell worker and temporary files.
winshun_test(tst_foldermenu
    # the power commands a places row runs
    SOURCES app/FolderMenu.cpp app/PointerAim.cpp app/PointerAim.h app/PieGeometry.cpp app/WindowFrame.cpp app/FileIconProvider.cpp
            app/ThumbnailProvider.cpp app/ThumbnailHost.cpp app/SiteIconImage.cpp app/SvgIcon.cpp app/SystemTheme.cpp
            app/PhosphorGlyph.cpp app/StyleHook.cpp app/Phosphor.cpp app/platform/SiteIcons.cpp app/platform/Http.cpp
            app/RecentFolders.cpp app/platform/ComWorker.cpp app/platform/KeyRouter.cpp app/platform/KeyListener.cpp
            app/platform/WindowEffects.cpp
            app/platform/Foreground.cpp app/platform/Shell.cpp app/platform/ShellDialogs.cpp app/platform/DragOut.cpp
            ${file_dialog_backend} app/platform/FileManagers.cpp app/platform/IniStore.cpp app/platform/FolderViewHit.cpp
            app/platform/Integrity.cpp app/platform/Power.cpp
    INCLUDES app
    LIBRARIES wscore wsplugin Qt6::Quick Qt6::Svg ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd uiautomationcore
              userenv dwmapi comctl32 shcore gdi32 winhttp
    DEFINITIONS WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
qt_add_resources(tst_foldermenu "menu_icons"
    PREFIX /fonts BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf"
          "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")

# The command line ws as the settings page sees it (src/app/CommandLine,
# McpClients): the PATH as text, where ws is, the user's PATH written in keys
# of the test's own, and Claude Code's Skill installed through a stand-in for
# ws.exe (fake_ws.cpp).
add_executable(fake_ws fake_ws.cpp)
set_target_properties(fake_ws PROPERTIES AUTOMOC OFF)
winshun_test(tst_commandline
    SOURCES app/CommandLine.cpp app/McpClients.cpp app/platform/Shell.cpp app/platform/FileManagers.cpp app/platform/IniStore.cpp
            app/platform/FolderViewHit.cpp app/platform/Integrity.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Gui ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd userenv
    DEFINITIONS WINSHUN_FAKE_WS="$<TARGET_FILE:fake_ws>"
    DEPENDS fake_ws WinShunMcp)

# The launcher pinned as a window of its own (GitHub #418): real windows.
# Has IDI_ICON1 so taskbar/frameless window icon wiring is tested
# against the real executable resource, just like WinShun.exe and plugin hosts.
# Text another program hands over in the wrong medium, read without Qt's
# crash (GitHub #513): a data object of the test's own, no system clipboard.
winshun_test(tst_clipboardtext
    SOURCES app/platform/ClipboardTextMime.cpp
    INCLUDES app
    LIBRARIES Qt6::Gui ole32 shell32
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")

# The real passive window lifecycle: render/GUI ordering, stale frames,
# native visibility, and native window identity across Qt close/hide.
qt_add_executable(tst_dialogbarvisibility tst_dialogbarvisibility.cpp
    ${PROJECT_SOURCE_DIR}/src/app/DialogBarVisibility.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/WindowEffects.cpp
    ${PROJECT_SOURCE_DIR}/src/app/platform/Foreground.cpp)
target_include_directories(tst_dialogbarvisibility PRIVATE ${PROJECT_SOURCE_DIR}/src/app ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(tst_dialogbarvisibility PRIVATE winshun_options Qt6::Quick Qt6::Test comctl32 gdi32 dwmapi ole32 shell32 user32)
set_target_properties(tst_dialogbarvisibility PROPERTIES WIN32_EXECUTABLE FALSE QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
add_test(NAME tst_dialogbarvisibility COMMAND tst_dialogbarvisibility)
set_tests_properties(tst_dialogbarvisibility PROPERTIES ENVIRONMENT "QSG_RHI_BACKEND=d3d11;QT_QUICK_BACKEND=")

# A right-click on the top-left pixel of a window without an active focus
# item (our menus) crashed Qt Quick (QTBUG-146671): the guard drops only that event.
winshun_test(tst_contextmenuguard
    SOURCES app/ContextMenuGuard.cpp
    INCLUDES app
    LIBRARIES Qt6::Quick
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software" ENVIRONMENT_MODIFICATION
               "QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

winshun_test(tst_numberhints
    SOURCES app/Settings.cpp app/platform/IniStore.cpp app/OpeningKeys.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Quick
    DEFINITIONS WINSHUN_TEST_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
if(QT6_IS_SHARED_LIBS_BUILD)
    set_target_properties(tst_numberhints PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
endif()

# The settings AI may read and change (src/app/AiSettings): the catalog's
# validation, what is never writable, and every writable entry through a
# save and a load.
winshun_test(tst_aisettings
    SOURCES app/AiSettings.cpp app/Settings.cpp app/platform/IniStore.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Gui
    DEFINITIONS WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")

winshun_test(tst_recording LIBRARIES wscapture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The keys and mouse buttons a recording shows (GitHub #98, src/capture/Keycaps):
# what is never shown, names, rows, counts, timing and size.
winshun_test(tst_keycaps
    # OwnInput.h
    INCLUDES core
    LIBRARIES wscapture
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The pin window's text pick (GitHub #258): the pill that says what to do
# stays while the words are read, then fades off them. A real (Win32) pin
# window for a few seconds. Use the Windows event dispatcher on the test desktop
# for all three native pin tests. With offscreen, closing the HWND can hang.
winshun_test(tst_pinwindow
    # built into the capture plugin, not wscapture
    SOURCES capture/PinWindow.cpp
    LIBRARIES wscapture dwmapi gdi32 imm32 shcore user32
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")

# Network shares, WSL and WebDAV: their files' contents (GitHub #114).
winshun_test(tst_remotecontent LIBRARIES wscore ws2_32)

winshun_test(tst_settings
    SOURCES app/Settings.cpp app/platform/IniStore.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Gui
    DEFINITIONS WINSHUN_INSTALLER_SCRIPT="${PROJECT_SOURCE_DIR}/installer/WinShun.iss")

# The screenshot plugin's settings, capture.ini (src/capture-plugin/CaptureSettings).
winshun_test(tst_capturesettings
    SOURCES capture-plugin/CaptureSettings.cpp capture-plugin/OcrBubbleWatch.cpp app/platform/IniStore.cpp capture/PinGroups.cpp
    INCLUDES capture-plugin capture app core
    LIBRARIES Qt6::Gui Qt6::Qml dwmapi user32)

# The screen capture's geometry, HDR mapping and state machine (src/capture),
# without windows.
winshun_test(tst_capture SOURCES capture/CaptureSession.cpp capture/AnnotationModel.cpp LIBRARIES wscapture Qt6::Qml)
# Qt6::Qml only for QML_ELEMENT's macros: no QML imports to look for.
# Automatic screenshot saving (#853): action matrix, off-GUI queue and error stages.
winshun_test(tst_captureautosave SOURCES capture/CaptureSession.cpp capture/AnnotationModel.cpp LIBRARIES wscapture Qt6::Qml)

# HDR scRGB -> sRGB tone mapping parity & speed, and warm HDR Grabber trimming.
winshun_test(tst_hdr LIBRARIES wscapture pdh)

# Space-hold-to-move gestures in CaptureSession (selection drag, resize, annotations).
winshun_test(tst_capturespace SOURCES capture/CaptureSession.cpp capture/AnnotationModel.cpp LIBRARIES wscapture Qt6::Qml)

# Elements added to the selection with Shift held, the toolbar out of their way (GitHub #776).
winshun_test(tst_captureshift SOURCES capture/CaptureSession.cpp capture/AnnotationModel.cpp LIBRARIES wscapture Qt6::Qml)

# The QR codes in the selection: the marks by them and 二维码 on the toolbar.
winshun_test(tst_capturecodes SOURCES capture/CaptureSession.cpp capture/AnnotationModel.cpp LIBRARIES wscapture Qt6::Qml ZXing::ZXing)

# The Band-2 UIAccess capture surface protocol and plugin-side bridge.
winshun_test(tst_capturesurface
    SOURCES capture/CaptureSurfaceBridge.cpp capture/CaptureSurfaceBridge.h
    INCLUDES capture app core
    LIBRARIES Qt6::Quick user32 advapi32
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

# Annotating a screenshot (src/capture/Annotation*): geometry, crisp strokes,
# tiles equal to the whole picture, the command stack, numbers, redactions
# that cannot be undone, the project format with its v1 sample, the overlay
# turned into a project, the remembered styles and the tool table.
winshun_test(tst_annotate LIBRARIES wscapture DEFINITIONS WINSHUN_ANNOTATE_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data/annotate")

# Smart redaction's rules (src/capture/SmartRedact): numbers with their check
# digits, keys, placeholders, names, boxes from the characters' places.
winshun_test(tst_smartredact LIBRARIES wscapture)

# 公式识别's LaTeX (src/capture/Latex*): the formula model's spelling tidied,
# what is written read back unchanged, odd sources, MathML and Typst.
winshun_test(tst_formula LIBRARIES wscapture wsformula)
# Windows' own platform, not offscreen: \text{} is drawn with Windows' fonts.

# Stage 7 (src/capture: PinTools, CaptureTools, QrCode): a pin's turns,
# collapsed forms, corner drags and picked text, the colour formats, the
# delayed capture's countdown, Shift+R's monitor, the cursor drawn into a
# picture, the rules for UI Automation, and QR codes made by zxing-cpp's writer.
winshun_test(tst_stage7 LIBRARIES wscapture ZXing::ZXing)

# The long screenshot's stitching (src/capture/ScrollStitcher) replayed on a
# made-up long page cut into frames, and its diagnostics' text.
winshun_test(tst_stitch LIBRARIES wscapture)

# The editing window's controller (src/capture/CaptureEditor): the zoom and
# where the picture lies, the mouse as image pixels, the ways out, Esc, the
# crop, the window emptying on close; and a pin's new picture (PinWindow).
winshun_test(tst_editor
    SOURCES capture/CaptureEditor.cpp capture/AnnotationModel.cpp capture/AnnotationCanvas.cpp capture/PinWindow.cpp
    LIBRARIES wscapture Qt6::Qml Qt6::Quick imm32)

set_tests_properties(tst_editor PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

# The overlay's annotations (AnnotationModel, AnnotationCanvas): every tool
# drawn with the mouse, undo and redo, the keys, numbers, text, the style
# panel and the wheel; the canvas's tiles grabbed from an offscreen window on
# the software scene graph, equal to the compositor's pixels.
winshun_test(tst_annotmodel
    SOURCES capture/AnnotationModel.cpp capture/AnnotationCanvas.cpp
    LIBRARIES wscapture Qt6::Qml Qt6::Quick
    DEFINITIONS WINSHUN_CAPTURE_QML="${PROJECT_SOURCE_DIR}/src/capture-plugin/qml"
    # Qt6::Qml only for QML_ELEMENT's macros: no QML imports to look for.
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

# Boxes lining up with one another as they are dragged (src/capture/Align).
winshun_test(tst_align SOURCES capture/AnnotationModel.cpp LIBRARIES wscapture Qt6::Qml
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The presenter (GitHub #189): its rules
# (PresenterState), the session with no window (Presenter: boards, back,
# through, undo across screens, styles), the transparent compositor, and how
# long a pen move takes on a 4K canvas (the long stroke's cost).
winshun_test(tst_presenter
    SOURCES capture/Presenter.cpp capture/AnnotationModel.cpp capture/AnnotationCanvas.cpp
    LIBRARIES wscapture Qt6::Qml Qt6::Quick
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

winshun_test(tst_traymenu
    SOURCES capture/PinManager.cpp capture/PictureSave.cpp capture/PinWindow.cpp app/platform/ShellDialogs.cpp app/platform/DragOut.cpp app/TrayMenu.cpp
            app/SystemTheme.cpp app/Phosphor.cpp app/platform/WindowEffects.cpp app/platform/Foreground.cpp
    INCLUDES app
    LIBRARIES wscore wscapture Qt6::Quick comctl32 dwmapi gdi32 imm32 ole32 oleacc oleaut32 shcore shell32 user32
    DEFINITIONS WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml")
qt_add_resources(tst_traymenu "phosphor"
    PREFIX /fonts
    BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf"
          "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")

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
target_compile_definitions(tst_appearance PRIVATE
    WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml"
    WINSHUN_CAPTURE_QML_DIR="${PROJECT_SOURCE_DIR}/src/capture-plugin/qml")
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
add_test(NAME tst_appearance COMMAND tst_appearance)
set_tests_properties(tst_appearance PROPERTIES ENVIRONMENT
    "QT_QUICK_BACKEND=software;QT_ENABLE_HIGHDPI_SCALING=0;QT_SCALE_FACTOR=1.5")

winshun_test(tst_contentmerge LIBRARIES wscore)
winshun_test(tst_foldersearch LIBRARIES wscore)
winshun_test(tst_core LIBRARIES wscore wsextract miniz DEPENDS WinShunExtract)
winshun_test(tst_dialogmemory INCLUDES app LIBRARIES wscore)
winshun_test(tst_ofd LIBRARIES wscore wsextract miniz DEPENDS WinShunExtract)
# The file grew past the object-file format's 65 536 sections (a Debug compile
# has no /GL to pack them): C1128 stopped the whole Debug build.
target_compile_options(tst_core PRIVATE /bigobj)

winshun_test(tst_diagnostics SOURCES app/Diagnostics.cpp service/Log.cpp INCLUDES app service LIBRARIES wscore miniz)

winshun_test(tst_idletrim
    SOURCES app/platform/HotPages.cpp app/platform/IdleTrim.cpp app/platform/MemoryReport.cpp app/platform/ProcessUsage.cpp
    INCLUDES app core
    LIBRARIES wscore Qt6::Gui psapi user32
    PROPERTIES RUN_SERIAL TRUE ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

winshun_test(tst_clipboard LIBRARIES wscore)

# Image codecs, persistence, real Win32 clipboard round trips on a private
# window station, and the production QML preview (offscreen).
winshun_test(tst_clipimage
    SOURCES app/ClipImage.cpp app/ClipThumbnailProvider.cpp app/PictureFile.cpp app/ClipFiles.cpp app/ColorSwatch.cpp
            app/SystemTheme.cpp app/PhosphorGlyph.cpp app/StyleHook.cpp app/Phosphor.cpp app/TextLineSpacing.cpp app/WindowPlacer.cpp
            app/FrameReveal.cpp app/platform/ClipboardWatcher.cpp app/platform/WindowEffects.cpp app/platform/Foreground.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Quick user32 gdi32 comctl32 shell32 ole32 version dwmapi windowscodecs
    DEFINITIONS WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data" WINSHUN_QML_DIR="${PROJECT_SOURCE_DIR}/src/app/qml"
    PROPERTIES RESOURCE_LOCK clipboard ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts")

# Native worker lifecycle only: never writes the system clipboard or loads OCR models.
winshun_test(tst_cliplifecycle
    SOURCES app/platform/ClipboardWatcher.cpp app/platform/TextRecognizer.cpp app/platform/PaddleOcr.cpp app/platform/OcrTable.cpp
            app/platform/OcrFiles.cpp app/platform/CrashRecord.cpp app/platform/CodeAddress.cpp app/ClipImage.cpp
    INCLUDES app
    LIBRARIES wscore wscapture Qt6::Gui wsonnx windowsapp user32 gdi32 shell32 ole32 version
    PROPERTIES RESOURCE_LOCK clipboard)

# Copies as Remote Desktop brings them (delayed rendering, another computer's
# Win顺 mark), on a window station and so a clipboard of the test's own.
winshun_test(tst_clipremote
    SOURCES app/platform/ClipboardWatcher.cpp app/platform/TextRecognizer.cpp app/platform/PaddleOcr.cpp app/platform/OcrTable.cpp
            app/platform/OcrFiles.cpp app/platform/CrashRecord.cpp app/platform/CodeAddress.cpp app/ClipImage.cpp
    INCLUDES app
    LIBRARIES wscore wscapture Qt6::Gui wsonnx windowsapp user32 gdi32 shell32 ole32 version
    DEFINITIONS WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
    PROPERTIES TIMEOUT 150 RESOURCE_LOCK clipboard)

# The index service (src/service) through its pipe client (ServiceVolumeAccess),
# started as `WinShunService.exe --console --pipe <random>` on a real volume
# (as administrator): the MFT the same as read directly, the journal
# followed, volumes let go of, the service gone and back, the handshake.
winshun_test(tst_service LIBRARIES wscore DEFINITIONS WINSHUN_SERVICE_EXE="$<TARGET_FILE:WinShunService>" DEPENDS WinShunService)

winshun_test(tst_keylistener
    SOURCES app/platform/KeyListener.cpp app/platform/NumberKeys.cpp app/platform/PlainHotkeys.cpp app/platform/ServiceKeyListener.cpp
    INCLUDES app/platform
    LIBRARIES wscore user32 advapi32 shcore
    DEFINITIONS WINSHUN_SERVICE_EXE="$<TARGET_FILE:WinShunService>"
    DEPENDS WinShunService)

winshun_test(tst_keyrouter
    SOURCES app/platform/KeyRouter.cpp app/platform/HoldWatch.cpp app/Diagnostics.cpp app/platform/FolderViewHit.cpp
            app/platform/Foreground.cpp app/platform/KeyListener.cpp app/platform/TypeToSearch.cpp
            app/platform/ExternalPreview.cpp app/platform/Integrity.cpp
    INCLUDES app core
    LIBRARIES wscore miniz user32 advapi32 shcore shell32 dwmapi comctl32 imm32 oleacc oleaut32 ole32
    PROPERTIES RESOURCE_LOCK hotkeys)

# Win顺's INI files written without the caller waiting (diagnostics
# 2026-11-30: 12–25 s in ~QSettings → QLockFile::tryLock on the GUI thread):
# a lock held by this test, and one left behind with a live process's id.
winshun_test(tst_inistore SOURCES app/platform/IniStore.cpp INCLUDES app LIBRARIES Qt6::Core)

# The bound on the way out (main, ExitWatch.h): a teardown stuck for good
# (2026-12-03: an icon lookup in a hung thumbnail cache) is cut short once.
winshun_test(tst_exitwatch INCLUDES app LIBRARIES Qt6::Core)

# Win顺 answering Everything's queries (GitHub #40): the query read into
# Win顺's own search, the rows from an index, the bytes of both kinds of
# list, and the window asked as a program asks Everything's (under a class of
# the test's own: never the real one).
winshun_test(tst_everything SOURCES app/platform/EverythingServer.cpp INCLUDES app core LIBRARIES wscore miniz user32)

# 粘贴为文件 (core/PasteFile): which clipboards Ctrl+V takes, the kind, CSV, names.
winshun_test(tst_pastefile SOURCES core/PasteFile.cpp INCLUDES core LIBRARIES Qt6::Core)
# A drop on the drop pie from a source that deletes its files once Drop returns
# (a mail program's attachments), and from an asynchronous one (File Explorer).
winshun_app_test(tst_droppiesources 90 --preview-results --drop-pie-sources --renderer d3d11)
# The favorites: their file, the store, and the search's list with nothing typed.
winshun_test(tst_favorites LIBRARIES wscore)

# What is read of a drag onto the settings (platform/DropData): a browser's
# link, Explorer's files.
winshun_test(tst_dropdata SOURCES app/platform/DropData.cpp INCLUDES app LIBRARIES wscore ole32 shell32)

# How a custom command is started without a console window (GitHub #112): the
# kinds of program, the command lines, and real runs of a .bat and a .ps1.
winshun_test(tst_commandlaunch LIBRARIES wscore)

# winshun:// links (GitHub #358): what a link asks for (core/WinShunUri).
winshun_test(tst_winshunuri LIBRARIES wscore)

# The plugins that left the setup for the plugin library (GitHub #138,
# src/app/MovedPlugins): the screenshot's settings moved to its plugin.
winshun_test(tst_movedplugins
    SOURCES app/MovedPlugins.cpp app/platform/Http.cpp
    INCLUDES app
    LIBRARIES wscore wsplugin winhttp ws2_32)

# The plugin updates' background service (src/app/PluginUpdates): the signed
# list, what is installed, kept aside, told once.
winshun_test(tst_pluginupdates
    SOURCES app/PluginUpdates.cpp app/platform/IniStore.cpp app/platform/Http.cpp
    INCLUDES app
    LIBRARIES wscore wsplugin miniz winhttp ws2_32 bcrypt)

# ws plugin's side in the app (src/app/PluginCommands, GitHub #251), over a
# real plugin host on folders of the test's own; the page it hands the user's
# questions to is the test's.
winshun_test(tst_plugincommands
    SOURCES app/PluginCommands.cpp app/PluginUpdates.cpp app/platform/IniStore.cpp app/platform/Http.cpp
    INCLUDES app
    LIBRARIES wscore wsmcp wsplugin miniz winhttp ws2_32 bcrypt)

# Lightweight content-matched plugin command suggestions (commands[].suggest).
winshun_test(tst_pluginsuggest LIBRARIES wscore wsplugin)

# The proxy setting (GitHub #84): the address check, and WinHTTP going where
# the setting says, against two small servers of the test's own.
winshun_test(tst_proxy SOURCES app/platform/Http.cpp INCLUDES app LIBRARIES wscore winhttp ws2_32)

# The actual shell/image-provider path: resolve commands, decode custom
# pictures and fall back immediately for offline programs. Never executes a command.
winshun_test(tst_commandicons
    SOURCES app/FileIconProvider.cpp app/ThumbnailProvider.cpp app/ThumbnailHost.cpp app/SiteIconImage.cpp app/SvgIcon.cpp
            app/SystemTheme.cpp app/Phosphor.cpp app/platform/SiteIcons.cpp app/platform/Http.cpp app/platform/Shell.cpp
            app/platform/ShellDialogs.cpp app/platform/DragOut.cpp ${file_dialog_backend} app/platform/FileManagers.cpp
            app/platform/IniStore.cpp app/platform/FolderViewHit.cpp app/platform/Integrity.cpp app/platform/WindowEffects.cpp
            app/platform/Foreground.cpp
    INCLUDES app
    LIBRARIES wscore wsplugin Qt6::Quick Qt6::Svg comctl32 gdi32 dwmapi ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd
              uiautomationcore userenv winhttp
    # thumbnails are made in it (ThumbnailHost)
    DEPENDS WinShunExtract)

# When the index is written to its file again: what only a walk brings back
# within half an hour, what the change journals keep once it is a lot.
winshun_test(tst_savedue INCLUDES core LIBRARIES Qt6::Core)

# The folders used lately (the dialog bar's and the folder menu's): Windows'
# Recent shortcuts listed newest first without touching their targets.
winshun_test(tst_recentfolders SOURCES app/RecentFolders.cpp INCLUDES app LIBRARIES Qt6::Core ole32 shell32)

# Where chat programs keep the files somebody sent, offered for 最近修改.
winshun_test(tst_receivedfolders SOURCES app/ReceivedFolders.cpp INCLUDES app LIBRARIES Qt6::Core)

# Backups of the settings: what goes in, unchanged ones skipped, old ones
# removed, and restoring (a path leaving the folder refused), some parts only
# (GitHub #502); the plugins' passwords sealed with the backup password, in
# credentials of the test's own.
winshun_test(tst_pluginstorage SOURCES app/PluginStorage.cpp app/BackupFiles.cpp INCLUDES app LIBRARIES wsplugin miniz Qt6::Gui advapi32)
winshun_test(tst_backup SOURCES app/BackupFiles.cpp app/BackupSecrets.cpp INCLUDES app LIBRARIES miniz Qt6::Core advapi32 bcrypt)

# Sites' icons as read from what a site sends (PNG, ICO), damaged ones too;
# SVG icons (SvgIcon) drawn, and those naming anything outside turned away.
winshun_test(tst_siteicon SOURCES app/SiteIconImage.cpp app/SvgIcon.cpp INCLUDES app LIBRARIES Qt6::Gui Qt6::Svg)

# The words in pictures: PP-OCRv6 through ONNX Runtime, the real models.
winshun_test(tst_ocr
    SOURCES app/platform/PaddleOcr.cpp app/platform/OcrTable.cpp app/platform/OcrFiles.cpp capture/CaptureOcr.cpp
    # CfHtml.h
    INCLUDES app/platform app core
    LIBRARIES wscapture Qt6::Qml wsonnx
    # tableReadWithModel
    DEFINITIONS WINSHUN_TABLE_MODEL="${WS_TABLE_MODEL}")

# The larger reading model a user may install (ocr::preciseModel), for the
# test that reads Japanese with it: fetched once per build folder.
set(precise_ocr_model "${CMAKE_BINARY_DIR}/ocr-precise/PP-OCRv6_rec_small.onnx")
if(NOT EXISTS "${precise_ocr_model}")
    winshun_download("https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv6/rec/PP-OCRv6_rec_small.onnx"
        "${precise_ocr_model}" "6f327246b50388f3c176ae304bd95767ea6dc0c9ae92153ef8cbe210b3c14884")
endif()
winshun_test(tst_ocrpackage
    SOURCES capture/CaptureOcr.cpp app/platform/OcrPackage.cpp app/platform/FormulaModel.cpp app/platform/OcrFiles.cpp
            app/platform/PaddleOcr.cpp app/platform/OcrTable.cpp app/platform/Http.cpp
    INCLUDES app
    LIBRARIES wscore wscapture miniz Qt6::Gui Qt6::Qml Qt6::Network wsonnx winhttp)
set_source_files_properties("${PROJECT_SOURCE_DIR}/resources/ocr/package.json" PROPERTIES QT_RESOURCE_ALIAS ocr.json)
set_source_files_properties("${PROJECT_SOURCE_DIR}/third_party/ppocr/LICENSE" PROPERTIES QT_RESOURCE_ALIAS paddleocr-license.txt)
qt_add_resources(tst_ocrpackage "ocr_package_test"
    PREFIX /components
    FILES
        "${PROJECT_SOURCE_DIR}/resources/ocr/package.json"
        "${PROJECT_SOURCE_DIR}/third_party/ppocr/LICENSE")

winshun_test(tst_download LIBRARIES wsplugin)
add_test(NAME tst_download_cmake COMMAND ${CMAKE_COMMAND}
    "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/download-cmake" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tst_download.cmake")
add_test(NAME tst_onnxruntime_cmake COMMAND ${CMAKE_COMMAND}
    "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/onnxruntime-cmake" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tst_onnxruntime.cmake")

# What a drop target gets when results are dragged out of Win顺.
winshun_test(tst_dragout SOURCES app/platform/DragOut.cpp INCLUDES app/platform LIBRARIES Qt6::Gui)

# The system switches' cache (Switches): toggles turned into On and Off, writes
# coalesced, failures, changes made elsewhere, through a fake backend on the
# real switch thread. Nothing of the system is read or changed.
winshun_test(tst_switches
    # and fake power plans
    SOURCES app/Switches.cpp app/Switches.h app/platform/ComWorker.cpp switches-plugin/platform/SwitchKeepAwake.cpp # keep awake is built in, over a fake clock
            switches-plugin/platform/LidOverride.cpp
    INCLUDES app app/platform switches-plugin
    LIBRARIES wscore ole32 powrprof
    # its 音量每次调整 against the app's steps
    DEFINITIONS WINSHUN_SWITCH_MANIFEST="${PROJECT_SOURCE_DIR}/src/switches-plugin/package/plugin.json")

# Host -> runner -> production service, with isolated fake hardware writes;
# the actual bundled plugin is also read and its own power request released.
winshun_test(tst_switchplugin
    SOURCES app/SwitchPlugin.cpp app/SwitchPlugin.h app/Switches.cpp app/Switches.h app/platform/SettingBroadcast.cpp
    LIBRARIES wsplugin wsswitch_service psapi
    DEFINITIONS WINSHUN_PLUGIN_HOST="$<TARGET_FILE:WinShunPluginHost>" WINSHUN_QT_BIN="$<TARGET_FILE_DIR:Qt6::Core>"
                WINSHUN_SWITCH_EXE="$<TARGET_FILE:WinShunSwitches>" WINSHUN_SWITCH_DLL="$<TARGET_FILE:WinShunSwitchesApp>"
                WINSHUN_SWITCH_MANIFEST="${PROJECT_SOURCE_DIR}/src/switches-plugin/package/plugin.json"
    DEPENDS WinShunPluginHost WinShunSwitches WinShunSwitchesApp
    PROPERTIES TIMEOUT 180)

# Win+S / Win+V and Explorer's DisabledHotkeys (platform/WinV): the decision and
# the registry writes, in HKCU redirected to a scratch key (never the real one).
winshun_test(tst_winkeys SOURCES app/platform/WinV.cpp app/platform/Integrity.cpp INCLUDES app/platform LIBRARIES wscore advapi32)

# Autostart task, LogonTrigger checks, StartupApproved\Run and diagnostics
# (platform/Shell.cpp): tested against a temporary task name and scratch HKCU
# keys, never touching the user's real WinShun autostart entries.
winshun_test(tst_autostart
    SOURCES app/platform/Shell.cpp app/platform/FileManagers.cpp app/platform/IniStore.cpp
            app/platform/FolderViewHit.cpp app/platform/Integrity.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Gui ole32 oleaut32 oleacc shell32 shlwapi user32 advapi32 taskschd userenv)

# Explorer's 贴到屏幕（Win顺）(src/app/platform/ShellMenu): a verb for each
# picture extension, earlier versions' taken away, nothing empty left behind.
# In a scratch key that stands in for HKCU; with the stub beside the test, as
# the verbs are written only for a copy that has it.
winshun_test(tst_shellmenu
    SOURCES app/platform/ShellMenu.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Gui advapi32 ole32 shell32
    DEPENDS WinShunSearch)

# The shell's own context menu on results (platform/ShellContextMenu): the
# menu for files of one folder and of several, and a command of it run on
# scratch files (deleted for good, nothing of the user's touched). It loads
# the shell extensions installed on this PC, as the launcher does.
winshun_test(tst_shellcontext
    SOURCES app/platform/ShellContextMenu.cpp
    INCLUDES app
    LIBRARIES Qt6::Gui comctl32 imm32 ole32 shell32 shlwapi user32)

# The MCP server (src/mcp): the protocol, the tools on a hand-made index, the
# pipe, and the relay WinShunMcp.exe, whose path it is told; and the
# plugins' commands as tools (plugin::AiBridge), with plugin_fake.exe through
# the runner as in tst_plugin.
winshun_test(tst_mcp
    LIBRARIES wsmcp wsplugin
    DEFINITIONS WINSHUN_MCP_RELAY="$<TARGET_FILE:WinShunMcp>" WINSHUN_PLUGIN_HOST="$<TARGET_FILE:WinShunPluginHost>"
                WINSHUN_PLUGIN_FAKE="$<TARGET_FILE:plugin_fake>"
    DEPENDS WinShunMcp WinShunPluginHost plugin_fake)

# The command line ws.exe (src/cli): its pieces built in again (the option
# table, the parser, the encoder, the start decision), and the real ws.exe,
# whose path it is told, against the MCP server in the test on a test pipe.
# The runner's JSON and Launch.cpp are built in as ws has them (wsplugin
# would bring the JSON in twice).
winshun_test(tst_cli
    SOURCES ${WS_CLI_SOURCES} plugin/runner/Json.cpp mcp/Launch.cpp
    INCLUDES cli plugin/runner mcp
    LIBRARIES wsmcp ntdll shell32 ole32 oleaut32 uuid advapi32
    DEFINITIONS WINSHUN_CLI="$<TARGET_FILE:ws>" WINSHUN_CLI_SKILL="${PROJECT_SOURCE_DIR}/skills/winshun/SKILL.md"
    DEPENDS ws)

# The pieces of the tools plugin that compute (src/tools-plugin), built in
# again: the calculator and the conversions have edges (division by zero,
# overflow, bad input) worth pinning down.
winshun_test(tst_tools
    SOURCES tools-plugin/Calc.cpp tools-plugin/Units.cpp tools-plugin/CalcHistory.cpp tools-plugin/CalcSelection.cpp tools-plugin/Color.cpp tools-plugin/Codec.cpp
    INCLUDES tools-plugin plugins-common
    LIBRARIES bcrypt
    DEFINITIONS WINSHUN_TOOLS_MANIFEST="${PROJECT_SOURCE_DIR}/plugins/winshun.tools/plugin.json")

# winshun.semantic's pieces (src/semantic-plugin), built in again: passages,
# the vector store, the model services' settings; and WinShunSemantic.exe.
winshun_test(tst_semantic
    SOURCES semantic-plugin/Chunker.cpp semantic-plugin/Store.cpp semantic-plugin/Embedder.cpp
    INCLUDES semantic-plugin plugins-sdk
    LIBRARIES Qt6::Network winhttp
    # its process is spoken to too
    DEPENDS WinShunSemantic)

# winshun.localsend's pieces (src/localsend-plugin, the wslocalsend library):
# names from other devices made safe, files written whole or not at all,
# LocalSend's HTTP and JSON, a receiver and a sender talking TLS on 127.0.0.1.
winshun_test(tst_localsend
    LIBRARIES wslocalsend
    DEFINITIONS WINSHUN_LOCALSEND_EXE="$<TARGET_FILE:WinShunLocalSend>"
    DEPENDS WinShunLocalSend
    PROPERTIES RESOURCE_LOCK localsend) # the protocol's own ports

# winshun.sync's pieces (src/sync-plugin, the wsshunsync library): ShunSync v1
# against the test vectors Mac顺 runs too (docs/shunsync-test-vectors.json),
# then three engines on 127.0.0.1 pairing, sharing and revoking.
winshun_test(tst_shunsync LIBRARIES wsshunsync DEFINITIONS SHUNSYNC_VECTORS="${PROJECT_SOURCE_DIR}/docs/shunsync-test-vectors.json")

winshun_app_test(tst_placeholder 30 --preview-results --placeholder --renderer d3d11)
winshun_test(tst_calendar SOURCES calendar-plugin/Planner.cpp calendar-plugin/Planner.h
    calendar-plugin/Clock.cpp calendar-plugin/Clock.h
    INCLUDES calendar-plugin core LIBRARIES wsplugin Qt6::QmlIntegration user32 ole32
    DEFINITIONS WINSHUN_CALENDAR_MANIFEST="${CMAKE_BINARY_DIR}/generated/winshun.calendar.json")
winshun_test(tst_yiyan DEFINITIONS YIYAN_EXE="$<TARGET_FILE:WinShunYiyan>" DEPENDS WinShunYiyan WinShunPluginHost)

# winshun.break's clock (src/break-plugin/Schedule), built in again: the
# notice, the wait for a pause in typing, long breaks, time away, quiet
# times, postpone, skip and strict, with made-up times.
winshun_test(tst_break SOURCES break-plugin/Schedule.cpp INCLUDES break-plugin)

# winshun.explorer-tabs's rules (src/explorer-tabs-plugin/Rules), built in
# again: which new folder windows become tabs, where they go, the same
# folder already open, Ctrl+Shift, a tab dragged out, Control Panel, the
# integrity level and the test-root restriction, with made-up windows.
winshun_test(tst_explorertabs
    SOURCES explorer-tabs-plugin/Rules.cpp explorer-tabs-plugin/Hider.cpp explorer-tabs-plugin/Closer.cpp
            explorer-tabs-plugin/Session.cpp explorer-tabs-plugin/Modules.cpp
    INCLUDES explorer-tabs-plugin
    LIBRARIES psapi)

# winshun.gestures's rules (src/gestures-plugin/Gesture), built in again:
# the directions and circles a drag draws, the actions as written, the
# rules kept as JSON and which holds where, 1.0's settings read in, the
# corners and edges of the screen, the programs left alone.
winshun_test(tst_gestures
    SOURCES gestures-plugin/Gesture.cpp gestures-plugin/BlackScreen.cpp
    INCLUDES gestures-plugin plugins-sdk
    LIBRARIES Qt6::Gui user32 gdi32 powrprof)

# The gestures' 生成二维码: every version of code it makes, read back by zxing.
winshun_test(tst_qrencode
    SOURCES gestures-plugin/QrEncode.cpp capture/QrCode.cpp
    INCLUDES gestures-plugin capture
    LIBRARIES Qt6::Gui ZXing)

# The gestures' settings window: its drawing pad takes a press only where the
# pad is what is pressed (not under the page's tabs, nor under an open panel);
# and every setting it saves is one the plugin passes on to Win顺.
winshun_test(tst_gesturepad
    # GestureEditor's file picker
    SOURCES gestures-plugin/editor/GestureEditor.cpp gestures-plugin/editor/RuleModels.cpp gestures-plugin/editor/PadReader.cpp
            gestures-plugin/Gesture.cpp app/platform/ShellDialogs.cpp app/platform/DragOut.cpp
    INCLUDES gestures-plugin gestures-plugin/editor plugins-sdk app
    LIBRARIES wscore Qt6::Quick dwmapi
    # The plugin's manifest: Win顺 keeps only the settings declared in it (the test reads its list of them).
    DEFINITIONS GESTURES_MANIFEST="${PROJECT_SOURCE_DIR}/src/gestures-plugin/package/plugin.json"
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software" ENVIRONMENT_MODIFICATION
               "QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

# winshun.expander's rules (src/expander-plugin/Expander), built in again:
# the abbreviations its setting lists, the one typed text ends with (its
# case, the longest, after a word or not) and the programs left alone.
winshun_test(tst_expander SOURCES expander-plugin/Expander.cpp INCLUDES expander-plugin LIBRARIES user32)

# winshun.otp (src/otp-plugin): the codes, the files it imports, the file it
# keeps the keys in, built in again; then the program itself over its pipe.
winshun_test(tst_otp
    SOURCES otp-plugin/Otp.cpp otp-plugin/Import.cpp otp-plugin/Store.cpp
    INCLUDES otp-plugin plugins-sdk
    LIBRARIES bcrypt crypt32 user32
    DEFINITIONS WINSHUN_OTP_EXE="$<TARGET_FILE:WinShunOtp>"
    DEPENDS WinShunOtp)

# winshun.deskbox (src/deskbox-plugin): layout persistence & snapping, pinyin
# matcher & natural sort, dry-run/execute/undo auto-organizer (including
# reparse-point safety), Direct2D software renderer & hit testing, hostUi specs,
# manifest validation, end-to-end JSON-RPC lifecycle, and --preview PNG export.
winshun_test(tst_deskbox
    SOURCES deskbox-plugin/Model.cpp deskbox-plugin/Matcher.cpp deskbox-plugin/SmartBox.cpp
            deskbox-plugin/Organizer.cpp deskbox-plugin/BoxRenderer.cpp
            deskbox-plugin/ConflictCheck.cpp deskbox-plugin/PhosphorIcons.cpp
            deskbox-plugin/WallpaperBlur.cpp
            deskbox-plugin/PopupMenu.cpp deskbox-plugin/DesktopLayer.cpp
            deskbox-plugin/ShellBridge.cpp deskbox-plugin/ManagerUi.cpp
    INCLUDES deskbox-plugin plugins-sdk core
    LIBRARIES wscore wsplugin Qt6::Gui d2d1 dwrite windowscodecs shcore shell32 shlwapi ole32 oleaut32 user32 gdi32 uxtheme psapi winmm imm32
    DEFINITIONS WINSHUN_DESKBOX_EXE="$<TARGET_FILE:WinShunDeskBox>"
                WINSHUN_DESKBOX_MANIFEST="${PROJECT_SOURCE_DIR}/src/deskbox-plugin/package/plugin.json"
                WINSHUN_DESKBOX_PHOSPHOR_FONT="${PROJECT_SOURCE_DIR}/src/deskbox-plugin/icons/PhosphorDeskBox.ttf"
                WINSHUN_DESKBOX_UI_FONT="${PROJECT_SOURCE_DIR}/resources/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"
    DEPENDS WinShunDeskBox)

# winshun.topmost's windows (src/topmost-plugin/Pins) and the line round one
# on top (Border), built in again: which windows are the user's, the switch
# itself and the line's pieces, on windows of the test's own.
winshun_test(tst_topmost
    SOURCES topmost-plugin/Pins.cpp topmost-plugin/Border.cpp topmost-plugin/Note.cpp
    INCLUDES topmost-plugin
    LIBRARIES user32 gdi32 dwmapi d2d1 dwrite shcore advapi32
    DEFINITIONS WINSHUN_TOPMOST_EXE="$<TARGET_FILE:WinShunTopmost>"
    DEPENDS WinShunTopmost)

# winshun.window-find's matcher/rules/layout (Matcher), UIA scanner/actions
# (UiaScanner), highlight overlay (HighlightMark), and end-to-end JSON-RPC
# lifecycle of WinShunWindowFind.exe against off-screen cross-process controls.
winshun_test(tst_windowfind
    SOURCES window-find-plugin/Matcher.cpp window-find-plugin/UiaScanner.cpp
            window-find-plugin/HighlightMark.cpp window-find-plugin/PopupWindow.cpp
            window-find-plugin/FocusWatch.cpp
    INCLUDES window-find-plugin plugins-common core
    LIBRARIES wsplugin Qt6::Gui user32 gdi32 comctl32 dwmapi d2d1 dwrite shcore ole32 oleaut32 oleacc uiautomationcore psapi advapi32
    DEFINITIONS WINSHUN_WINDOWFIND_EXE="$<TARGET_FILE:WinShunWindowFind>"
                WINSHUN_WINDOWFIND_MANIFEST="${PROJECT_SOURCE_DIR}/src/window-find-plugin/package/plugin.json"
    DEPENDS WinShunWindowFind)

# winshun.mic-feedback (src/mic-feedback-plugin): audio level/gating DSP
# (Meter), Kaldi Fbank/LFR/CMVN/WAV (Fbank), post-processing & hotword
# dictionary (TextPostProcess), zero-hook trigger state machine (VoiceTrigger),
# cloud URL/model helpers (CloudAsr), local CTC/token decoding (LocalAsr),
# voice history store (HistoryStore), Dynamic Pill overlay (Overlay),
# manifest validation, and end-to-end JSON-RPC lifecycle of WinShunMicFeedback.exe.
winshun_test(tst_micfeedback
    SOURCES mic-feedback-plugin/Meter.cpp mic-feedback-plugin/Fbank.cpp
            mic-feedback-plugin/TextPostProcess.cpp mic-feedback-plugin/VoiceTrigger.cpp
            mic-feedback-plugin/VoiceCommand.cpp mic-feedback-plugin/TextInjector.cpp
            mic-feedback-plugin/CloudAsr.cpp mic-feedback-plugin/LocalAsr.cpp
            mic-feedback-plugin/GpuAsr.cpp
            mic-feedback-plugin/HistoryStore.cpp mic-feedback-plugin/Overlay.cpp
            mic-feedback-plugin/SessionMonitor.cpp
    INCLUDES mic-feedback-plugin plugin plugins-sdk core ${PROJECT_SOURCE_DIR}/third_party/miniz
    LIBRARIES wsplugin miniz sherpa_onnx_headers d2d1 dwrite ole32 shell32 shcore shlwapi user32 gdi32 winhttp bcrypt ws2_32
    DEFINITIONS WINSHUN_MICFEEDBACK_EXE="$<TARGET_FILE:WinShunMicFeedback>"
                WINSHUN_MICFEEDBACK_MANIFEST="${PROJECT_SOURCE_DIR}/src/mic-feedback-plugin/package/plugin.json"
    DEPENDS WinShunMicFeedback)

# winshun.archive (src/archive-plugin): its index of the names inside archives
# (Index), built in again; the reading of archives (libarchive, linked into
# the plugin's program with the C runtime) is asked of WinShunArchive.exe
# itself, on the small archives of fixtures/archives.
winshun_test(tst_archive
    SOURCES archive-plugin/Index.cpp core/TextUtil.cpp
    INCLUDES archive-plugin archive-reader plugins-common core
    DEFINITIONS WINSHUN_ARCHIVE_EXE="$<TARGET_FILE:WinShunArchive>"
                WINSHUN_ARCHIVE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/archives"
    DEPENDS WinShunArchive)

# The preview of archives (GitHub #739): the list the document reader makes of
# what is inside one (WinShunExtract.exe itself, asked through DocExtractor,
# on the small archives of fixtures/archives and some made by the test) and the
# tree the preview shows of it (src/core/ArchiveTree).
winshun_test(tst_archivepreview
    LIBRARIES wscore miniz psapi
    DEFINITIONS WINSHUN_ARCHIVE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/archives"
    DEPENDS WinShunExtract)

# The pages of a PDF in the preview (GitHub #813): what the document reader
# draws of them (WinShunExtract.exe, kept open through DocExtractor), the thread
# that asks for it (src/app/PdfPageRenderer) and where each page is (PdfPageModel).
winshun_test(tst_pdfpreview
    SOURCES app/PdfPageModel.cpp app/PdfPageModel.h app/PdfPageRenderer.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Quick
    DEPENDS WinShunExtract)

# winshun.bookmarks (src/bookmarks-plugin/Bookmarks), built in again: reading
# Bookmarks files, the folder text, percent-decoding, matching, scoring,
# the 50-row cap and the "nothing found" rows.
winshun_test(tst_bookmarks
    SOURCES bookmarks-plugin/Bookmarks.cpp bookmarks-plugin/History.cpp bookmarks-plugin/Firefox.cpp core/Pinyin.cpp
            core/PinyinTable.cpp
    INCLUDES bookmarks-plugin plugins-sdk core
    LIBRARIES winsqlite3)

# winshun.kill's processes (src/kill-plugin/Processes, GitHub #517), built in
# again: which are listed for the words typed, what a row says, and ending one
# or a tree of processes the test starts itself (in a job ended with it).
winshun_test(tst_kill SOURCES kill-plugin/Processes.cpp INCLUDES kill-plugin LIBRARIES ntdll dwmapi version)

# winshun.translate's logic (src/translate-plugin/Translate), built in again:
# the target language, the DeepL and chat requests, reading the answers and
# the services' errors, and the rows in both languages; the production HTTP
# path against local servers that stall before headers or in the body.
winshun_test(tst_translate
    SOURCES translate-plugin/Translate.cpp translate-plugin/Dictionary.cpp translate-plugin/Http.cpp
    INCLUDES translate-plugin plugins-sdk plugins-common ${PROJECT_SOURCE_DIR}/third_party/miniz
    LIBRARIES Qt6::Network winhttp iphlpapi winsqlite3 miniz bcrypt
    DEFINITIONS WINSHUN_TRANSLATE_MANIFEST="${PROJECT_SOURCE_DIR}/src/translate-plugin/package/plugin.json"
    DEPENDS WinShunTranslate)

# winshun.localmodel's pieces (src/localmodel-plugin, the wslocalmodel
# library), with no model: GGUF files of the test's own, the recommended
# models against the manifest, llama-server's arguments and log, the relay
# on 127.0.0.1 (passed on, refused, answered itself), the engine without a
# model, and a download that breaks off and goes on, against local servers.
winshun_test(tst_localmodel
    INCLUDES plugins-sdk
    LIBRARIES wslocalmodel
    DEFINITIONS WINSHUN_LOCALMODEL_MANIFEST="${PROJECT_SOURCE_DIR}/src/localmodel-plugin/package/plugin.json"
                WINSHUN_LOCALMODEL_EXE="$<TARGET_FILE:WinShunLocalModel>"
    DEPENDS WinShunLocalModel)

# The backup service (src/app/Backup) as Win顺's tools backup_export and
# backup_restore use it for the cloud backup plugin (GitHub #276), and the
# restore that waits for the parts to be chosen (GitHub #502), on a profile
# in a temporary folder and credentials of the test's own.
winshun_test(tst_backupservice
    SOURCES app/Backup.cpp app/BackupFiles.cpp app/BackupSecrets.cpp app/Settings.cpp app/platform/IniStore.cpp
    # Backup.h is a QML element: QtQml's headers for the macros, not the module
    # (linking it has CMake scan this target for QML imports, of which it has none).
    INCLUDES app $<TARGET_PROPERTY:Qt6::Qml,INTERFACE_INCLUDE_DIRECTORIES>
    LIBRARIES wscore miniz Qt6::Gui advapi32 bcrypt)

# 多台电脑同步 (src/app/SettingsSync): two profiles in temporary folders, with
# real settings and favorites, through a shared folder and the plugin's tools.
winshun_test(tst_settingssync
    SOURCES app/SettingsSync.cpp app/SettingsSyncFiles.cpp app/BackupFiles.cpp app/Settings.cpp app/platform/IniStore.cpp
    INCLUDES app
    LIBRARIES wscore miniz Qt6::Gui)

# winshun.cloudbackup (src/cloudbackup-plugin, GitHub #276), built in again:
# the backups' names, WebDAV and GitHub against a local server that keeps the
# files in memory, and WinShunCloudBackup.exe over its protocol with the test
# as Win顺 (backup_export, backup_restore from the plugin's worker thread).
winshun_test(tst_cloudbackup
    SOURCES cloudbackup-plugin/Cloud.cpp cloudbackup-plugin/Http.cpp
    INCLUDES cloudbackup-plugin plugins-sdk
    LIBRARIES Qt6::Network winhttp
    DEPENDS WinShunCloudBackup)

# The plugin system (src/plugin): manifests, items, zero-code, the catalog,
# and plugin processes started through the runner WinShunPluginHost.exe,
# played by plugin_fake.exe (no Qt, as a plugin would be); both paths are
# told to the test.
add_executable(plugin_fake plugin_fake.cpp)
target_link_libraries(plugin_fake PRIVATE wsplugin_lite)
winshun_standalone(plugin_fake)
add_executable(sdk_settings_demo sdk_settings_demo.cpp)
target_include_directories(sdk_settings_demo PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk)
target_link_libraries(sdk_settings_demo PRIVATE winshun_options)
set_target_properties(sdk_settings_demo PROPERTIES WIN32_EXECUTABLE FALSE)
winshun_standalone(sdk_settings_demo)
winshun_test(tst_pluginsdk
    INCLUDES plugins-sdk
    DEFINITIONS WINSHUN_SDK_SETTINGS_DEMO="$<TARGET_FILE:sdk_settings_demo>"
    DEPENDS sdk_settings_demo)
# Who may open the pipe of an elevated runner (website 9af88c2d).
winshun_test(tst_elevatedpipe LIBRARIES wsplugin advapi32)
winshun_test(tst_plugin
    # ... and a Scintilla editor's selection
    SOURCES app/platform/Power.cpp # Power: the power tool, with the test's performer
            app/platform/SelectedText.cpp app/platform/ComWorker.cpp # the selected_text and replace_selection tools
            app/platform/Paster.cpp app/platform/Foreground.cpp
            app/platform/ScintillaText.cpp)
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
target_include_directories(tst_plugin PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
target_link_libraries(tst_plugin PRIVATE wsplugin miniz Qt6::Test advapi32 powrprof) # miniz: the test writes zips to install; the others: Power
target_compile_definitions(tst_plugin PRIVATE
    WINSHUN_PLUGIN_HOST="$<TARGET_FILE:WinShunPluginHost>"
    WINSHUN_PLUGIN_FAKE="$<TARGET_FILE:plugin_fake>"
    WINSHUN_TEST_PLUGINS="${CMAKE_CURRENT_SOURCE_DIR}/plugins"
    WINSHUN_SOURCE_PLUGINS="${PROJECT_SOURCE_DIR}/plugins"
    WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_compile_options(tst_plugin PRIVATE /bigobj) # as tst_core
add_dependencies(tst_plugin WinShunPluginHost plugin_fake)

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
winshun_test(tst_clipimport
    SOURCES app/ClipImport.cpp app/CopyQFiles.cpp app/ClipImage.cpp app/ClipImportJob.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Gui
    DEFINITIONS WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
# Backing the clipboard history up and restoring it: a real store through a
# zip and into another's place; what is no backup turned away.
winshun_test(tst_clipbackup SOURCES app/ClipBackupFiles.cpp app/BackupFiles.cpp INCLUDES app LIBRARIES wscore miniz Qt6::Gui)

# Image exports and upload file names, with a real store and Shell data object.
winshun_test(tst_clipfiles SOURCES app/ClipFiles.cpp app/platform/DragOut.cpp INCLUDES app LIBRARIES wscore Qt6::Gui)

# picture_edit: a plugin's picture lent to the annotation editor and written back.
winshun_test(tst_pictureedits SOURCES app/PictureEdits.cpp INCLUDES app LIBRARIES Qt6::Gui)

# Picking the whole clipboard list (Ctrl+A, delete all): ClipModel with a real store.
winshun_test(tst_clipselect
    SOURCES app/ClipModel.cpp app/ClipThumbnailProvider.cpp app/PictureFile.cpp app/ColorText.cpp
    INCLUDES app
    LIBRARIES wscore Qt6::Quick ole32 windowscodecs)
# Let ctest find the Qt DLLs without a deploy step.

# The in-app update (Updater): the update service's answer, downloads from
# mirrors then GitHub checked by size and SHA-256 (a fake server on
# 127.0.0.1), the version resource, unpacking a portable zip safely, and
# WinShunUpdate.exe's swap of a portable copy's files (data kept, rolled back),
# and a whole run of it: the new version started, also one that asks for
# administrator rights (GitHub #274).
winshun_test(tst_updater
    SOURCES app/UpdatePackage.cpp app/platform/IniStore.cpp app/platform/Http.cpp updater/Swap.cpp
    INCLUDES app updater
    LIBRARIES wscore miniz version winhttp ws2_32)
# WinShun.exe as the helper sees it, for its whole run (tst_updater_fakeapp.cpp);
# no Qt and the C runtime linked in, so that a copy runs from any folder.
add_executable(tst_updater_fakeapp WIN32 tst_updater_fakeapp.cpp)
target_link_libraries(tst_updater_fakeapp PRIVATE winshun_options)
winshun_standalone(tst_updater_fakeapp)
target_compile_definitions(tst_updater PRIVATE WINSHUN_UPDATE_EXE="$<TARGET_FILE:WinShunUpdate>"
    WINSHUN_FAKE_APP_EXE="$<TARGET_FILE:tst_updater_fakeapp>")
add_dependencies(tst_updater WinShunUpdate tst_updater_fakeapp)

# Delta updates (app/UpdateDelta): made with the release tool's code, applied
# with Win顺's, and refused cleanly when anything does not fit.
winshun_test(tst_updatedelta
    SOURCES app/UpdateDelta.cpp app/UpdateDeltaMake.cpp app/UpdatePackage.cpp app/platform/IniStore.cpp app/platform/Http.cpp
    INCLUDES app
    LIBRARIES wscore miniz zstd_full version winhttp ws2_32)

# A Scoop install (core/ScoopInstall): detection, the stable "current" path
# (real directory junctions), and bucket/winshun.json.
winshun_test(tst_scoopinstall
    INCLUDES core
    LIBRARIES wscore
    DEFINITIONS WINSHUN_BUCKET_MANIFEST="${PROJECT_SOURCE_DIR}/bucket/winshun.json")

# Clipboard pinning: real native formats on a private window station, WIC
# file decoding, asynchronous provenance and physical multi-monitor placement.
# The history's watcher and winshun.sync's (ClipboardWin) on the same station.
winshun_test(tst_pinclipboard
    SOURCES capture-plugin/PinImage.cpp capture-plugin/FileClip.cpp app/PictureFile.cpp app/ClipImage.cpp
            app/platform/ClipboardWatcher.cpp app/platform/Paster.cpp app/platform/Foreground.cpp
            sync-plugin/ClipboardWin.cpp
    INCLUDES capture-plugin capture app
    LIBRARIES wscore wscapture wsshunsync Qt6::Gui user32 gdi32 shell32 shcore ole32 windowscodecs version
    DEFINITIONS WINSHUN_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
    PROPERTIES RESOURCE_LOCK clipboard ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_FORCE_STDERR_LOGGING=1")

# The cross-process clipboard view rejects malformed/unbounded UI frames. Its list holds some of
# the rows only (DisplayRows).
winshun_test(tst_clipboarddisplay
    SOURCES app/DisplayProfile.cpp app/DisplayRows.cpp app/DisplayRows.h
    INCLUDES app
    LIBRARIES Qt6::Core Qt6::Gui)

# The capture's key map (src/capture/CaptureKeys.h): defaults, the settings text,
# matching, and which keys a user may give to which action (#187).
winshun_test(tst_capturekeys INCLUDES capture LIBRARIES Qt6::Gui)

# Customizable clipboard panel shortcuts (#530): defaults, parsing, shifted
# matching, validation rules, virtual-key conversion, and INI persistence.
winshun_test(tst_clipboardkeys SOURCES app/Settings.cpp app/platform/IniStore.cpp INCLUDES app LIBRARIES wscore Qt6::Gui)

# PrtScn taken from the Snipping Tool and kept (#322, src/capture/PrintScreen and
# the registry watch the screenshot plugin keeps it with): on a key of its own
# under HKCU\Software\WinShunTest, never the real Control Panel\Keyboard.
winshun_test(tst_printscreen
    SOURCES app/platform/RegistryWatch.cpp
    INCLUDES app/platform core
    LIBRARIES wscapture Qt6::Core advapi32 user32)

# Pin history cycling (#446) and visual overview model (#868): recall ordering,
# edit/close refresh, PNG compression generation guard, eviction, visible byte
# usage, pinned-vs-capture provenance, hidden-window thumbnail guard, and
# rendering on-disk CaptureHistory shots.
winshun_test(tst_pinhistory
    SOURCES capture-plugin/CapturePinHistory.cpp capture-plugin/CapturePinHistory.h
    INCLUDES capture-plugin
    LIBRARIES wscapture Qt6::Qml
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# 晾衣绳 (src/capture/Clothesline): where the pictures hang, when the line comes
# down and goes back, and what hangs with its files (only its own are deleted).
winshun_test(tst_clothesline LIBRARIES wscapture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# 拼图 (#802, src/capture/Collage): where each picture goes down or across,
# the bounds of gaps and size, and the pixels of the whole and its preview.
winshun_test(tst_collage LIBRARIES wscapture)

# Pin groups (#451): pure group store CRUD/cycling/JSON serialization plus real
# PinManager visibility switching, moving, non-destructive deletion, and closeOthers.
winshun_test(tst_pingroups
    SOURCES capture/PinManager.cpp capture/PictureSave.cpp capture/PinWindow.cpp
    INCLUDES app core
    LIBRARIES wscapture dwmapi gdi32 imm32 shcore user32
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")

# The pins come back after a restart (#629, src/capture/PinKeep): the folder
# and its list (only its own files are deleted), the files' round trip, where
# a pin goes when its monitor is gone, and the real PinManager keeping pins
# as they change and bringing them back without the focus.
winshun_test(tst_pinkeep
    SOURCES capture/PinManager.cpp capture/PictureSave.cpp capture/PinWindow.cpp
    INCLUDES app core
    LIBRARIES wscapture dwmapi gdi32 imm32 shcore user32
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")

# Save-back image writing (#427) and PDF export: format filter, atomic
# PNG/JPEG/BMP/TIFF/PDF encoding, multi-page slicing, and read-only protection.
winshun_test(tst_picturewrite
    SOURCES app/PictureFile.cpp
    INCLUDES app
    LIBRARIES wscapture wsextract pdfium webp ole32 windowscodecs
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Dialog search bar suggestion sources (#438): selective source filtering,
# deduplication, folder-picker gating, and all-off blocking focus and Down.
winshun_test(tst_dialogbarsuggestions INCLUDES app LIBRARIES wscore)

# Which file manager folder a file dialog goes to (Ctrl+G, by itself): the
# window used last first, minimized or in the tray too (#561), and the next
# one when Ctrl+G is pressed again (#553).
winshun_test(tst_jumptargets INCLUDES app LIBRARIES wscore)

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

winshun_test(tst_pluginui
    SOURCES ${pluginui_app_dir}/Phosphor.cpp ${pluginui_app_dir}/Phosphor.h ${pluginui_app_dir}/platform/WindowEffects.cpp
            ${pluginui_app_dir}/platform/WindowEffects.h ${pluginui_app_dir}/platform/Foreground.cpp
            ${pluginui_app_dir}/platform/Foreground.h ${pluginui_app_dir}/platform/DragOut.cpp ${pluginui_app_dir}/platform/DragOut.h
            ${pluginui_app_dir}/platform/ShellDialogs.cpp ${pluginui_app_dir}/platform/IniStore.cpp
            ${pluginui_app_dir}/platform/IniStore.h)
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
set_tests_properties(tst_pluginui PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software" ENVIRONMENT_MODIFICATION
    "QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>/../plugins")

# The product's files in the tests above are not compiled again (Settings.cpp was, for ten tests): a test links the object
# that WinShun.exe or the screenshot's DLL is made of. A test keeps listing what it needs as sources. One that is a QML module
# registers the types in its sources, so it compiles them itself.
function(winshun_share_objects)
    foreach(owner IN ITEMS WinShun WinShunCaptureApp)
        get_target_property(folder ${owner} SOURCE_DIR)
        get_target_property(sources ${owner} SOURCES)
        foreach(source IN LISTS sources)
            if(source MATCHES "\\.cpp$" AND NOT source MATCHES "^\\$|/build/")
                cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${folder}" NORMALIZE)
                if(NOT DEFINED "object_${source}")
                    cmake_path(RELATIVE_PATH source BASE_DIRECTORY "${folder}" OUTPUT_VARIABLE object)
                    string(REPLACE "../" "__/" object "${object}")
                    string(REPLACE "." "\\." object "${object}")
                    set("object_${source}" "$<FILTER:$<TARGET_OBJECTS:${owner}>,INCLUDE,/${owner}\\.dir/(\\./)?${object}\\.obj$>")
                endif()
            endif()
        endforeach()
    endforeach()
    get_property(targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(sources ${target} SOURCES)
        get_target_property(qml_module ${target} QT_QML_MODULE_URI)
        if(NOT sources OR qml_module)
            continue()
        endif()
        set(own "")
        set(shared "")
        foreach(source IN LISTS sources)
            set(file "${source}")
            cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
            string(REGEX REPLACE "\\.h$" ".cpp" implementation "${file}")
            if(NOT DEFINED "object_${implementation}")
                list(APPEND own "${source}")
            elseif(file STREQUAL implementation)
                list(APPEND shared "${object_${file}}")
            endif() # else a header whose moc output is in that object
        endforeach()
        if(shared)
            set_target_properties(${target} PROPERTIES SOURCES "${own};${shared}" WINSHUN_SHARES_OBJECTS TRUE)
        endif()
    endforeach()
endfunction()
winshun_share_objects()

# How tools/test.py runs them: each function of a test by itself, all side by side, each on a desktop of its own that nobody
# sees. Three kinds cannot: those that need the user's desktop (the front, the pointer, the screen's picture), those that
# measure time, and tests whose functions build on each other ("whole": to be taken apart, not added to).
function(winshun_test_label label)
    foreach(test IN LISTS ARGN)
        set_property(TEST ${test} APPEND PROPERTY LABELS "${label}")
    endforeach()
endfunction()
winshun_test_label(desktop tst_paster tst_onboarding)
winshun_test_label(desktop:goesByEnterAndByButton tst_dialogrules)
winshun_test_label(desktop:goesToAFile tst_dialogrules)
winshun_test_label(desktop:describesAWindow tst_dialogrules)
winshun_test_label(desktop:wpfWindow tst_dialogrules)
winshun_test_label(desktop:revealInSaveDialog tst_filedialog)
winshun_test_label(desktop:selectionInOpenAndSaveDialogs tst_filedialog)
winshun_test_label(desktop:crossProcessWin32AndUiaControls tst_windowfind)
winshun_test_label(alone:keys tst_numberhints)
winshun_test_label(whole tst_shellmenu)

# For every test above: Qt's DLLs, and why it failed. Started with no console, as ctest is from a script or an AI, a Qt
# test otherwise tells the debugger alone, and "Failed" is all there is.
get_property(tests DIRECTORY PROPERTY TESTS)
set_property(TEST ${tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION
    "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>" "QT_FORCE_STDERR_LOGGING=set:1")

# ---- tools/test.py (tools/testscope/README.md) ----

# In every Qt test and the WinShun.exe they start: which functions ran, which files were read. Not in what users get, which is
# linked by itself (WinShunShipped).
add_library(wsscope OBJECT "${PROJECT_SOURCE_DIR}/tools/testscope/scope.cpp")
target_compile_options(wsscope PRIVATE /utf-8 /W4 /WX /GS-)
target_compile_definitions(wsscope PRIVATE UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
set_target_properties(wsscope PROPERTIES AUTOMOC OFF)
add_executable(testscope "${PROJECT_SOURCE_DIR}/tools/testscope/testscope.cpp")
target_link_libraries(testscope PRIVATE winshun_options advapi32 user32)
winshun_standalone(testscope)

# test_objects: everything compiled, nothing linked. test-programs.txt: what each program is made of.
function(winshun_describe_programs)
    winshun_targets_below("${PROJECT_SOURCE_DIR}" targets)
    set(objects "")
    set(description "")
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(NOT type MATCHES "EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY" OR target MATCHES "^(wsbench|WinShunMemReport|WinShunClockReport|WinShunOcrTest|WinShunShipped|recording-probe)$")
            continue()
        endif()
        get_target_property(links ${target} LINK_LIBRARIES)
        winshun_linked_targets(linked ${links})
        if(NOT "winshun_options" IN_LIST linked) # third-party
            continue()
        endif()
        if(type STREQUAL "EXECUTABLE" AND (target STREQUAL "WinShun" OR target MATCHES "^tst_") AND NOT target STREQUAL "tst_updater_fakeapp")
            target_sources(${target} PRIVATE $<TARGET_OBJECTS:wsscope>)
            target_link_options(${target} PRIVATE /OPT:REF,NOICF) # one function to an address
        endif()
        get_target_property(needs ${target} MANUALLY_ADDED_DEPENDENCIES)
        if(NOT needs)
            set(needs "")
        endif()
        list(APPEND objects $<TARGET_OBJECTS:${target}>)
        string(APPEND description "T ${target} ${type} $<TARGET_FILE:${target}>\nD ${needs}\nC $<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>\n"
            "O $<JOIN:$<TARGET_OBJECTS:${target}>,\nO >\n")
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/test-programs.txt" CONTENT "${description}")
    add_custom_target(test_objects DEPENDS ${objects})
endfunction()
winshun_describe_programs()
