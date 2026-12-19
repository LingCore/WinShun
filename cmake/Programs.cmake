# What the programs beside WinShun.exe and the plugins have in common.

# winshun_version_info(<target> <description> [DATA <id> <type> <file>]...)
#
# The program's icon and version resource (resources/version.rc.in), named after the target. DATA:
# more resources, each a file under the source tree, given relative to resources/.
function(winshun_version_info target version_description)
    set(version_name "${target}")
    set(version_data "")
    set(data_files "")
    set(rest ${ARGN})
    while(rest)
        list(POP_FRONT rest word id type file)
        if(NOT word STREQUAL "DATA" OR NOT EXISTS "${PROJECT_SOURCE_DIR}/resources/${file}")
            message(FATAL_ERROR "winshun_version_info(${target}): DATA <id> <type> <file> expected, not \"${word} ${id} ${type} ${file}\"")
        endif()
        string(APPEND version_data "${id} ${type} \"${file}\"\n")
        list(APPEND data_files "${PROJECT_SOURCE_DIR}/resources/${file}")
    endwhile()
    set(rc "${CMAKE_BINARY_DIR}/generated/version/${target}.rc")
    configure_file("${PROJECT_SOURCE_DIR}/resources/version.rc.in" "${rc}" @ONLY)
    target_sources(${target} PRIVATE "${rc}")
    # The files it names are looked for in the include folders; the resource compiler tells nobody that
    # it read them.
    set_source_files_properties("${rc}" PROPERTIES INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/resources"
        OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/resources/app.ico;${data_files}")
endfunction()

# winshun_standalone(<target> [<description> [DATA ...]])
#
# Plain Win32 with the C runtime linked in and no Qt: it starts in milliseconds, from any folder. With a
# description it is a program and gets its version resource; without, a library of such programs.
function(winshun_standalone target)
    set_target_properties(${target} PROPERTIES AUTOMOC OFF MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(ARGN)
        winshun_version_info(${target} ${ARGN})
    endif()
endfunction()

# winshun_window_qml(<files variable> <images variable> SHARED <name>... OWN <file>...)
#
# The QML of a plugin's window: the controls of Win顺's own module it uses (src/app/qml; the ones every
# window has are there unasked), the 界面风格 with their pictures, and its own files, all under the
# names they have in Win顺: the window's module has the URI WinShun too (another process, so no clash).
function(winshun_window_qml files_variable images_variable)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "SHARED;OWN")
    set(qml_dir "${PROJECT_SOURCE_DIR}/src/app/qml")
    set(files "")
    foreach(name IN ITEMS Theme Hook UiScale WindowEdge HoverTip HoverTipBody HoverTipWindow DropMenu Glyph GlyphFont TitleBar
                          FlatButton FocusRing Caret ListScrollBar ListWheelScroll ScrollPixelAlignment LISTS arg_SHARED)
        list(APPEND files "${qml_dir}/${name}.qml")
    endforeach()
    foreach(file IN LISTS arg_OWN)
        cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND files "${file}")
    endforeach()
    foreach(file IN LISTS files)
        cmake_path(GET file FILENAME name)
        set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
    endforeach()
    set_source_files_properties("${qml_dir}/Theme.qml" PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
    file(GLOB themes CONFIGURE_DEPENDS "${qml_dir}/themes/*/*.qml")
    file(GLOB images CONFIGURE_DEPENDS "${qml_dir}/themes/*/*.png")
    foreach(file IN LISTS themes images)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${qml_dir}" OUTPUT_VARIABLE alias)
        set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${alias}")
    endforeach()
    set_source_files_properties(${themes} PROPERTIES QT_QML_SKIP_QMLDIR_ENTRY TRUE)
    set(${files_variable} ${files} ${themes} PARENT_SCOPE)
    set(${images_variable} ${images} PARENT_SCOPE)
endfunction()

# winshun_window(<target> SOURCES <file>... SHARED <name>... OWN <file>... [LIBRARIES <library>...])
#
# The DLL with a plugin's window (src/plugins-common/PluginWindow.h), built on the Qt of the Win顺 it is
# installed into; the plugin's exe loads it (QtHost.h). SHARED and OWN as for winshun_window_qml.
function(winshun_window target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCES;SHARED;OWN;LIBRARIES")
    winshun_window_qml(qml images SHARED ${arg_SHARED} OWN ${arg_OWN})
    set(app_dir "${PROJECT_SOURCE_DIR}/src/app")
    set(sources "${app_dir}/Phosphor.cpp")
    foreach(name IN ITEMS SystemTheme PhosphorGlyph StyleHook WindowFrame platform/ClipboardTextMime platform/DragOut platform/Foreground
                          platform/HotPages platform/IdleTrim)
        list(APPEND sources "${app_dir}/${name}.cpp" "${app_dir}/${name}.h")
    endforeach()
    list(APPEND sources "${app_dir}/platform/ShellDialogs.cpp" "${app_dir}/platform/WindowEffects.cpp")
    qt_add_library(${target} SHARED ${arg_SOURCES} ${sources})
    qt_add_qml_module(${target} URI WinShun VERSION 1.0 NO_PLUGIN NO_IMPORT_SCAN NO_GENERATE_EXTRA_QMLDIRS
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/WinShun" QML_FILES ${qml} RESOURCES ${images})
    # Bytecode only, no QML compiled to C++: that C++ calls QML's private interfaces, which change between
    # Qt versions, and the plugin has to run on whichever Qt 6 the Win顺 it is installed into comes with.
    set_target_properties(${target} PROPERTIES QT_QMLCACHEGEN_ARGUMENTS "--only-bytecode")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${app_dir}" "${PROJECT_SOURCE_DIR}/src/plugins-common")
    target_link_libraries(${target} PRIVATE winshun_options wscore ${arg_LIBRARIES} Qt6::Gui Qt6::Qml Qt6::Quick
        advapi32 comctl32 dwmapi gdi32 imm32 ole32 oleaut32 psapi shell32 shcore shlwapi user32 uxtheme)
    winshun_phosphor(${target})
endfunction()

# winshun_window_starter(<target> <description>)
#
# The plugin's exe beside that DLL: stub/main.cpp, which finds Win顺's Qt and loads it (QtHost.h). A
# program without a console, for all that it has a wmain.
function(winshun_window_starter target description)
    add_executable(${target} WIN32 stub/main.cpp "${PROJECT_SOURCE_DIR}/resources/plugin.manifest")
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src/plugins-common")
    target_link_libraries(${target} PRIVATE winshun_options)
    target_link_options(${target} PRIVATE /ENTRY:wmainCRTStartup)
    winshun_standalone(${target} "${description}")
endfunction()

# The icons (src/app/Phosphor.h): in WinShun.exe's resources there, so in a window's own DLL too.
function(winshun_phosphor target)
    set(fonts "${PROJECT_SOURCE_DIR}/third_party/phosphor")
    qt_add_resources(${target} "${target}_phosphor" PREFIX /fonts BASE "${fonts}" FILES "${fonts}/Phosphor.ttf" "${fonts}/Phosphor-Fill.ttf")
endfunction()

# winshun_library_plugin(<id> [PROGRAMS <target>...] [FILES <from> <to in the package>...] [NEEDS_THIS_VERSION])
#
# An official plugin of the plugin library (设置 › 插件 › 插件库), from its own CMakeLists.txt: the build
# puts together in library-plugins/<id> what its package will hold, the files of package/ with its
# programs and FILES. scripts/release.ps1 zips each folder into <id>-<version>.wsplugin; wsbench reads
# them there. Each program notes where it crashed (CrashNote.h), one with a window in its DLL. NEEDS_THIS_VERSION: plugin.json's minWinShun becomes the version being built, for a
# plugin that uses what came with it, or is built on its Qt.
set_property(GLOBAL PROPERTY winshun_library_plugins "")
set_property(GLOBAL PROPERTY winshun_library_programs "")
set(library_plugins_dir "${CMAKE_BINARY_DIR}/library-plugins")
function(winshun_library_plugin id)
    cmake_parse_arguments(PARSE_ARGV 1 arg "NEEDS_THIS_VERSION" "" "PROGRAMS;FILES")
    set(to "${library_plugins_dir}/${id}")
    set(stage FOLDER "${CMAKE_CURRENT_SOURCE_DIR}/package" "${to}")
    if(arg_NEEDS_THIS_VERSION)
        set(source "${CMAKE_CURRENT_SOURCE_DIR}/package/plugin.json")
        set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
        file(READ "${source}" manifest)
        string(JSON manifest SET "${manifest}" minWinShun "\"${PROJECT_VERSION}\"")
        file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/generated/${id}.json" CONTENT "${manifest}\n")
        list(APPEND stage FILE "${CMAKE_BINARY_DIR}/generated/${id}.json" "${to}/plugin.json")
    endif()
    foreach(program IN LISTS arg_PROGRAMS)
        list(APPEND stage FILE "$<TARGET_FILE:${program}>" "${to}/$<TARGET_FILE_NAME:${program}>")
        get_target_property(type ${program} TYPE)
        if(program MATCHES "App$" OR (type STREQUAL "EXECUTABLE" AND NOT TARGET ${program}App)) # not a window's starter
            target_sources(${program} PRIVATE "${PROJECT_SOURCE_DIR}/src/plugins-common/CrashNote.cpp"
                "${PROJECT_SOURCE_DIR}/src/app/platform/CodeAddress.cpp")
        endif()
    endforeach()
    while(arg_FILES)
        list(POP_FRONT arg_FILES from name)
        cmake_path(ABSOLUTE_PATH from BASE_DIRECTORY "${PROJECT_SOURCE_DIR}")
        list(APPEND stage FILE "${from}" "${to}/${name}")
    endwhile()
    set_property(GLOBAL APPEND PROPERTY winshun_library_plugins "${stage}")
    set_property(GLOBAL APPEND PROPERTY winshun_library_programs "${arg_PROGRAMS}")
endfunction()

# Once every plugin has been added: the target library_plugins.
function(winshun_stage_library_plugins)
    get_property(stage GLOBAL PROPERTY winshun_library_plugins)
    get_property(programs GLOBAL PROPERTY winshun_library_programs)
    winshun_stage(library_plugins ${stage} DEPENDS ${programs})
endfunction()
