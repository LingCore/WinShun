# WinShunArchive.exe: the winshun.archive plugin for the plugin library
# (package/, "压缩包搜索"; not in the setup), a resident C++ plugin on the
# single-header SDK (src/plugins-sdk/winshun.h): finds files by name inside
# zip, 7z, rar, tar and other archives. No Qt, the C runtime linked in.
# Reading archives is libarchive's (cmake/Libarchive.cmake: built from its
# release tarball with zlib and liblzma, static), through src/archive-reader,
# which the document reader's preview of archives is built on too. What it keeps of them and
# how it searches that (Index) is plain C++ that tests/tst_archive.cpp builds
# in again; the reading itself the test asks of the program (--list, --take).
winshun_libarchive()
add_executable(WinShunArchive
    main.cpp
    Index.cpp Index.h
    ${PROJECT_SOURCE_DIR}/src/core/TextUtil.cpp ${PROJECT_SOURCE_DIR}/src/core/TextUtil.h
    ${PROJECT_SOURCE_DIR}/src/archive-reader/Lister.cpp ${PROJECT_SOURCE_DIR}/src/archive-reader/Lister.h
)
target_include_directories(WinShunArchive PRIVATE ${PROJECT_SOURCE_DIR}/src/core ${PROJECT_SOURCE_DIR}/src/archive-reader ${PROJECT_SOURCE_DIR}/src/plugins-sdk
    ${PROJECT_SOURCE_DIR}/src/plugins-common)
target_link_libraries(WinShunArchive PRIVATE winshun_options wsarchive_deps psapi)
winshun_standalone(WinShunArchive "Win顺 压缩包搜索")
# list_files, the plugins' tool it lists the archives with, is not in 0.46.0.
# The licenses are of what is linked in.
list(GET WS_LIBARCHIVE_LICENSES 0 libarchive_license)
list(GET WS_LIBARCHIVE_LICENSES 1 xz_license)
list(GET WS_LIBARCHIVE_LICENSES 2 zlib_license)
winshun_library_plugin(winshun.archive PROGRAMS WinShunArchive NEEDS_THIS_VERSION
    FILES "${libarchive_license}" licenses/libarchive.txt "${xz_license}" licenses/xz.txt "${zlib_license}" licenses/zlib.txt)
