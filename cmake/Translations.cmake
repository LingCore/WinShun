# Keep the source and output arguments relative. lrelease reads them in the
# system code page, which may not be able to represent the checkout path.
function(winshun_translations target resource catalog)
    set(outputs)
    get_filename_component(name "${catalog}" NAME)
    foreach(lang IN ITEMS en ru zh_TW)
        set(source "${catalog}_${lang}.ts")
        set(qm "${CMAKE_CURRENT_BINARY_DIR}/${name}_${lang}.qm")
        file(RELATIVE_PATH relative "${CMAKE_CURRENT_SOURCE_DIR}" "${qm}")
        add_custom_command(OUTPUT "${qm}"
            COMMAND Qt6::lrelease -silent "${source}" -qm "${relative}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            VERBATIM)
        list(APPEND outputs "${qm}")
    endforeach()
    qt_add_resources(${target} "${resource}" PREFIX /i18n
        BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES ${outputs})
endfunction()
