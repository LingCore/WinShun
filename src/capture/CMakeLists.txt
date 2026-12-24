# The screen capture's parts that need no QML: the geometry the tests check (Geometry), the pictures (Grabber: Windows.
# Graphics.Capture through C++/WinRT from the Windows SDK, BitBlt; Hdr), the
# windows on the screen (WindowSnapshot) and the PrtScn takeover
# (PrintScreen), and the annotations' core (Annotation*: the document, its
# commands, the compositor that draws tiles and exports, the project format
# and the tools' styles) and the editing
# window's zoom and tile arithmetic (EditView), and the smart redaction's
# rules (SmartRedact), and the long screenshot's stitching, scrolling and
# diagnostics (Scroll*), and stage 7's
# parts that need no QML: the pins' turning, collapsing and text picking
# (PinTools), the small features (CaptureTools), the QR reader (QrCode), the
# UI Automation probe (UiaProbe), the elements read from the frozen picture
# (PictureElements), the delayed capture's countdown
# (CountdownWindow) and a pin's key card (GitHub #343: PinKeyCard), and the keys a recording shows (GitHub #98: Keycaps, which
# keys and rows; KeycapRender, their picture; KeyStream, the hooks while
# recording), and the recording's pointer trail (CursorTrail, its line;
# CursorArt, the pointer drawn over it as Windows shows it), and the
# formula's LaTeX that 公式识别 reads, tidies and writes as MathML and
# Typst (Latex, LatexSymbols, LatexExport). What the
# overlays bind to (CaptureSession, CaptureImage) and the controller
# (Capture) are in this folder too, but built into WinShun's QML module
# (src/app/CMakeLists.txt), which registers their types.
#
# zxing-cpp 3.1.1 (Apache-2.0, third_party/zxing-cpp: the library's core/ and
# its LICENSE as released, the new writers' libzint left out) reads the QR codes
# (QrCode). Its writers are on for the tests, which make their own codes; a
# static library, so a program without them links none. EXCLUDE_FROM_ALL keeps
# its install rules out of ours.
find_package(Threads REQUIRED)
set(ZXING_READERS ON)
set(ZXING_WRITERS OLD) # the writer the tests use; the new one needs libzint
foreach(format 1D AZTEC DATAMATRIX MAXICODE PDF417) # QR codes are all that is read
    set(ZXING_ENABLE_${format} OFF)
endforeach()
set(ZXING_C_API OFF)
set(ZXING_EXPERIMENTAL_API OFF)
set(ZXING_UNIT_TESTS OFF)
add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/zxing-cpp/core ${CMAKE_BINARY_DIR}/third_party/zxing-cpp/core EXCLUDE_FROM_ALL)
# No moc and no precompiled header for it: the project's Chinese path broke
# Ninja on the PCH's ".\\" output, and the library has nothing for moc.
set_target_properties(ZXing PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF DISABLE_PRECOMPILE_HEADERS ON)

add_library(wscapture STATIC
    Geometry.cpp Geometry.h
    Hdr.cpp Hdr.h
    Recording.cpp Recording.h
    RecordingAudio.cpp RecordingAudio.h
    RecordingWorker.cpp RecordingWorker.h
    GifExport.cpp GifExport.h
    RecordingPointer.cpp RecordingPointer.h
    CursorTrail.cpp CursorTrail.h
    CursorArt.cpp CursorArt.h
    Keycaps.cpp Keycaps.h
    KeycapRender.cpp KeycapRender.h
    KeyStream.cpp KeyStream.h
    PrintScreen.cpp PrintScreen.h
    WindowSnapshot.cpp WindowSnapshot.h
    Grabber.cpp Grabber.h
    EditView.cpp EditView.h
    Align.cpp Align.h
    Annotation.cpp Annotation.h
    AnnotationCommands.cpp AnnotationCommands.h
    AnnotationRender.cpp AnnotationRender.h
    PictureBlur.cpp PictureBlur.h
    AnnotationFormat.cpp AnnotationFormat.h
    AnnotationStyles.cpp AnnotationStyles.h
    SmartRedact.cpp SmartRedact.h
    TranslateOverlay.cpp TranslateOverlay.h
    ScrollStitcher.cpp ScrollStitcher.h
    ScrollInput.cpp ScrollInput.h
    ScrollAutoEngine.cpp ScrollAutoEngine.h
    ScrollGrabber.cpp ScrollGrabber.h
    ScrollDiagnostics.cpp ScrollDiagnostics.h
    QrCode.cpp QrCode.h
    CodeMarks.cpp CodeMarks.h
    PinTools.cpp PinTools.h
    OcrTextMap.cpp OcrTextMap.h
    PinGroups.cpp PinGroups.h
    PinKeep.cpp PinKeep.h
    Clothesline.cpp Clothesline.h
    Collage.cpp Collage.h
    PinHistory.cpp PinHistory.h
    PictureWrite.cpp PictureWrite.h
    SavePrefs.h
    RoundedCorners.cpp RoundedCorners.h
    CaptureTools.cpp CaptureTools.h
    HoverMotion.h
    LineWeight.h
    CaptureHistory.cpp CaptureHistory.h
    CaptureAutoSave.cpp CaptureAutoSave.h
    UiaProbe.cpp UiaProbe.h
    PictureElements.cpp PictureElements.h
    CountdownWindow.cpp CountdownWindow.h
    PinKeyCard.cpp PinKeyCard.h
    PinPill.cpp PinPill.h
    PinTranslateChrome.cpp PinTranslateChrome.h
    CaptureDiagnostics.cpp CaptureDiagnostics.h
    LaserTrail.cpp LaserTrail.h
    LiveStroke.cpp LiveStroke.h
    PresenterState.h
    Latex.cpp LatexExport.cpp Latex.h
    LatexSymbols.cpp LatexSymbols.h
)
target_include_directories(wscapture PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# miniz: the projects' zip (AnnotationFormat). webp: PictureWrite. ole32: UI Automation (ScrollInput).
target_link_libraries(wscapture PUBLIC winshun_options Qt6::Gui
    PRIVATE miniz webp ZXing::ZXing windowsapp windowscodecs d3d11 d2d1 dxgi mfplat mfreadwrite mfuuid oleaut32 dwmapi user32 gdi32 advapi32 ole32 shell32 winmm)

# 公式识别's formulas drawn as TeX draws them (FormulaPicture): MicroTeX with
# Latin Modern Math (third_party/microtex), the font's outlines in the
# library, for the capture plugin and tst_formula only.
add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/microtex ${CMAKE_BINARY_DIR}/third_party/microtex EXCLUDE_FROM_ALL)
add_library(wsformula STATIC FormulaPicture.cpp FormulaPicture.h)
target_include_directories(wsformula PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wsformula PUBLIC winshun_options Qt6::Gui PRIVATE microtex Qt6::Svg)
qt_add_resources(wsformula "microtex_font"
    PREFIX /microtex
    BASE "${PROJECT_SOURCE_DIR}/third_party/microtex/res"
    FILES "${PROJECT_SOURCE_DIR}/third_party/microtex/res/latinmodern-math.clm2")

# Optional media components: Windows N still starts and takes screenshots.
target_link_options(wscapture INTERFACE /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll)
target_link_libraries(wscapture PRIVATE delayimp)
