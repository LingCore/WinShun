# Precompiled headers: Qt, the standard library and windows.h are parsed once instead of by each of
# some 2,700 compilations (most of a small file's time). One header per Qt layer, shared by every
# target that links that layer: each takes 200 to 400 MB, so never one per target.
#
# Sources still include what they use: configure with -DWINSHUN_PCH=OFF to see that they do.
option(WINSHUN_PCH "Compile with precompiled headers" ON)

# The targets whose settings a target compiles with: those it links, and what they pass on.
function(winshun_linked_targets out)
    set(queue ${ARGN})
    set(seen "")
    while(queue)
        list(POP_FRONT queue name)
        if(NOT TARGET "${name}" OR name IN_LIST seen)
            continue()
        endif()
        list(APPEND seen "${name}")
        get_target_property(passed_on "${name}" INTERFACE_LINK_LIBRARIES)
        if(passed_on)
            list(APPEND queue ${passed_on})
        endif()
    endwhile()
    set(${out} "${seen}" PARENT_SCOPE)
endfunction()

# Every target made in a folder and the ones below it.
function(winshun_targets_below folder out)
    get_property(found DIRECTORY "${folder}" PROPERTY BUILDSYSTEM_TARGETS)
    get_property(below DIRECTORY "${folder}" PROPERTY SUBDIRECTORIES)
    foreach(next IN LISTS below)
        winshun_targets_below("${next}" more)
        list(APPEND found ${more})
    endforeach()
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

# The shared header is C++: a target's C sources (miniz, ufbx) go without.
function(winshun_c_sources_without_header target)
    get_target_property(sources ${target} SOURCES)
    get_target_property(folder ${target} SOURCE_DIR)
    list(FILTER sources INCLUDE REGEX "\\.c$")
    foreach(source IN LISTS sources)
        get_filename_component(source "${source}" ABSOLUTE BASE_DIR "${folder}")
        set_source_files_properties("${source}" TARGET_DIRECTORY ${target} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    endforeach()
endfunction()

# Called once, after the last target is made.
function(winshun_share_precompiled_headers)
    if(NOT WINSHUN_PCH OR NOT MSVC)
        return()
    endif()
    winshun_targets_below("${PROJECT_SOURCE_DIR}" targets)
    set(layers Core Gui Quick)
    set(headers_Core "${PROJECT_SOURCE_DIR}/cmake/precompiled.h")
    set(headers_Gui ${headers_Core} "<QtGui>")
    set(headers_Quick ${headers_Gui} "<QtQml>" "<QtQuick>")
    foreach(layer IN LISTS layers)
        add_library(wspch_${layer} OBJECT EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/cmake/precompiled.cpp")
        # The macros common to the layer's users and no others: one the header was made with and a user
        # lacks is a warning (C4651) in every file of it.
        target_link_libraries(wspch_${layer} PRIVATE winshun_options Qt6::${layer})
        set_target_properties(wspch_${layer} PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
        target_precompile_headers(wspch_${layer} PRIVATE ${headers_${layer}})
    endforeach()

    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        get_target_property(runtime ${target} MSVC_RUNTIME_LIBRARY) # the plugins' small programs: static runtime, no Qt
        get_target_property(opted_out ${target} DISABLE_PRECOMPILE_HEADERS)
        if(NOT type MATCHES "EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY" OR runtime OR opted_out)
            continue()
        endif()
        get_target_property(links ${target} LINK_LIBRARIES)
        winshun_linked_targets(linked ${links})
        if(NOT "winshun_options" IN_LIST linked OR "microtex" IN_LIST linked) # other compiler settings; names windows.h has as macros
            continue()
        endif()
        foreach(layer IN ITEMS Quick Gui Core)
            if("Qt6::${layer}" IN_LIST linked)
                target_precompile_headers(${target} REUSE_FROM wspch_${layer})
                winshun_c_sources_without_header(${target})
                get_target_property(borrows ${target} WINSHUN_SHARES_OBJECTS) # tests/CMakeLists.txt
                if(borrows AND NOT layer STREQUAL "Quick") # objects made with the Quick header need its object too
                    target_sources(${target} PRIVATE $<TARGET_OBJECTS:wspch_Quick>)
                endif()
                break()
            endif()
        endforeach()
    endforeach()
endfunction()
