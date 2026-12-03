#pragma once

#include <QByteArray>
#include <QString>

#include <windows.h>
#include <objidl.h>

namespace ws::clipboardtext {

// Qt reads the text of a paste (and of a drop) with QWindowsMimeText, which
// asks the data object for CF_UNICODETEXT as an HGLOBAL and, when that fails
// or comes back empty, asks again for TYMED_ISTREAM and calls s.pstm->Seek
// without looking at s.tymed (qwindowsmimeregistry.cpp getData). A program
// that answers the stream request with an HGLOBAL anyway, as some do, gets
// the handle called as a stream: the process dies (c0000005 in qwindows.dll,
// GitHub #513: Ctrl+V into the search box). Still so in Qt 6.12.0, 6.12.1
// and dev as of 2026-11.
//
// install() puts this reader in front of Qt's for every "text/plain..." Qt
// is asked for: Qt asks its converters from the last registered down, so
// ours answers and Qt's never runs. It reads whichever medium the program
// says it handed over, the same formats in the same order as Qt. Writing to
// the clipboard stays Qt's. It can go once Qt's getData checks s.tymed.
// Qt's HTML and image readers share that getData, and nothing of ours asks
// for them; so does its URL list, which only a file dropped on a DropArea
// asks for, and Explorer hands that over as an HGLOBAL the first time.
//
// Call it after the QGuiApplication, in every process with a text field. On
// any platform but Windows' own (offscreen) it does nothing: Qt's converter
// base would use a Windows integration that is not there.
void install();

// Whether `data` offers text: CF_UNICODETEXT or CF_TEXT, as an HGLOBAL or a
// stream (what Qt's reader takes too).
bool offered(IDataObject* data);

// The text in `data`, its CRLFs as LFs; empty when there is none.
QString read(IDataObject* data);

// The bytes of one format: asked for as an HGLOBAL, then as a stream, each
// answer read as the medium it says it is. Empty when neither gives any.
QByteArray readFormat(IDataObject* data, CLIPFORMAT format);

} // namespace ws::clipboardtext
