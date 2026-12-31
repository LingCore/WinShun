# Reading the text out of documents (Word, Excel, PowerPoint, PDF). The
# parsers (wsextract) run in WinShunExtract.exe, a sandboxed process the app
# starts (src/core/DocExtractor), never in the app itself; tools and tests
# link them directly. The app shares only the headers of what goes over the
# pipe (wsextract_api).

# PDFium, prebuilt (github.com/bblanchon/pdfium-binaries, BSD-3 and Apache-2.0,
# its third-party licenses in licenses/), downloaded once per build folder.
set(PDFIUM_BUILD 8086)
set(PDFIUM_SHA256 1fd8af952832dbb0eb16d9249f68fe09e5f5ebf7c3dd9f6066ea2720cc28487d)
set(PDFIUM_DIR "${CMAKE_BINARY_DIR}/_deps/pdfium-${PDFIUM_BUILD}" CACHE INTERNAL "")
if(NOT EXISTS "${PDFIUM_DIR}/bin/pdfium.dll")
    set(archive "${CMAKE_BINARY_DIR}/_deps/pdfium-win-x64-${PDFIUM_BUILD}.tgz")
    winshun_download(
        "https://github.com/bblanchon/pdfium-binaries/releases/download/chromium/${PDFIUM_BUILD}/pdfium-win-x64.tgz"
        "${archive}" "${PDFIUM_SHA256}")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${PDFIUM_DIR}")
endif()
add_library(pdfium SHARED IMPORTED GLOBAL)
set_target_properties(pdfium PROPERTIES
    IMPORTED_LOCATION "${PDFIUM_DIR}/bin/pdfium.dll"
    IMPORTED_IMPLIB "${PDFIUM_DIR}/lib/pdfium.dll.lib"
    INTERFACE_INCLUDE_DIRECTORIES "${PDFIUM_DIR}/include")
# Next to every program of the build (they all go to the build folder).
file(COPY "${PDFIUM_DIR}/bin/pdfium.dll" DESTINATION "${CMAKE_BINARY_DIR}")

add_library(miniz STATIC ${PROJECT_SOURCE_DIR}/third_party/miniz/miniz.c)
target_include_directories(miniz PUBLIC ${PROJECT_SOURCE_DIR}/third_party/miniz)
target_compile_definitions(miniz PUBLIC MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)

add_library(wsextract_api INTERFACE)
target_include_directories(wsextract_api INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

add_library(wsextract STATIC
    Cfb.cpp Cfb.h
    Doc.cpp
    DocText.h
    Epub.cpp
    ExcelDate.h
    Extract.cpp Extract.h
    Formats.h
    Markup.cpp
    Mhtml.cpp
    Ofd.cpp
    Ooxml.cpp
    Pdf.cpp PdfFile.h
    PdfPages.cpp PdfPages.h
    Ppt.cpp
    Protocol.h
    Psd.cpp
    Render.h
    Rtf.cpp
    Source.h
    TableProtocol.h
    Writer.cpp Writer.h
    Xls.cpp
    Xml.cpp Xml.h
    Zip.cpp Zip.h
)
target_link_libraries(wsextract
    PUBLIC wsextract_api winshun_options
    PRIVATE miniz pdfium)
# pdfium.dll is loaded with the first PDF (Pdf.cpp), so a program starts without it.
target_link_libraries(wsextract INTERFACE delayimp)
target_link_options(wsextract INTERFACE /DELAYLOAD:pdfium.dll)

# What is inside an archive, for the preview: libarchive (cmake/Libarchive.cmake,
# the build with the DLL runtime, this program's) behind the reading of
# src/archive-reader that the archive search plugin has too. Only this program
# links it: the parsers above are built into the tests without it.
winshun_libarchive(DYNAMIC_RUNTIME)
add_library(wsarchivelist STATIC
    ArchiveList.cpp ArchiveList.h
    ArchiveProtocol.h
    ${PROJECT_SOURCE_DIR}/src/archive-reader/Lister.cpp ${PROJECT_SOURCE_DIR}/src/archive-reader/Lister.h)
target_include_directories(wsarchivelist PRIVATE ${PROJECT_SOURCE_DIR}/src/archive-reader)
target_link_libraries(wsarchivelist PUBLIC wsextract_api winshun_options wsarchive_deps_dll)
# A static library does not wait for what an interface library it links builds
# (the headers of libarchive come with that); a program does.
add_dependencies(wsarchivelist wsarchive_deps_dll)

# The manifest only adds the segment heap (merged with the linker's own).
add_executable(WinShunExtract WIN32 main.cpp Thumbnails.cpp Thumbnails.h ThumbnailProtocol.h WinShunExtract.manifest)
target_link_libraries(WinShunExtract PRIVATE wsextract wsarchivelist ole32 shell32)

install(TARGETS WinShunExtract RUNTIME DESTINATION .)
install(FILES "${PDFIUM_DIR}/bin/pdfium.dll" DESTINATION .)
