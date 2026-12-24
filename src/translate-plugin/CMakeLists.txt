# WinShunTranslate.exe: the winshun.translate plugin ("翻译") for the plugin
# library, a resident C++ plugin on the single-header SDK
# (src/plugins-sdk/winshun.h): "tr sentence" through the user's own DeepL or
# OpenAI-compatible service (WinHTTP). No Qt, the C runtime linked in. The
# logic (Translate) is plain C++ that tests/tst_translate.cpp builds in again.
add_executable(WinShunTranslate
    main.cpp
    Dictionary.cpp Dictionary.h
    Http.cpp Http.h
    Translate.cpp Translate.h
)
target_include_directories(WinShunTranslate PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-sdk ${PROJECT_SOURCE_DIR}/src/plugins-common ${PROJECT_SOURCE_DIR}/third_party/miniz)
target_link_libraries(WinShunTranslate PRIVATE winshun_options winhttp iphlpapi winsqlite3 miniz bcrypt)
winshun_standalone(WinShunTranslate "Win顺 翻译")
winshun_library_plugin(winshun.translate PROGRAMS WinShunTranslate FILES third_party/miniz/LICENSE licenses/miniz.txt)
