set(app_dir ${PROJECT_SOURCE_DIR}/src/app)
qt_add_library(wsocrsearch STATIC OcrStore.cpp OcrStore.h OcrSource.cpp OcrSource.h
    OcrWorker.cpp OcrWorker.h
    ${app_dir}/platform/PaddleOcr.cpp ${app_dir}/platform/OcrTable.cpp ${app_dir}/platform/OcrFiles.cpp ${app_dir}/PictureFile.cpp)
target_include_directories(wsocrsearch PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${app_dir})
target_link_libraries(wsocrsearch PUBLIC wscore Qt6::Gui Qt6::Sql PRIVATE wsextract pdfium wsonnx windowscodecs)
# Traditional to simplified Chinese characters for search: OpenCC's
# data/dictionary/TSCharacters.txt (Apache-2.0) as published at commit
# 5c764a5a886f46eb365656ed91a0410d7162fac6, unchanged (SHA-256
# 9ff46a7d30e5765375eb13d33f2b03a34d298913caf2b120380679f33ae1642d).
# Its license goes into the package (licenses/opencc.txt).
qt_add_resources(wsocrsearch "ocr_search_opencc" PREFIX /ocr-search BASE "${PROJECT_SOURCE_DIR}/third_party/opencc"
    FILES "${PROJECT_SOURCE_DIR}/third_party/opencc/TSCharacters.txt")

winshun_window_starter(WinShunOcrSearch "Win顺 图片文字搜索")

winshun_window(WinShunOcrSearchApp
    SOURCES OcrMain.cpp OcrController.cpp OcrController.h ${PROJECT_SOURCE_DIR}/src/capture-plugin/Protocol.cpp
            ${app_dir}/SavedWindowSize.cpp ${app_dir}/SavedWindowSize.h ${app_dir}/platform/IniStore.cpp ${app_dir}/platform/IniStore.h
    SHARED ToggleSwitch ToggleGlow InputBox
    OWN qml/OcrSearchWindow.qml qml/OcrLibraryPane.qml qml/OcrFolderRow.qml qml/OcrIssuesPopup.qml qml/OcrSearchPane.qml
        qml/OcrResultRow.qml qml/OcrPreviewPane.qml
    LIBRARIES wsocrsearch)

qt_add_lupdate(WinShunOcrSearchApp LUPDATE_TARGET ocr_search_lupdate
    TS_FILES i18n/ocr-search_en.ts i18n/ocr-search_ru.ts i18n/ocr-search_zh_TW.ts SOURCES OcrSource.cpp OcrWorker.cpp OcrStore.cpp)
winshun_translations(WinShunOcrSearchApp ocr_search_translation i18n/ocr-search)

# Content providers (commands[].contentSearch) are not in 0.17.0.
winshun_library_plugin(winshun.ocr-search PROGRAMS WinShunOcrSearch WinShunOcrSearchApp NEEDS_THIS_VERSION
    FILES third_party/miniz/LICENSE licenses/miniz.txt third_party/opencc/LICENSE licenses/opencc.txt)
