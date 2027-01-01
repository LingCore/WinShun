# The words in pictures (platform/PaddleOcr): PP-OCRv6 tiny (PaddleOCR,
# Apache-2.0; ONNX from RapidOCR) run by ONNX Runtime (MIT), both downloaded
# once per build folder. onnxruntime.dll goes next to the programs and the
# models into ocr\; the app loads the DLL itself by its full path (Windows
# has an older onnxruntime.dll in System32), so it only needs the headers.
set(ORT_VERSION 1.30.0)
set(ORT_SHA256 30df119bd9164eaa187666d93147448fdd4a9a1a3caf83f1505daf7af2d1c5d2)
set(ORT_DIR "${CMAKE_BINARY_DIR}/_deps/onnxruntime-win-x64-${ORT_VERSION}" CACHE INTERNAL "")
if(NOT EXISTS "${ORT_DIR}/lib/onnxruntime.dll")
    # Microsoft's NuGet package of that version (the GitHub release's zip is
    # gone): its win-x64 onnxruntime.dll is byte for byte the one the zip had.
    # Only what is used is taken out, laid out as the zip was (include\, lib\).
    set(archive "${CMAKE_BINARY_DIR}/_deps/microsoft.ml.onnxruntime.${ORT_VERSION}.nupkg")
    winshun_download(
        "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/${ORT_VERSION}/microsoft.ml.onnxruntime.${ORT_VERSION}.nupkg"
        "${archive}" "${ORT_SHA256}")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${ORT_DIR}"
        PATTERNS "build/native/include/*" "runtimes/win-x64/native/onnxruntime.dll" "LICENSE" "ThirdPartyNotices.txt")
    file(MAKE_DIRECTORY "${ORT_DIR}/lib")
    file(RENAME "${ORT_DIR}/build/native/include" "${ORT_DIR}/include")
    file(RENAME "${ORT_DIR}/runtimes/win-x64/native/onnxruntime.dll" "${ORT_DIR}/lib/onnxruntime.dll")
    file(REMOVE_RECURSE "${ORT_DIR}/build" "${ORT_DIR}/runtimes") # empty folders left by the two moves
    file(REMOVE "${archive}")
endif()
add_library(onnxruntime_headers INTERFACE IMPORTED GLOBAL)
set_target_properties(onnxruntime_headers PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${ORT_DIR}/include")
file(COPY "${ORT_DIR}/lib/onnxruntime.dll" DESTINATION "${CMAKE_BINARY_DIR}")
# The DLL's loading, its threads and how a model is run (platform/OnnxRuntime),
# the same for every reader of a model: the words in pictures, formulas.
add_library(wsonnx STATIC platform/OnnxRuntime.cpp platform/OnnxRuntime.h)
target_link_libraries(wsonnx PUBLIC winshun_options Qt6::Core onnxruntime_headers)
set_target_properties(wsonnx PROPERTIES AUTOMOC OFF AUTOUIC OFF)

set(ocr_models
    "det/PP-OCRv6_det_tiny.onnx|f42c0fbd294d95eac1a550e131b277dac97462c8025fa4b6c3cec1b7894bd3d5"
    "rec/PP-OCRv6_rec_tiny.onnx|e16e242de5937ad92609223f19bc2aff3727ee40b095f996907c24749bad251b")
set(OCR_MODEL_FILES "" CACHE INTERNAL "")
foreach(model IN LISTS ocr_models)
    string(REPLACE "|" ";" model "${model}")
    list(GET model 0 path)
    list(GET model 1 hash)
    get_filename_component(name "${path}" NAME)
    set(file "${CMAKE_BINARY_DIR}/ocr/${name}")
    if(NOT EXISTS "${file}")
        winshun_download("https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv6/${path}"
            "${file}" "${hash}")
    endif()
    set(OCR_MODEL_FILES "${OCR_MODEL_FILES};${file}" CACHE INTERNAL "")
endforeach()

qt_add_executable(WinShun WIN32
    # Previews and probes, for tests and pictures: not in the program users get (WinShunShipped, below).
    probes/Preview.cpp probes/Preview.h probes/PreviewParts.h probes/PreviewPlugins.cpp probes/PreviewSettings.cpp probes/PreviewResults.cpp
    probes/PreviewSearch.cpp probes/PreviewPanel.cpp probes/PreviewClipboard.cpp probes/PreviewDropPie.cpp probes/PreviewRuntime.cpp
    probes/PluginUiPreview.cpp probes/PluginUiPreview.h
    probes/PreviewWaiting.cpp
    probes/ClipScrollBench.cpp probes/ClipScrollBench.h
    probes/ArchivePreviewProbe.cpp probes/ArchivePreviewProbe.h
    probes/PdfPreviewProbe.cpp probes/PdfPreviewProbe.h
    probes/AudioPreviewProbe.cpp probes/AudioPreviewProbe.h
    probes/HexPreviewProbe.cpp probes/HexPreviewProbe.h
    probes/ContentPaneProbe.cpp probes/ContentPaneProbe.h
    probes/ForegroundMemoryProbe.cpp probes/ForegroundMemoryProbe.h
    probes/ForegroundUseProbe.cpp probes/ForegroundUseProbe.h
    probes/IdleOpenProbe.cpp probes/IdleOpenProbe.h
    probes/LauncherSettingsProbe.cpp probes/LauncherSettingsProbe.h
    probes/MenuFirstFrameProbe.cpp probes/MenuFirstFrameProbe.h
    probes/NavigationProbe.cpp probes/NavigationProbe.h
    probes/PastePlainProbe.cpp probes/PastePlainProbe.h
    probes/PreviewInteractionProbe.cpp probes/PreviewInteractionProbe.h
    platform/WindowSearch.cpp platform/WindowSearch.h
    main.cpp
    DropPieHelper.cpp DropPieHelper.h
    AiSettings.cpp AiSettings.h
    App.cpp App.h AppParts.h AppHotkeys.cpp AppLauncherWindow.cpp AppClipboardWindow.cpp AppTyping.cpp AppDialogs.cpp
    AppSettingsWindow.cpp AppIndex.cpp AppPlugins.cpp AppAi.cpp AppTray.cpp
    platform/PluginHotkeys.cpp platform/PluginHotkeys.h
    platform/PlainHotkeys.cpp platform/PlainHotkeys.h
    ClipboardDisplay.cpp ClipboardDisplay.h ClipboardDisplayProtocol.h
    ClipboardDisplayReplica.cpp ClipboardDisplayReplica.h DisplayRows.cpp DisplayRows.h
    ClipboardKeys.h
    DisplayProfile.cpp DisplayProfile.h
    CommandLine.cpp CommandLine.h
    ColorText.cpp ColorText.h
    platform/ContentOpen.cpp platform/ContentOpen.h
    platform/ContentReportPrint.cpp platform/ContentReportPrint.h
    ContextMenuGuard.cpp ContextMenuGuard.h # a right-click on a window's top-left pixel crashed Qt Quick (QTBUG-146671)
    DialogBarVisibility.cpp DialogBarVisibility.h
    FrameReveal.cpp FrameReveal.h
    PinnedStacking.h
    Elide.cpp Elide.h
    FileIconProvider.cpp FileIconProvider.h
    DragPicture.cpp DragPicture.h
    McpClients.cpp McpClients.h
    Migration.cpp Migration.h
    Onboarding.cpp Onboarding.h
    PieGeometry.cpp PieGeometry.h
    PieLabels.cpp PieLabels.h
    Phosphor.cpp Phosphor.h PhosphorAliases.h PhosphorIcons.generated.h
    RecentFolders.cpp RecentFolders.h
    Settings.cpp Settings.h
    UiFont.cpp UiFont.h FontFile.h
    SiteIconImage.cpp SiteIconImage.h
    SvgIcon.cpp SvgIcon.h
    Switches.cpp Switches.h SwitchBackend.h
    SwitchPlugin.cpp SwitchPlugin.h
    TextField.cpp TextField.h
    ThumbnailProvider.cpp ThumbnailProvider.h
    ThumbnailHost.cpp ThumbnailHost.h ShellPixels.h
    ClipThumbnailProvider.cpp ClipThumbnailProvider.h PooledImageResponse.h
    TriggerJournal.cpp TriggerJournal.h
    TrayMenu.cpp TrayMenu.h
    WebSuggester.cpp WebSuggester.h
    platform/ClipboardTextMime.cpp platform/ClipboardTextMime.h # pasted text in the wrong medium crashed Qt (GitHub #513)
    platform/ClipboardWatcher.cpp platform/ClipboardWatcher.h
    platform/ComWorker.cpp platform/ComWorker.h
    platform/Credentials.cpp platform/Credentials.h
    platform/DialogJump.cpp platform/DialogJump.h platform/JumpTargets.h
    platform/DragOut.cpp platform/DragOut.h
    platform/DropData.cpp platform/DropData.h
    platform/ExternalPreview.cpp platform/ExternalPreview.h
    platform/ExplorerSelection.cpp platform/ExplorerSelection.h # the file selected, for 空格预览 (GitHub #637)
    platform/FileDialog.cpp platform/FileDialog.h
    platform/FileTypeName.cpp platform/FileTypeName.h
    platform/DialogRules.cpp platform/DialogRules.h
    DialogRuleStore.cpp DialogRuleStore.h
    platform/BlenderFileDialog.cpp platform/BlenderFileDialog.h
    platform/FileManagers.cpp platform/FileManagers.h
    platform/EverythingServer.cpp platform/EverythingServer.h
    platform/FolderViewHit.cpp platform/FolderViewHit.h
    platform/Foreground.cpp platform/Foreground.h
    platform/FrontKeeper.cpp platform/FrontKeeper.h
    platform/HoldWatch.cpp platform/HoldWatch.h
    platform/Http.cpp platform/Http.h
    platform/PageRead.cpp platform/PageRead.h
    platform/HardFaults.h
    platform/HotPages.cpp platform/HotPages.h
    platform/IdleTrim.cpp platform/IdleTrim.h
    platform/IniStore.cpp platform/IniStore.h # INI files written off the GUI thread: QSettings' lock waits up to 30 s
    platform/ThreadQos.h
    platform/ExitWatch.h # a way out that does not end is cut short (main)
    platform/UiStall.cpp platform/UiStall.h
    platform/CpuBusy.cpp platform/CpuBusy.h
    platform/ThreadCalls.cpp platform/ThreadCalls.h
    platform/CodeAddress.cpp platform/CodeAddress.h
    platform/CrashRecord.cpp platform/CrashRecord.h
    platform/MemoryReport.cpp platform/MemoryReport.h
    ActivityText.cpp ActivityText.h
    BackgroundStatus.cpp BackgroundStatus.h
    HealthMonitor.cpp HealthMonitor.h
    platform/AllocationTrace.cpp platform/AllocationTrace.h
    platform/MemoryCensus.cpp platform/MemoryCensus.h
    platform/ProcessUsage.cpp platform/ProcessUsage.h
    platform/InputMode.cpp platform/InputMode.h
    platform/Integrity.cpp platform/Integrity.h
    platform/KeyListener.cpp platform/KeyListener.h
    platform/PieDrop.cpp platform/PieDrop.h
    platform/ServiceCaptureSurface.cpp platform/ServiceCaptureSurface.h
    platform/ServiceDialogNav.cpp platform/ServiceDialogNav.h
    platform/ServicePaste.cpp platform/ServicePaste.h
    platform/ServiceKeyListener.cpp platform/ServiceKeyListener.h
    platform/KeyRouter.cpp platform/KeyRouter.h platform/QtKeys.h
    platform/MessageWindow.cpp platform/MessageWindow.h platform/NotificationTurns.h
    platform/MonoLogo.cpp platform/MonoLogo.h
    platform/TrayBadge.cpp platform/TrayBadge.h
    platform/NetworkNotifier.cpp platform/NetworkNotifier.h
    platform/NumberKeys.cpp platform/NumberKeys.h platform/KeyboardHook.h
    platform/CopilotKey.cpp platform/CopilotKey.h
    platform/Paster.cpp platform/Paster.h
    platform/PointerWatch.cpp platform/PointerWatch.h
    platform/Power.cpp platform/Power.h
    platform/ScreenScale.cpp platform/ScreenScale.h
    platform/ScintillaText.cpp platform/ScintillaText.h
    platform/SelectedText.cpp platform/SelectedText.h
    platform/SelectionMark.cpp platform/SelectionMark.h platform/SelectionMarkPicture.h
    platform/PreviewHelper.cpp platform/PreviewHelper.h platform/PreviewHost.cpp platform/PreviewHost.h
    platform/Shell.cpp platform/Shell.h platform/ShellDialogs.cpp
    platform/ShellContextMenu.cpp platform/ShellContextMenu.h
    platform/ShellMenu.cpp platform/ShellMenu.h
    platform/ShortcutCapture.cpp platform/ShortcutCapture.h platform/ShortcutCaptureAside.cpp
    platform/SiteIcons.cpp platform/SiteIcons.h
    platform/ReadAhead.cpp platform/ReadAhead.h
    platform/RegistryWatch.cpp platform/RegistryWatch.h
    platform/SettingBroadcast.cpp platform/SettingBroadcast.h
    platform/TypeToSearch.cpp platform/TypeToSearch.h
    platform/TaskbarSearch.cpp platform/TaskbarSearch.h
    platform/TaskbarRoom.h
    platform/TaskbarSearchBox.cpp platform/TaskbarSearchBox.h
    platform/TextCaret.cpp platform/TextCaret.h
    platform/PaddleOcr.cpp platform/PaddleOcr.h
    platform/OcrTable.cpp platform/OcrTable.h
    platform/OcrFiles.cpp platform/OcrFiles.h
    platform/TextRecognizer.cpp platform/TextRecognizer.h
    platform/VolumeNotifier.cpp platform/VolumeNotifier.h
    platform/WinV.cpp platform/WinV.h
    platform/WindowEffects.cpp platform/WindowEffects.h
    platform/WindowGraphics.h
    ${PROJECT_SOURCE_DIR}/resources/app.manifest
)

set(qml_files
    qml/Main.qml
    qml/AppTile.qml
    qml/AppsGrid.qml
    qml/AppsLetterRail.qml
    qml/SearchKeys.qml
    qml/Theme.qml
    qml/Hook.qml
    qml/UiScale.qml
    qml/UiSizeToast.qml
    qml/WindowEdge.qml
    qml/SearchBar.qml
    qml/SeasonalFieldMascot.qml
    qml/SeasonalOrnament.qml
    qml/SeasonalPrompt.qml
    qml/ScopeTabs.qml
    qml/ScopeTabSub.qml
    qml/ScopeTabPluginSub.qml
    qml/HealthPage.qml
    qml/MemoryBar.qml
    qml/GuidePage.qml
    qml/TypeStrip.qml
    qml/ResultRow.qml
    qml/ElsewhereCaption.qml
    qml/FavoriteGroupStrip.qml
    qml/FavoriteTiles.qml
    qml/ScopeBar.qml
    qml/Panel.qml
    qml/ContentPaneView.qml
    qml/ContentChip.qml
    qml/ContentMatchesView.qml
    qml/ContentLinesView.qml
    qml/ContentTableView.qml
    qml/ContentSummaryView.qml
    qml/ContentPreviewView.qml
    qml/ContentReportView.qml
    qml/PanelRow.qml
    qml/Gallery.qml
    qml/ResultTile.qml
    qml/FileViewSwitch.qml
    qml/FileThumbnail.qml
    qml/IconStandIn.qml
    qml/ClipboardWindow.qml
    qml/ClipboardPage.qml
    qml/ClipTabs.qml
    qml/ClipTabChip.qml
    qml/ClipSources.qml
    qml/RowWheel.qml
    qml/RowEnd.qml
    qml/ClipRow.qml
    qml/ClipPreview.qml
    qml/ClipFilePreview.qml
    qml/ClipTextEditor.qml
    qml/ClipHoverPreview.qml
    qml/ClipPictureViewer.qml
    qml/RowAction.qml
    qml/RowActionsPool.qml
    qml/ResultActions.qml
    qml/ClipActions.qml
    qml/ListScrollBar.qml
    qml/ScrollPixelAlignment.qml
    qml/ListWheelScroll.qml
    qml/ContextMenu.qml
    qml/QueryHistoryPicker.qml
    qml/PluginReadmeDialog.qml
    qml/PluginNotesDialog.qml
    qml/DialogBarWindow.qml
    qml/DialogBarRow.qml
    qml/FolderMenuWindow.qml
    qml/FolderMenuColumn.qml
    qml/MenuHighlight.qml
    qml/MenuPathTip.qml
    qml/FontPicker.qml
    qml/ChoiceBox.qml
    qml/SettingSlider.qml
    qml/SettingTextArea.qml
    qml/ComboPopup.qml
    qml/ClipGroupPicker.qml
    qml/DropPieWindow.qml
    qml/DropPieColumn.qml
    qml/SoftShadow.qml
    qml/PreviewWindow.qml
    qml/PreviewBody.qml
    qml/MarkdownOutlineButton.qml
    qml/PdfPreview.qml
    qml/PdfTextButton.qml
    qml/SpreadsheetButton.qml
    qml/HexButton.qml
    qml/PdfThumbnailsButton.qml
    qml/VideoPreview.qml
    qml/HoverTip.qml
    qml/HoverTipBody.qml
    qml/HoverTipWindow.qml
    qml/InfoDot.qml
    qml/FolderRows.qml
    qml/NewestFoldersRow.qml
    qml/ShortcutTip.qml
    qml/Shortcuts.qml
    qml/SearchSyntax.qml
    qml/SyntaxSheet.qml
    qml/NameTip.qml
    qml/DropMenu.qml
    qml/Footer.qml
    qml/KeyHint.qml
    qml/Glyph.qml
    qml/GlyphFont.qml
    qml/FocusRing.qml
    qml/ToggleGlow.qml
    qml/SettingRowMarks.qml
    qml/SettingRowTip.qml
    qml/SettingsWindow.qml
    qml/OnboardingRail.qml
    qml/OnboardingWindow.qml
    qml/SettingsSearchBox.qml
    qml/TitleBar.qml
    qml/TitleNavButton.qml
    qml/EdgeScrollHint.qml
    qml/DonateButton.qml
    qml/DonateCard.qml
    qml/DonateDialog.qml
    qml/DonateKey.qml
    qml/DonateVines.qml
    qml/PixelFrame.qml
    qml/DonateMoveDialog.qml
    qml/DonateSideKey.qml
    qml/NewWorkDialog.qml
    qml/FadingLook.qml
    qml/WorkShortcuts.qml
    qml/SettingsSection.qml
    qml/SettingsSectionLead.qml
    qml/SettingsContext.qml
    qml/SettingsPage.qml
    qml/PageSlot.qml
    qml/FileTypesSection.qml
    qml/QuickFiltersSection.qml
    qml/ResultHotkeyRow.qml
    qml/RowActionsEditor.qml
    qml/SettingRow.qml
    qml/SettingsLinkRow.qml
    qml/PageTabs.qml
    qml/ThemeCard.qml
    qml/AppearancePreview.qml
    qml/UpdateDialog.qml
    qml/ToggleSwitch.qml
    qml/SwitchLevel.qml
    qml/FlatButton.qml
    qml/Caret.qml
    qml/InputBox.qml
    qml/WebSearchOptions.qml
    qml/WebShortcutForm.qml
    qml/FavoritesSection.qml
    qml/FavoriteForm.qml
    qml/ShareCard.qml
    qml/ShareScanControls.qml
    qml/CenteredNumber.qml
    qml/RowHintSlot.qml
    qml/IconNumber.qml
    qml/NumberHints.qml
    qml/RowAnnouncer.qml
    qml/ShownRows.qml
    qml/ShortcutsButton.qml
    qml/KeyCap.qml
    qml/Chip.qml
    qml/HotkeyRecorder.qml
    qml/RowHotkeyBox.qml
    qml/Gleaning.qml
    qml/WarmPalette.qml
    qml/AuthorClock.qml
    qml/AuthorAvatar.qml
    qml/GleaningBackdrop.qml
    qml/GleaningPage.qml
    qml/QqGroupCard.qml
    qml/AiAccessSection.qml
    qml/AiClientsSection.qml
    qml/AiCommandLineSection.qml
    qml/AiPrivacySection.qml
    qml/UserAppsSection.qml
    qml/FileManagerCommandField.qml
    qml/PluginsSection.qml
    qml/PluginStorageRow.qml
    qml/OcrPackageRow.qml
    qml/OcrModelRow.qml
    qml/OcrLanguageRow.qml
    qml/FormulaModelRow.qml
    qml/CopyLinkButton.qml
    qml/PluginCard.qml
    qml/PluginTile.qml
    qml/PluginReport.qml
    qml/TileFlow.qml
    qml/Tag.qml
    qml/PluginDevSection.qml
    qml/PluginDialog.qml
    qml/PluginGallerySection.qml
    qml/PluginGalleryEntry.qml
    qml/PluginsPreview.qml
    qml/PluginUiWindow.qml
    qml/PluginUiSlot.qml
    qml/PluginUiNode.qml
    qml/PluginUiList.qml
    qml/PluginUiSplit.qml
    qml/PluginUiCode.qml
    qml/BuiltinCard.qml
    qml/PasteFileCard.qml
    qml/ScreenshotConfirm.qml
    qml/SettingsConfirm.qml
    qml/SettingsNoResults.qml
    qml/SettingsPluginMatches.qml
    qml/SettingsNotice.qml
    qml/PointerNote.qml
)
set_source_files_properties(qml/Theme.qml qml/Gleaning.qml qml/WarmPalette.qml qml/AuthorClock.qml qml/SearchKeys.qml qml/Shortcuts.qml
    qml/SearchSyntax.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
# Serve every QML file from the module root (":/qt/qml/WinShun/Main.qml").
foreach(file IN LISTS qml_files)
    get_filename_component(name "${file}" NAME)
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
endforeach()

# The 界面风格 (themes/README.md): each style's Look and parts, served at
# ":/qt/qml/WinShun/themes/<style>/" and loaded by URL (Theme.qml). Not types
# of the module: every style names its parts the same, so no qmldir entries,
# and no qmldir per folder either (NO_GENERATE_EXTRA_QMLDIRS) or the folder
# would defer to the module's and its parts not be found.
file(GLOB theme_qml CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/qml/themes/*/*.qml")
# Pictures a style's parts use (tactile's grain), beside its parts.
file(GLOB theme_images CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/qml/themes/*/*.png")
foreach(file IN LISTS theme_qml)
    file(RELATIVE_PATH alias "${CMAKE_CURRENT_SOURCE_DIR}/qml" "${file}")
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${alias}" QT_QML_SKIP_QMLDIR_ENTRY TRUE)
endforeach()
foreach(file IN LISTS theme_images)
    file(RELATIVE_PATH alias "${CMAKE_CURRENT_SOURCE_DIR}/qml" "${file}")
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "${alias}")
endforeach()

# Pictures of the 拾穗计划 page, and the sound its avatar plays when pressed,
# at ":/qt/qml/WinShun/gleaning/".
set(gleaning_images
    ${PROJECT_SOURCE_DIR}/resources/gleaning/avatar.png
    ${PROJECT_SOURCE_DIR}/resources/gleaning/winshun.png
    ${PROJECT_SOURCE_DIR}/resources/gleaning/macshun.png
    ${PROJECT_SOURCE_DIR}/resources/gleaning/calip.png
    ${PROJECT_SOURCE_DIR}/resources/gleaning/postcard.png
    ${PROJECT_SOURCE_DIR}/resources/gleaning/ghxi.png
    ${PROJECT_SOURCE_DIR}/resources/gleaning/qq-group.svg
    ${PROJECT_SOURCE_DIR}/resources/gleaning/wechat-reward.png
    ${PROJECT_SOURCE_DIR}/resources/gleaning/greeting.ttf
    ${PROJECT_SOURCE_DIR}/resources/gleaning/ikun.mp3
)
foreach(file IN LISTS gleaning_images)
    get_filename_component(name "${file}" NAME)
    set_source_files_properties("${file}" PROPERTIES QT_RESOURCE_ALIAS "gleaning/${name}")
endforeach()

# With a shared Qt, QML plugins load at run time, so the import scan is only
# needed for static Qt. Skipping it also avoids a qmlimportscanner bug with
# non-ASCII source paths (such as this project's folder name). Qt 6.12 scans
# at build time as well and decides early: it has to be said here, not set
# on the target afterwards.
set(qml_import_scan "")
if(QT6_IS_SHARED_LIBS_BUILD)
    set(qml_import_scan NO_IMPORT_SCAN)
endif()

qt_add_qml_module(WinShun
    URI WinShun
    VERSION 1.0
    ${qml_import_scan}
    NO_GENERATE_EXTRA_QMLDIRS
    QML_FILES ${qml_files} ${theme_qml}
    RESOURCES ${gleaning_images} ${theme_images}
    SOURCES
        ../core/KeepAwakeText.h
        AuthorMark.cpp AuthorMark.h
        BoxSide.h
        CliSetup.cpp CliSetup.h
        ClipImage.cpp ClipImage.h
        ClipFiles.cpp ClipFiles.h
        PictureEdits.cpp PictureEdits.h
        ClipImport.cpp ClipImport.h
        CopyQFiles.cpp CopyQFiles.h
        ClipImportJob.cpp ClipImportJob.h
        ClipModel.cpp ClipModel.h
        Clipboard.cpp Clipboard.h
        ColorSwatch.cpp ColorSwatch.h
        CopySound.cpp CopySound.h
        DialogBar.cpp DialogBar.h
        FavoritesSettings.cpp FavoritesSettings.h
        WebFavorites.cpp WebFavorites.h
        UserAppsSettings.cpp UserAppsSettings.h # 搜索范围 › 应用 (#505)
        FileDropTarget.cpp FileDropTarget.h
        OpeningKeys.cpp OpeningKeys.h # typing seen during 自动直达延迟, input methods' keys too (PR #541)
        FileFacts.cpp FileFacts.h
        KeyPresser.cpp KeyPresser.h
        FilePreview.cpp FilePreview.h
        ArchiveRows.cpp ArchiveRows.h # the tree in the preview of an archive (#739)
        HexRows.cpp HexRows.h # read-only hex dump rows for binary preview (#895)
        PdfPageModel.cpp PdfPageModel.h # a PDF's pages in the preview (#813): where they are
        PdfPageRenderer.cpp PdfPageRenderer.h # ... and their pictures
        MarkdownPreview.cpp MarkdownPreview.h
        QuickLook.cpp QuickLook.h # 空格预览 over File Explorer and the desktop
        VideoView.cpp VideoView.h # a video in the preview, by Windows' media engine (or winshun.media fallback)
        MediaProbe.cpp MediaProbe.h # lightweight MP4/hvcC/LPCM/WAV header probe for codec hints & diagnostics
        MediaDecoderClient.cpp MediaDecoderClient.h # isolated Job Object IPC client for WinShunMediaDecode.exe
        LineHighlighter.cpp LineHighlighter.h
        TextLineSpacing.cpp TextLineSpacing.h # a TextEdit's lines spaced as a Text's lineHeight
        ReadingStyle.cpp ReadingStyle.h # a plugin's 使用说明 and 更新内容 laid out for reading
        TableRules.h # the lines of a TextEdit's tables, even at 150 % (GitHub #732)
        ContentPane.cpp ContentPane.h
        ContentTable.cpp ContentTable.h
        PictureFile.cpp PictureFile.h
        FolderMenu.cpp FolderMenu.h
        HostedExplorer.cpp HostedExplorer.h # 360文件夹's folder, told by what it shows
        DropPie.cpp DropPie.h # the favorite folders round the pointer while dragging files (DropPieWindow.qml)
        DropPieText.cpp DropPieText.h
        GleaningScene.cpp GleaningScene.h
        HotkeyRule.h
        IconBadge.cpp IconBadge.h
        Launcher.cpp Launcher.h LauncherNavigation.h LauncherParts.h LauncherSearch.cpp LauncherScope.cpp LauncherHome.cpp
        LauncherPanel.cpp LauncherPreview.cpp LauncherActions.cpp LauncherRows.cpp LauncherPlugins.cpp LauncherHints.cpp
        Placement.cpp Placement.h
        PointerAfterKeys.cpp PointerAfterKeys.h # the keys for a row: the pointer's when it moved last
        PointerAim.cpp PointerAim.h # menu aim: rows passed on the way to what is beside them
        SavedWindowSize.cpp SavedWindowSize.h # the settings window's size, between runs (GitHub #401)
        PluginCommands.cpp PluginCommands.h
        PluginGallery.cpp PluginGallery.h
        PluginInstalled.h
        PluginSettings.cpp PluginSettings.h
        PluginUiManager.cpp PluginUiManager.h
        PluginReadme.cpp PluginReadme.h
        PluginUpdates.cpp PluginUpdates.h # the installed plugins kept up to date in the background
        MovedPlugins.cpp MovedPlugins.h # the plugins that came with 0.16.0, from the library now (GitHub #138)
        platform/OcrPackage.cpp platform/OcrPackage.h
        platform/FormulaModel.cpp platform/FormulaModel.h # 公式识别's model
        ResultModel.cpp ResultModel.h
        FolderSizes.cpp FolderSizes.h
        PanelColumns.cpp PanelColumns.h
        SettingsCommand.h
        PluginStorage.cpp PluginStorage.h
        SettingsEditor.cpp SettingsEditorDialogs.cpp SettingsEditorAi.cpp SettingsEditorFolders.cpp SettingsEditor.h
        ReceivedFolders.cpp ReceivedFolders.h # where chat programs keep the files somebody sent
        Diagnostics.cpp Diagnostics.h
        DisplayDiagnostics.cpp DisplayDiagnostics.h # how Win顺 draws, for display problems (GitHub #70)
        platform/DisplaySetup.cpp platform/DisplaySetup.h # monitors, graphics switches, display events (#325)
        platform/SecuritySetup.cpp platform/SecuritySetup.h # antivirus products, Windows' blocks of our files
        TextCheck.cpp TextCheck.h
        SettingsSearch.cpp SettingsSearch.h
        SettingsNavigation.cpp SettingsNavigation.h
        SoundClip.cpp SoundClip.h
        SystemTheme.cpp SystemTheme.h
        PhosphorGlyph.cpp PhosphorGlyph.h
        StyleHook.cpp StyleHook.h
        UiSize.h
        Updater.cpp Updater.h UpdatePackage.cpp UpdatePackage.h UpdateDelta.cpp UpdateDelta.h UninstallCleanup.cpp UninstallCleanup.h
        Backup.cpp Backup.h BackupFiles.cpp BackupFiles.h BackupSecrets.cpp BackupSecrets.h
        SettingsSync.cpp SettingsSync.h SettingsSyncFiles.cpp SettingsSyncFiles.h # 多台电脑同步
        ClipBackupFiles.cpp ClipBackupFiles.h
        WarmMotto.cpp WarmMotto.h # onboarding rail's warm gradient greeting and gleam
        WindowFrame.cpp WindowFrame.h
        WindowPlacer.cpp WindowPlacer.h # moved and sized in one go; resized, off the screen until drawn so (GitHub #414)
        PopupReveal.cpp PopupReveal.h # menus and tips seen once drawn, drawn ahead (prewarm)
)

# Chinese source strings with embedded English, Russian and Traditional Chinese catalogs.
# After changing UI text: cmake --build --preset release --target update_translations,
# translate the new entries in en/ru .ts files, then run `python tools/sync_zh_tw.py`.
# The screenshot's words are the plugin's (src/capture-plugin/i18n/capture_en.ts).
qt_add_lupdate(WinShun
    TS_FILES i18n/winshun_en.ts i18n/winshun_ru.ts i18n/winshun_zh_TW.ts
    SOURCES
        ../switches-plugin/platform/SwitchAudio.h ../switches-plugin/platform/SwitchAudio.cpp
        ../switches-plugin/platform/SwitchExplorer.h ../switches-plugin/platform/SwitchExplorer.cpp
        ../switches-plugin/platform/SwitchKeepAwake.h ../switches-plugin/platform/SwitchKeepAwake.cpp
        ../switches-plugin/platform/SwitchRadios.h ../switches-plugin/platform/SwitchRadios.cpp
        ../switches-plugin/platform/SwitchTheme.h ../switches-plugin/platform/SwitchTheme.cpp
    OPTIONS -source-language zh_CN -no-obsolete -locations none)
winshun_translations(WinShun translations i18n/winshun)
# The plugin SDK (src/plugins-sdk), copied into a new plugin's folder by
# "新建插件…" (PluginSettings::createFromTemplate): one source of truth.
qt_add_resources(WinShun "plugins_sdk"
    PREFIX /sdk
    BASE "${PROJECT_SOURCE_DIR}/src/plugins-sdk"
    FILES "${PROJECT_SOURCE_DIR}/src/plugins-sdk/winshun.py"
          "${PROJECT_SOURCE_DIR}/src/plugins-sdk/WinShun.psm1"
          "${PROJECT_SOURCE_DIR}/src/plugins-sdk/DEVELOPMENT.md"
          "${PROJECT_SOURCE_DIR}/src/plugins-sdk/winshun.h")
set_source_files_properties("${PROJECT_SOURCE_DIR}/resources/ocr/package.json" PROPERTIES QT_RESOURCE_ALIAS ocr.json)
qt_add_resources(WinShun "ocr_component"
    PREFIX /components
    FILES "${PROJECT_SOURCE_DIR}/resources/ocr/package.json")
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/logo-christmas.png"
    PROPERTIES QT_RESOURCE_ALIAS logo-christmas.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/logo-spring.png"
    PROPERTIES QT_RESOURCE_ALIAS logo-spring.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/mascot-christmas.png"
    PROPERTIES QT_RESOURCE_ALIAS mascot-christmas.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/mascot-spring.png"
    PROPERTIES QT_RESOURCE_ALIAS mascot-spring.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/ornament-christmas.png"
    PROPERTIES QT_RESOURCE_ALIAS ornament-christmas.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/ornament-spring.png"
    PROPERTIES QT_RESOURCE_ALIAS ornament-spring.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/ribbon-christmas.png"
    PROPERTIES QT_RESOURCE_ALIAS ribbon-christmas.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/ribbon-spring.png"
    PROPERTIES QT_RESOURCE_ALIAS ribbon-spring.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-light-tr.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-christmas-light-tr.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-light-bl.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-christmas-light-bl.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-tl.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-christmas-dark-tl.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-tr.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-christmas-dark-tr.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-bl.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-christmas-dark-bl.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-br.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-christmas-dark-br.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-light-tr.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-spring-light-tr.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-light-bl.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-spring-light-bl.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-dark-tr.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-spring-dark-tr.png)
set_source_files_properties(
    "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-dark-bl.png"
    PROPERTIES QT_RESOURCE_ALIAS bg-spring-dark-bl.png)
qt_add_resources(WinShun "branding"
    PREFIX /branding
    BASE "${PROJECT_SOURCE_DIR}/resources"
    FILES "${PROJECT_SOURCE_DIR}/resources/logo.svg"
          "${PROJECT_SOURCE_DIR}/resources/onboarding-rail-light.svg"
          "${PROJECT_SOURCE_DIR}/resources/onboarding-rail-dark.svg"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/logo-christmas.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/logo-spring.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/mascot-christmas.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/mascot-spring.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/ornament-christmas.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/ornament-spring.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/ribbon-christmas.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/ribbon-spring.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-light-tr.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-light-bl.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-tl.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-tr.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-bl.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-christmas-dark-br.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-light-tr.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-light-bl.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-dark-tr.png"
          "${PROJECT_SOURCE_DIR}/resources/seasonal/bg-spring-dark-bl.png")
# The icons: Phosphor Icons 2.1.2 (MIT), Regular and Fill (see Phosphor.h).
qt_add_resources(WinShun "phosphor"
    PREFIX /fonts
    BASE "${PROJECT_SOURCE_DIR}/third_party/phosphor"
    FILES "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor.ttf"
          "${PROJECT_SOURCE_DIR}/third_party/phosphor/Phosphor-Fill.ttf")

# IDI_ICON1 is also the icon of its windows (Qt) and of the tray (MessageWindow); 复制提示音: CopySound.
winshun_version_info(WinShun "Win顺" DATA COPYSOUND WAVE sounds/copy.wav)
target_include_directories(WinShun PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/plugins-common)
# The QML compiler makes SettingsWindow.qml one C++ file with more sections
# than an object file holds by default (C1128).
if(MSVC)
    target_compile_options(WinShun PRIVATE /bigobj)
endif()
target_link_libraries(WinShun PRIVATE
    wscore wsmcp wsplugin
    wscapture # the screen capture (src/capture)
    Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Network
    Qt6::Svg # SvgIcon: web shortcuts' SVG icons, drawn once into the PNG kept
    comctl32 d2d1 d3d11 dwmapi dwrite dxgi imm32 oleacc oleaut32 shcore shell32 shlwapi ole32 user32 uxtheme version winhttp winmm
    credui iphlpapi mpr psapi setupapi userenv wevtapi windowscodecs
    mfplat mfreadwrite mfuuid delayimp dbghelp
    windowsapp # TextRecognizer: Windows.Media.Ocr, through C++/WinRT from the Windows SDK
    wsonnx) # PaddleOcr
target_link_libraries(WinShun PRIVATE advapi32 userenv miniz zstd_decompress comdlg32 gdi32) # native report printing; delta updates
target_link_libraries(WinShun PRIVATE powrprof) # platform/Power: SetSuspendState, IsPwrHibernateAllowed
target_link_libraries(WinShun PRIVATE bcrypt) # BackupSecrets: PBKDF2, AES-GCM
# Documents are read and thumbnails made by handlers in it (DocExtractor, ThumbnailHost): built with WinShun.
add_dependencies(WinShun WinShunExtract)
# The execution level (asInvoker, since 0.8.0) comes from app.manifest alone,
# with the rest of the manifest; the linker's own UAC fragment would be a
# second one. Media Foundation is loaded only when used (SoundClip): Windows
# N editions do not have it.
target_link_options(WinShun PRIVATE /MANIFESTUAC:NO /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll /DELAYLOAD:dbghelp.dll)

# UI font files, loaded from fonts\ next to the exe (see main.cpp).
set(font_files
    ${PROJECT_SOURCE_DIR}/resources/fonts/AlibabaPuHuiTi-3-55-Regular.ttf
)
add_custom_command(TARGET WinShun POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:WinShun>/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${font_files} "$<TARGET_FILE_DIR:WinShun>/fonts"
    VERBATIM)

get_target_property(gui_headers Qt6::GuiPrivate INTERFACE_INCLUDE_DIRECTORIES)
get_target_property(core_headers Qt6::CorePrivate INTERFACE_INCLUDE_DIRECTORIES)
set_source_files_properties(probes/PreviewWaiting.cpp PROPERTIES INCLUDE_DIRECTORIES "${gui_headers};${core_headers}" SKIP_PRECOMPILE_HEADERS ON)

# The program users get: the same objects without src/app/probes, which is a tenth of the file and
# only tests and pictures use. Linked when asked for, by scripts/build.ps1 -Deploy,
# which looks that it refuses a preview: the link would add three seconds to every build.
get_target_property(app_libraries WinShun LINK_LIBRARIES)
get_target_property(app_link_options WinShun LINK_OPTIONS)
qt_add_executable(WinShunShipped WIN32 EXCLUDE_FROM_ALL NoProbes.cpp ${PROJECT_SOURCE_DIR}/resources/app.manifest
    "$<FILTER:$<TARGET_OBJECTS:WinShun>,EXCLUDE,/WinShun\\.dir/(\\./)?probes/>")
target_include_directories(WinShunShipped PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(WinShunShipped PRIVATE ${app_libraries})
target_link_options(WinShunShipped PRIVATE ${app_link_options})
set_target_properties(WinShunShipped PROPERTIES AUTOMOC OFF OUTPUT_NAME WinShun QT_QML_MODULE_NO_IMPORT_SCAN TRUE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/shipped")

install(TARGETS WinShunShipped RUNTIME DESTINATION . OPTIONAL)
install(FILES "${ORT_DIR}/lib/onnxruntime.dll" DESTINATION . COMPONENT EnhancedOcr EXCLUDE_FROM_ALL)
install(FILES ${OCR_MODEL_FILES} DESTINATION ocr COMPONENT EnhancedOcr EXCLUDE_FROM_ALL)
install(FILES "${ORT_DIR}/LICENSE" DESTINATION licenses/onnxruntime RENAME LICENSE.txt COMPONENT EnhancedOcr EXCLUDE_FROM_ALL)
install(FILES "${ORT_DIR}/ThirdPartyNotices.txt" DESTINATION licenses/onnxruntime COMPONENT EnhancedOcr EXCLUDE_FROM_ALL)
install(FILES "${PROJECT_SOURCE_DIR}/third_party/ppocr/LICENSE" DESTINATION licenses RENAME paddleocr.txt COMPONENT EnhancedOcr EXCLUDE_FROM_ALL)
install(FILES ${font_files} DESTINATION fonts)
install(FILES "${PROJECT_SOURCE_DIR}/resources/fonts/LICENSE.txt" DESTINATION licenses RENAME alibaba-font.txt)
