# winshun_stage(<target>
#     [FOLDER <from> <to>]...   what is in a folder, into another
#     [FILE <from> <to>]...     a file, under the name given
#     [DEPENDS <target>...])    last
#
# Files put together in the build folder at every build, in the order given, the unchanged ones left
# alone. One process does all of it: "cmake -E copy" starts a program per file, which for the 70 of
# the library plugins was five seconds of every build. <from> may hold generator expressions.
function(winshun_stage target)
    set(script "cmake_minimum_required(VERSION 3.21)\n")
    # The paths go in as [==[ ]==]: the C++ runtime's comes with backslashes.
    set(depends "")
    set(rest ${ARGN})
    while(rest)
        list(POP_FRONT rest kind)
        if(kind STREQUAL "DEPENDS")
            set(depends ${rest})
            break()
        endif()
        list(POP_FRONT rest from to)
        if(kind STREQUAL "FOLDER")
            string(APPEND script "file(COPY [==[${from}/]==] DESTINATION [==[${to}]==])\n")
        elseif(kind STREQUAL "FILE")
            get_filename_component(folder "${to}" DIRECTORY)
            string(APPEND script
                "file(MAKE_DIRECTORY [==[${folder}]==])\n"
                "file(COPY_FILE [==[${from}]==] [==[${to}]==] ONLY_IF_DIFFERENT)\n")
        else()
            message(FATAL_ERROR "winshun_stage(${target}): FOLDER, FILE or DEPENDS expected, not \"${kind}\"")
        endif()
    endwhile()
    set(file "${CMAKE_BINARY_DIR}/generated/stage-${target}.cmake")
    file(GENERATE OUTPUT "${file}" CONTENT "${script}")
    add_custom_target(${target} ALL
        COMMAND ${CMAKE_COMMAND} -P "${file}"
        DEPENDS ${depends}
        COMMENT "Staging ${target}"
        VERBATIM)
endfunction()
