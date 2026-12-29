# winshun.capture (GitHub #138): the screenshot and screen recording, a
# plugin of the plugin library rather than a part of WinShun.exe.
# WinShunCapture.exe is a starter without Qt (stub/main.cpp): it finds Win顺's
# Qt where Win顺 is installed (WS_APP_DIR) and loads WinShunCaptureApp.dll,
# the plugin itself, built on that Qt. The build stages both, with the
# package's files, into library-plugins/winshun.capture.

# The table model of 复制为表格 (PaddleOcr::readTable): SLANet_plus, PaddleOCR's
# (Apache 2.0), as RapidAI publishes it for ONNX Runtime with its words in the
# file. It says a table's rows, columns and merged cells; the words in them
# are read by Win顺's own OCR. Downloaded once per build folder and staged
# into the package's table\.
set(WS_TABLE_MODEL "${CMAKE_BINARY_DIR}/_deps/slanet-plus.onnx" CACHE INTERNAL "")
if(NOT EXISTS "${WS_TABLE_MODEL}")
    winshun_download("https://www.modelscope.cn/models/RapidAI/RapidTable/resolve/v2.0.0/slanet-plus.onnx"
        "${WS_TABLE_MODEL}" "d57a942af6a2f57d6a4a0372573c696a2379bf5857c45e2ac69993f3b334514b")
endif()
add_executable(WinShunCapture stub/main.cpp
    ${PROJECT_SOURCE_DIR}/resources/plugin.manifest)
target_include_directories(WinShunCapture PRIVATE ${PROJECT_SOURCE_DIR}/src/plugins-common)
target_link_libraries(WinShunCapture PRIVATE winshun_options)
winshun_standalone(WinShunCapture "Win顺 截图与录屏")

# The capture's C++ (src/capture, wscapture) and its QML (qml/), with the
# common controls they use from WinShun's own module (src/app/qml): built
# into this one, whose URI is WinShun too (another process, so no clash).
set(app_dir ${PROJECT_SOURCE_DIR}/src/app)
set(own_qml)
foreach(name IN ITEMS CaptureOverlay AnnotateToolbar AnnotateToolIcon AnnotateStylePanel AnnotateSmartHint AnnotateLayer AnnotateObjects AnnotateGuides
                      EditWindow EditPinBar EditCropFrame OcrPanel OcrBubble KeyAgainHint LongCapturePanel RecordingPanel RecordingButton RecordingOptions CaptureOptions CaptureSettingsWindow CaptureSaveButton
                      SettingsSearch CaptureKeyHints CaptureKeyList CaptureSizeBox PresenterOverlay PresenterToolbar PinGroupPrompt
                      FormulaPanel CollagePanel PinHistoryPanel CaptureToolbarButtons CaptureToolbarEditor CaptureCodeMarks
                      CaptureButtonIcon CaptureButtonPopup CaptureFamilyButton CaptureFamilyMenu CaptureCornerHandles)
    list(APPEND own_qml "qml/${name}.qml")
endforeach()
winshun_window(WinShunCaptureApp
    SOURCES
        PluginMain.cpp
        CaptureApp.cpp CaptureApp.h CaptureAppPinHistory.cpp
        CaptureCollage.cpp CaptureCollage.h
        CapturePinHistory.cpp CapturePinHistory.h
        OcrBubbleWatch.cpp OcrBubbleWatch.h
        LineHost.cpp LineHost.h
        FileClip.cpp FileClip.h
        LineWindow.cpp LineWindow.h
        LineZoom.cpp LineZoom.h LineHanger.cpp LineHanger.h LayeredPicture.cpp LayeredPicture.h
        PinImage.cpp PinImage.h
        CapturePreview.cpp CapturePreview.h ToolbarPreview.cpp OcrPreview.cpp CollagePreview.cpp PinHistoryPreview.cpp LongCapturePreview.cpp OverlayPixelsPreview.cpp OverlayLatencyPreview.cpp LinePreview.cpp TaskViewPreview.cpp PresenterPreview.cpp WinShiftSPreview.cpp PinKeyLook.h
        RawClicks.cpp RawClicks.h
        RawKeys.cpp RawKeys.h
        Protocol.cpp Protocol.h
        PluginShell.cpp PluginShell.h
        PresenterHost.cpp PresenterHost.h
        ${app_dir}/PhosphorAliases.h ${app_dir}/PhosphorIcons.generated.h
        ${app_dir}/TrayMenu.cpp ${app_dir}/TrayMenu.h
        ${app_dir}/PictureFile.cpp ${app_dir}/PictureFile.h
        ${app_dir}/ClipImage.cpp ${app_dir}/ClipImage.h
        ${app_dir}/platform/HotkeyText.h
        ${app_dir}/platform/ShortcutCapture.cpp ${app_dir}/platform/ShortcutCapture.h
        ${app_dir}/platform/Integrity.cpp ${app_dir}/platform/Integrity.h
        ${app_dir}/platform/PaddleOcr.cpp ${app_dir}/platform/PaddleOcr.h
        ${app_dir}/platform/FormulaReader.cpp ${app_dir}/platform/FormulaReader.h
        ${app_dir}/platform/OcrTable.cpp ${app_dir}/platform/OcrTable.h
        ${app_dir}/platform/OcrFiles.cpp ${app_dir}/platform/OcrFiles.h
        ${app_dir}/platform/RegistryWatch.cpp ${app_dir}/platform/RegistryWatch.h
        ${app_dir}/platform/UiStall.cpp ${app_dir}/platform/UiStall.h
        ${app_dir}/platform/ThreadCalls.cpp ${app_dir}/platform/ThreadCalls.h
        ${app_dir}/platform/CodeAddress.cpp ${app_dir}/platform/CodeAddress.h
        ${PROJECT_SOURCE_DIR}/src/core/DiagnosticLog.cpp
        ${PROJECT_SOURCE_DIR}/src/core/Win32Util.cpp
        CaptureSettings.cpp CaptureSettings.h
        ${app_dir}/SavedWindowSize.cpp ${app_dir}/SavedWindowSize.h
        ${app_dir}/platform/IniStore.cpp ${app_dir}/platform/IniStore.h # capture.ini, state.ini off the GUI thread
        ${app_dir}/HotkeyRule.h
        ../capture/Capture.cpp ../capture/Capture.h
        ../capture/CaptureSurfaceBridge.cpp ../capture/CaptureSurfaceBridge.h
        ../capture/DisplayPulse.cpp ../capture/DisplayPulse.h
        ../capture/CaptureImage.cpp ../capture/CaptureImage.h
        ../capture/CapturePointer.cpp ../capture/CapturePointer.h
        ../capture/AnnotationModel.cpp ../capture/AnnotationModel.h
        ../capture/AnnotationCanvas.cpp ../capture/AnnotationCanvas.h
        ../capture/CaptureSession.cpp ../capture/CaptureSession.h
        ../capture/CaptureEditor.cpp ../capture/CaptureEditor.h
        ../capture/CaptureOcr.cpp ../capture/CaptureOcr.h
        ../capture/CaptureFormula.cpp ../capture/CaptureFormula.h
        ../capture/FormulaView.cpp ../capture/FormulaView.h
        ../capture/LongCapture.cpp ../capture/LongCapture.h
        ../capture/Recorder.cpp ../capture/Recorder.h
        ../capture/PinManager.cpp ../capture/PinManager.h
        ../capture/PictureSave.cpp ../capture/PictureSave.h
        ../capture/PinWindow.cpp ../capture/PinWindow.h
        ../capture/Presenter.cpp ../capture/Presenter.h
        ../capture/LaserTrailItem.cpp ../capture/LaserTrailItem.h
    SHARED ToggleSwitch ToggleGlow InputBox CenteredNumber KeyCap HotkeyRecorder SettingsSection SettingsSectionLead SettingRow SettingSlider
           SettingRowMarks SettingRowTip PageTabs ScopeTabs ScopeTabSub ScopeTabPluginSub
    OWN ${own_qml}
    LIBRARIES wscapture wsformula wsonnx d2d1 dxgi windowscodecs mfplat mfreadwrite mfuuid delayimp winmm)
target_include_directories(WinShunCaptureApp PRIVATE ${app_dir}/platform ${PROJECT_SOURCE_DIR}/src/core)
target_link_options(WinShunCaptureApp PRIVATE /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll)

# Embedded English and Russian translations, as in the host.
# cmake --build --preset release --target update_translations.
qt_add_lupdate(WinShunCaptureApp LUPDATE_TARGET capture_lupdate
    TS_FILES i18n/capture_en.ts i18n/capture_ru.ts i18n/capture_zh_TW.ts
    SOURCES ${PROJECT_SOURCE_DIR}/src/capture/AnnotationCommands.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/AnnotationFormat.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/AnnotationStyles.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/CaptureKeys.h
            ${PROJECT_SOURCE_DIR}/src/capture/CountdownWindow.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/PictureWrite.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/PinGroups.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/PinKeyCard.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/PinTranslateChrome.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/PinTranslateChrome.h
            ${PROJECT_SOURCE_DIR}/src/capture/Recording.cpp
            ${PROJECT_SOURCE_DIR}/src/capture/RecordingWorker.cpp
    OPTIONS -source-language zh_CN -no-obsolete -locations none)
winshun_translations(WinShunCaptureApp capture_translations i18n/capture)

# 截图时响快门声 (tools/make_shutter_sound.py).
qt_add_resources(WinShunCaptureApp "capture_sounds"
    PREFIX /sounds
    BASE "${PROJECT_SOURCE_DIR}/resources/sounds"
    FILES "${PROJECT_SOURCE_DIR}/resources/sounds/shutter.wav")

# Of what is compiled into WinShunCaptureApp.dll; Qt, ONNX Runtime and the OCR models are Win顺's.
# 公式识别 draws formulas with MicroTeX and the Latin Modern Math font's outlines.
winshun_library_plugin(winshun.capture PROGRAMS WinShunCapture WinShunCaptureApp
    FILES third_party/zxing-cpp/LICENSE licenses/zxing-cpp.txt
          third_party/miniz/LICENSE licenses/miniz.txt
          third_party/libwebp/COPYING licenses/libwebp.txt
          third_party/microtex/LICENSE licenses/microtex.txt
          third_party/microtex/res/GUST-FONT-LICENSE.txt licenses/latinmodern-math.txt
          "${WS_TABLE_MODEL}" table/slanet-plus.onnx
          third_party/ppocr/LICENSE licenses/paddleocr.txt)
# It also comes with Win顺, beside WinShun.exe: the first-run guide installs it from there, with no
# network (Onboarding::copyOfCapture); the library updates it from then on.
install(DIRECTORY "${library_plugins_dir}/winshun.capture" DESTINATION library-plugins)
