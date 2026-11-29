<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE TS>
<TS version="2.1" language="en_US" sourcelanguage="zh_CN">
<context>
    <name>InputBox</name>
    <message>
        <location filename="../../app/qml/InputBox.qml" line="122"/>
        <source>清空</source>
        <translation>Clear</translation>
    </message>
</context>
<context>
    <name>OcrFolderRow</name>
    <message>
        <location filename="../qml/OcrFolderRow.qml" line="31"/>
        <source>移除目录</source>
        <translation>Remove folder</translation>
    </message>
    <message>
        <location filename="../qml/OcrFolderRow.qml" line="33"/>
        <source>移除目录，保留原文件</source>
        <translation>Remove folder; keep original files</translation>
    </message>
</context>
<context>
    <name>OcrIssuesPopup</name>
    <message>
        <location filename="../qml/OcrIssuesPopup.qml" line="39"/>
        <source>未完成项</source>
        <translation>Unfinished files</translation>
    </message>
    <message>
        <location filename="../qml/OcrIssuesPopup.qml" line="39"/>
        <source>未完成和没有文字的文件</source>
        <translation>Unfinished files and files without text</translation>
    </message>
    <message>
        <location filename="../qml/OcrIssuesPopup.qml" line="39"/>
        <source>没有文字的文件</source>
        <translation>Files without text</translation>
    </message>
    <message>
        <location filename="../qml/OcrIssuesPopup.qml" line="43"/>
        <source>关闭</source>
        <translation>Close</translation>
    </message>
    <message numerus="yes">
        <location filename="../qml/OcrIssuesPopup.qml" line="60"/>
        <source>未完成（%n 个文件）</source>
        <translation>
            <numerusform>Unfinished (%n file)</numerusform>
            <numerusform>Unfinished (%n files)</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../qml/OcrIssuesPopup.qml" line="80"/>
        <source>没有识别到文字（%n 个文件）</source>
        <translation>
            <numerusform>No text found (%n file)</numerusform>
            <numerusform>No text found (%n files)</numerusform>
        </translation>
    </message>
</context>
<context>
    <name>OcrLibraryPane</name>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="36"/>
        <source>识别范围</source>
        <translation>Search folders</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="39"/>
        <source>搜索图片、PDF 和 Office 图片中的文字。选择目录后，在后台识别一次。索引建好后，在搜索框直接输入图片里的文字就能搜到；输入 ocr 关键词只看图片和扫描件结果。</source>
        <translation>Search text in images, PDFs and Office pictures. Choose folders to recognize their contents in the background. Once the index is built, type the words from a picture straight into the search box; ocr followed by words lists only picture and scan results.</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="48"/>
        <source>添加文件夹</source>
        <translation>Add folder</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="68"/>
        <source>从工作文档、扫描件或截图目录开始。</source>
        <translation>Start with a folder of documents, scans or screenshots.</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="76"/>
        <source>排除文件夹…</source>
        <translation>Exclude folder…</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="94"/>
        <source>索引</source>
        <translation>Index</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="18"/>
        <source>%1 KB</source>
        <translation>%1 KB</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="18"/>
        <source>%1 MB</source>
        <translation>%1 MB</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="97"/>
        <source>%1 个文件 · %2 页／张
%3 / %4 MB</source>
        <translation>%1 files · %2 pages/images
%3 / %4 MB</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="108"/>
        <source>容量上限：%1 MB</source>
        <translation>Storage limit: %1 MB</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="139"/>
        <source>查看未完成和没有文字的文件</source>
        <translation>View unfinished files and files without text</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="140"/>
        <source>查看没有文字的文件</source>
        <translation>View files without text</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="179"/>
        <source>自动更新</source>
        <translation>Auto update</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="185"/>
        <source>每 5 分钟检查变化</source>
        <translation>Check for changes every 5 minutes</translation>
    </message>
    <message numerus="yes">
        <location filename="../qml/OcrLibraryPane.qml" line="195"/>
        <source>识别规则已更新：正在补认以前跳过的 PDF 页、超长图片和放反的页面（还剩 %n 个文件），期间照常可以搜索。</source>
        <translation>
            <numerusform>Recognition rules updated: reading the PDF pages, very long pictures and upside-down pages skipped before (%n file left). Search works as usual meanwhile.</numerusform>
            <numerusform>Recognition rules updated: reading the PDF pages, very long pictures and upside-down pages skipped before (%n files left). Search works as usual meanwhile.</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../qml/OcrLibraryPane.qml" line="197"/>
        <source>识别规则已更新：以前跳过的 PDF 页、超长图片和放反的页面要补认（%n 个文件），稍后自动进行，期间照常可以搜索。</source>
        <translation>
            <numerusform>Recognition rules updated: the PDF pages, very long pictures and upside-down pages skipped before will be read shortly (%n file). Search works as usual meanwhile.</numerusform>
            <numerusform>Recognition rules updated: the PDF pages, very long pictures and upside-down pages skipped before will be read shortly (%n files). Search works as usual meanwhile.</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../qml/OcrLibraryPane.qml" line="198"/>
        <source>识别规则已更新：以前跳过的 PDF 页、超长图片和放反的页面要补认（%n 个文件），点“开始更新”即可，期间照常可以搜索。</source>
        <translation>
            <numerusform>Recognition rules updated: the PDF pages, very long pictures and upside-down pages skipped before still need reading (%n file). Click “Update index”; search works as usual meanwhile.</numerusform>
            <numerusform>Recognition rules updated: the PDF pages, very long pictures and upside-down pages skipped before still need reading (%n files). Click “Update index”; search works as usual meanwhile.</numerusform>
        </translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="224"/>
        <source>暂停识别</source>
        <translation>Pause indexing</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="224"/>
        <source>开始更新</source>
        <translation>Update index</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="123"/>
        <source>安装增强识别组件…</source>
        <translation>Install enhanced OCR…</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="129"/>
        <source>重新检查所有文件</source>
        <translation>Recheck all files</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="140"/>
        <source>查看未完成项</source>
        <translation>View unfinished files</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="147"/>
        <source>仅识别本机文件。加密、损坏和暂不支持的格式会列入未完成项。</source>
        <translation>Only local files are read. Encrypted, damaged or unsupported files appear in the unfinished list.</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="156"/>
        <source>清空索引…</source>
        <translation>Clear index…</translation>
    </message>
    <message>
        <location filename="../qml/OcrLibraryPane.qml" line="164"/>
        <source>清空识别数据，保留原文件</source>
        <translation>Clear recognition data; keep originals</translation>
    </message>
</context>
<context>
    <name>OcrPreviewPane</name>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="26"/>
        <source>命中位置</source>
        <translation>Match location</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="27"/>
        <source>缩小</source>
        <translation>Zoom out</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="28"/>
        <source>适合</source>
        <translation>Fit</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="29"/>
        <source>放大</source>
        <translation>Zoom in</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="82"/>
        <source>正在读取原图…</source>
        <translation>Loading original image…</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="82"/>
        <source>选择结果，查看原图和命中文字</source>
        <translation>Select a result to preview the original image and highlighted text</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="101"/>
        <source>打开文件</source>
        <translation>Open file</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="102"/>
        <source>所在文件夹</source>
        <translation>Show in folder</translation>
    </message>
    <message>
        <location filename="../qml/OcrPreviewPane.qml" line="103"/>
        <source>复制文字</source>
        <translation>Copy text</translation>
    </message>
</context>
<context>
    <name>OcrSearchPane</name>
    <message>
        <location filename="../qml/OcrSearchPane.qml" line="95"/>
        <source>搜索图片中的文字…</source>
        <translation>Search text in images…</translation>
    </message>
    <message>
        <location filename="../qml/OcrSearchPane.qml" line="100"/>
        <source>搜索中…</source>
        <translation>Searching…</translation>
    </message>
    <message>
        <location filename="../qml/OcrSearchPane.qml" line="100"/>
        <source>%1 个结果</source>
        <translation>%1 results</translation>
    </message>
    <message>
        <location filename="../qml/OcrSearchPane.qml" line="149"/>
        <source>输入关键词即可搜索
在启动器里直接输入图片里的文字也能搜到；输入 ocr 关键词只看图片结果</source>
        <translation>Type words to search
In the launcher, type the words from a picture directly; ocr followed by words lists only picture results</translation>
    </message>
    <message>
        <location filename="../qml/OcrSearchPane.qml" line="149"/>
        <source>没有找到匹配的文字
可检查识别范围和未完成项</source>
        <translation>No matching text
Check your folders and unfinished files</translation>
    </message>
</context>
<context>
    <name>OcrSearchWindow</name>
    <message>
        <location filename="../qml/OcrSearchWindow.qml" line="18"/>
        <source>图片文字搜索</source>
        <translation>Image text search</translation>
    </message>
    <message>
        <location filename="../qml/OcrSearchWindow.qml" line="76"/>
        <source>本机识别 · 原文件只读</source>
        <translation>Local OCR · Originals are read-only</translation>
    </message>
</context>
<context>
    <name>QObject</name>
    <message>
        <location filename="../OcrSource.cpp" line="50"/>
        <location filename="../OcrWorker.cpp" line="159"/>
        <source>已暂停，稍后可继续</source>
        <translation>Paused; you can resume later</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="56"/>
        <location filename="../OcrSource.cpp" line="805"/>
        <source>文件仅在云端，下载到本机后再试</source>
        <translation>Cloud-only file; download it to this PC and try again</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="62"/>
        <source>超过单文件 100 MB 的识别上限</source>
        <translation>File exceeds the 100 MB recognition limit</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="68"/>
        <source>文件读取不完整</source>
        <translation>The file could not be read completely</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="126"/>
        <location filename="../OcrSource.cpp" line="142"/>
        <source>图片尺寸无效或超过 1 亿像素</source>
        <translation>Invalid image dimensions or more than 100 million pixels</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="261"/>
        <source>缺少 PDF 读取组件，请更新 Win顺</source>
        <translation>PDF component is missing; update WinShun</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="265"/>
        <source>PDF 已加密，解密后再试</source>
        <translation>Encrypted PDF; decrypt it and try again</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="266"/>
        <source>PDF 已损坏或无法读取</source>
        <translation>PDF is damaged or unreadable</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="289"/>
        <source>无法读取 PDF 第 %1 页</source>
        <translation>Cannot read PDF page %1</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="302"/>
        <source>PDF 页面尺寸无效</source>
        <translation>Invalid PDF page dimensions</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="322"/>
        <source>没有足够内存渲染 PDF</source>
        <translation>Not enough memory to render the PDF</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="328"/>
        <source>PDF 页面渲染失败</source>
        <translation>PDF page rendering failed</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="343"/>
        <source>无法读取文档内的图片或关联信息</source>
        <translation>Cannot read an embedded image or its relationships</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="372"/>
        <source>文档的图片关联信息已损坏</source>
        <translation>Image relationships in the document are damaged</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="465"/>
        <location filename="../OcrStore.cpp" line="286"/>
        <source>第 %1 张幻灯片 · 图片 %2</source>
        <translation>Slide %1 · Image %2</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="467"/>
        <location filename="../OcrStore.cpp" line="288"/>
        <source>工作表「%1」· 图片 %2</source>
        <translation>Sheet “%1” · Image %2</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="469"/>
        <location filename="../OcrStore.cpp" line="290"/>
        <source>正文第 %1 段 · 图片 %2</source>
        <translation>Paragraph %1 · Image %2</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="471"/>
        <location filename="../OcrStore.cpp" line="291"/>
        <source>%1 · 图片 %2</source>
        <translation>%1 · Image %2</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="404"/>
        <location filename="../OcrSource.cpp" line="487"/>
        <source>文档的图片引用已损坏</source>
        <translation>Image references in the document are damaged</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="664"/>
        <location filename="../OcrSource.cpp" line="714"/>
        <location filename="../OcrStore.cpp" line="277"/>
        <location filename="../OcrStore.cpp" line="280"/>
        <source>第 %1 页</source>
        <translation>Page %1</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="676"/>
        <source>文档已加密、损坏或不是有效的 Office Open XML 文件</source>
        <translation>The document is encrypted, damaged or not a valid Office Open XML file</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="133"/>
        <source>无法读取多页图片</source>
        <translation>Cannot read a frame of this multi-page image</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="509"/>
        <source>读不出这张图片，可能需要在 Microsoft Store 安装“HEIF 图像扩展”和“HEVC 视频扩展”</source>
        <translation>Cannot read this picture. It may need “HEIF Image Extensions” and “HEVC Video Extensions” from the Microsoft Store</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="511"/>
        <source>读不出这张图片，可能需要在 Microsoft Store 安装“AV1 视频扩展”</source>
        <translation>Cannot read this picture. It may need “AV1 Video Extension” from the Microsoft Store</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="513"/>
        <source>读不出这张图片，可能需要在 Microsoft Store 安装“WebP 图像扩展”</source>
        <translation>Cannot read this picture. It may need “Webp Image Extensions” from the Microsoft Store</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="714"/>
        <location filename="../OcrStore.cpp" line="281"/>
        <source>图片</source>
        <translation>Image</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="723"/>
        <source>达到单文件 500 页／张的上限，结果不完整</source>
        <translation>The 500-page/image limit was reached; results are incomplete</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="727"/>
        <source>部分图片未完成：%1</source>
        <translation>Some images are unfinished: %1</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="886"/>
        <source>目录暂时不可用，保留已有索引：%1</source>
        <translation>Folder is unavailable; its index is retained: %1</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="799"/>
        <source>旧版格式暂不支持图片识别，请转换为 DOCX、PPTX 或 XLSX</source>
        <translation>Image OCR in legacy formats is unsupported; convert to DOCX, PPTX or XLSX</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="845"/>
        <source>需要增强识别组件：%1</source>
        <translation>Enhanced OCR component is required: %1</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="865"/>
        <source>识别期间文件发生变化，下次更新时重试</source>
        <translation>File changed during recognition; retry on the next update</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="878"/>
        <source>索引空间已满，请提高容量上限或移除部分目录</source>
        <translation>Index storage is full; increase the limit or remove some folders</translation>
    </message>
    <message>
        <location filename="../OcrSource.cpp" line="897"/>
        <source>部分目录无法读取，保留未检查文件的索引：%1</source>
        <translation>Some folders could not be read; unchecked entries are retained: %1</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="115"/>
        <source>预览图片无效，请打开原文件查看</source>
        <translation>Invalid preview image; open the original file</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="124"/>
        <source>无法启动识别工作进程：%1</source>
        <translation>Cannot start the OCR worker: %1</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="129"/>
        <source>无法提交识别任务</source>
        <translation>Cannot submit the recognition task</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="170"/>
        <location filename="../OcrWorker.cpp" line="270"/>
        <source>识别结果超过 16 MB，已停止该文件</source>
        <translation>Recognition result exceeded 16 MB; this file was stopped</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="176"/>
        <source>识别工作进程无法加载所需组件，请重新安装 Win顺 或增强识别组件</source>
        <translation>The OCR worker cannot load the parts it needs; reinstall WinShun or the enhanced OCR component</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="177"/>
        <source>识别工作进程异常结束，此文件未完成：%1</source>
        <translation>OCR worker exited unexpectedly; this file is unfinished: %1</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="143"/>
        <source>识别工作进程返回了无效数据</source>
        <translation>OCR worker returned invalid data</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="163"/>
        <source>文件处理 %1 秒没有进展，已跳过；可用“重新检查所有文件”重试</source>
        <translation>No progress on the file for %1 seconds; skipped. Use “Recheck all files” to try again</translation>
    </message>
    <message>
        <location filename="../OcrWorker.cpp" line="214"/>
        <source>预览图片过大，请打开原文件查看</source>
        <translation>Preview image is too large; open the original file</translation>
    </message>
    <message>
        <location filename="../OcrStore.cpp" line="901"/>
        <source>没有要识别的页面：字都在 PDF 的文字层里</source>
        <translation>No pages to recognize: the words are in the PDF’s text layer</translation>
    </message>
    <message>
        <location filename="../OcrStore.cpp" line="902"/>
        <source>文档里没有图片</source>
        <translation>No pictures in the document</translation>
    </message>
    <message>
        <location filename="../OcrStore.cpp" line="906"/>
        <source>识别过了，没有认出文字</source>
        <translation>Read, but no text was found</translation>
    </message>
    <message numerus="yes">
        <location filename="../OcrStore.cpp" line="915"/>
        <source>另有 %n 个文件</source>
        <translation>
            <numerusform>%n more file</numerusform>
            <numerusform>%n more files</numerusform>
        </translation>
    </message>
    <message numerus="yes">
        <location filename="../OcrStore.cpp" line="917"/>
        <source>另有 %n 张图片识别过了，没有认出文字</source>
        <translation>
            <numerusform>%n more picture read, but no text was found</numerusform>
            <numerusform>%n more pictures read, but no text was found</numerusform>
        </translation>
    </message>
</context>
<context>
    <name>ToggleSwitch</name>
    <message>
        <location filename="../../app/qml/ToggleSwitch.qml" line="95"/>
        <source>开</source>
        <translation>On</translation>
    </message>
    <message>
        <location filename="../../app/qml/ToggleSwitch.qml" line="96"/>
        <source>关</source>
        <translation>Off</translation>
    </message>
    <message>
        <location filename="../../app/qml/ToggleSwitch.qml" line="97"/>
        <source>自定义</source>
        <translation>Custom</translation>
    </message>
</context>
<context>
    <name>ws::ocrsearch::Controller</name>
    <message>
        <location filename="../OcrController.cpp" line="173"/>
        <source>正在打开索引…</source>
        <translation>Opening the index…</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="187"/>
        <source>添加要搜索的文件夹</source>
        <translation>Add folders to search</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="188"/>
        <source>稍后自动更新索引</source>
        <translation>The index updates shortly</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="189"/>
        <location filename="../OcrController.cpp" line="378"/>
        <source>已暂停</source>
        <translation>Paused</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="206"/>
        <source>正在整理索引…</source>
        <translation>Tidying the index…</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="274"/>
        <source>目录已添加，点击开始更新</source>
        <translation>Folder added; click Update index</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="283"/>
        <source>选择不识别的文件夹</source>
        <translation>Choose a folder to exclude</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="283"/>
        <source>选择要搜索的文件夹</source>
        <translation>Choose a folder to search</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="309"/>
        <source>请先安装增强识别组件</source>
        <translation>Install the enhanced OCR component first</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="317"/>
        <source>正在更新索引</source>
        <translation>Updating index</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="342"/>
        <source>已检查 %1 个文件 · 新识别 %2 页／张</source>
        <translation>Checked %1 files · Recognized %2 new pages/images</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="359"/>
        <source>已暂停，下次从未完成的文件继续</source>
        <translation>Paused; the next update resumes unfinished files</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="360"/>
        <source>索引已更新，每 5 分钟检查文件变化</source>
        <translation>Index updated; checking for changes every 5 minutes</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="365"/>
        <source>索引已更新，%1 个文件未完成，可查看原因</source>
        <translation>Index updated; %1 files are unfinished. View their reasons.</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="378"/>
        <source>正在暂停，保留已完成的结果…</source>
        <translation>Pausing; completed results will be retained…</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="395"/>
        <source>索引已清空，原文件保持原样</source>
        <translation>Index cleared; original files are unchanged</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="484"/>
        <source>文件已变化，请更新索引后再预览</source>
        <translation>File has changed; update the index before previewing</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="569"/>
        <source>管理图片文字搜索</source>
        <translation>Manage image text search</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="615"/>
        <source>没有找到，查看索引状态</source>
        <translation>No matches; check index status</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="617"/>
        <source>先添加要搜索的文件夹</source>
        <translation>Add folders to search first</translation>
    </message>
    <message>
        <location filename="../OcrController.cpp" line="617"/>
        <source>可检查目录范围、识别进度和失败项</source>
        <translation>Check folders, recognition progress and unfinished files</translation>
    </message>
</context>
</TS>
