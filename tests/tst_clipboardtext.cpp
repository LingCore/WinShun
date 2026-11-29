// Pasting text a program hands over in the wrong medium crashed Win顺
// (GitHub #513: c0000005 in qwindows.dll on Ctrl+V into the search box). Qt
// asks for CF_UNICODETEXT as an HGLOBAL, then as a stream, and calls the
// stream's Seek on whatever came back. A data object of our own plays that
// program: answering the stream request with an HGLOBAL. No system
// clipboard: the user's would be overwritten, and land in their history.
//
// WS_WITHOUT_TEXT_READER=1 leaves Qt's own reader in charge: then the drop
// through Qt crashes, as #513 did, for as long as Qt has the bug.
#include "platform/ClipboardTextMime.h"

#include <QDropEvent>
#include <QGuiApplication>
#include <QHash>
#include <QMimeData>
#include <QTest>
#include <QWindow>

#include <windows.h>
#include <objidl.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

namespace {

// UTF-16 with its NUL, as CF_UNICODETEXT carries it.
QByteArray unicodeBytes(const QString& text, bool terminated = true)
{
    QByteArray bytes(reinterpret_cast<const char*>(text.utf16()), text.size() * 2);
    if (terminated)
        bytes.append(2, '\0');
    return bytes;
}

class FakeData final : public IDataObject {
public:
    enum class Give {
        Nothing, // fails
        Global, // an HGLOBAL with the bytes, whichever medium was asked for
        NullGlobal, // S_OK, TYMED_HGLOBAL and no handle
        Stream, // a stream with the bytes, left at its end
        Empty, // S_OK and nothing filled in (TYMED_NULL)
    };

    // QueryGetData's yes for `format` in any of `tymeds`.
    void offer(CLIPFORMAT format, DWORD tymeds) { m_offered[format] |= tymeds; }
    void answer(CLIPFORMAT format, DWORD asked, Give give, const QByteArray& bytes = {})
    {
        m_answers.insert(key(format, asked), {give, bytes});
    }
    int asked(CLIPFORMAT format, DWORD tymed) const { return m_asked.value(key(format, tymed)); }

    STDMETHODIMP QueryInterface(REFIID iid, void** out) override
    {
        if (!out)
            return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDataObject) {
            *out = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_refs; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG left = --m_refs;
        if (left == 0)
            delete this;
        return left;
    }

    STDMETHODIMP GetData(FORMATETC* format, STGMEDIUM* medium) override
    {
        if (!format || !medium)
            return E_INVALIDARG;
        const quint32 k = key(format->cfFormat, format->tymed);
        ++m_asked[k];
        const Answer a = m_answers.value(k);
        *medium = {};
        switch (a.give) {
        case Give::Nothing:
            return DV_E_FORMATETC;
        case Give::Empty:
            return S_OK;
        case Give::NullGlobal:
            medium->tymed = TYMED_HGLOBAL;
            return S_OK;
        case Give::Global: {
            HGLOBAL global = ::GlobalAlloc(GMEM_MOVEABLE, SIZE_T(a.bytes.size()));
            if (!global)
                return E_OUTOFMEMORY;
            if (!a.bytes.isEmpty()) {
                std::memcpy(::GlobalLock(global), a.bytes.constData(), size_t(a.bytes.size()));
                ::GlobalUnlock(global);
            }
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = global;
            return S_OK;
        }
        case Give::Stream: {
            IStream* stream = nullptr;
            if (FAILED(::CreateStreamOnHGlobal(nullptr, TRUE, &stream)))
                return E_OUTOFMEMORY;
            stream->Write(a.bytes.constData(), ULONG(a.bytes.size()), nullptr);
            medium->tymed = TYMED_ISTREAM;
            medium->pstm = stream;
            return S_OK;
        }
        }
        return E_UNEXPECTED;
    }
    STDMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    STDMETHODIMP QueryGetData(FORMATETC* format) override
    {
        if (!format)
            return E_INVALIDARG;
        return (m_offered.value(format->cfFormat) & format->tymed) ? S_OK : DV_E_FORMATETC;
    }
    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override
    {
        if (out)
            out->ptd = nullptr;
        return E_NOTIMPL;
    }
    STDMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    STDMETHODIMP EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET)
            return E_NOTIMPL;
        std::vector<FORMATETC> formats;
        for (auto it = m_offered.cbegin(); it != m_offered.cend(); ++it)
            formats.push_back({it.key(), nullptr, DVASPECT_CONTENT, -1, it.value()});
        return ::SHCreateStdEnumFmtEtc(UINT(formats.size()), formats.data(), out);
    }
    STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    struct Answer {
        Give give = Give::Nothing;
        QByteArray bytes;
    };
    static quint32 key(CLIPFORMAT format, DWORD tymed) { return (quint32(format) << 8) | (tymed & 0xff); }

    std::atomic<ULONG> m_refs {1};
    QHash<CLIPFORMAT, DWORD> m_offered;
    QHash<quint32, Answer> m_answers;
    QHash<quint32, int> m_asked;
};

ComPtr<FakeData> makeData()
{
    ComPtr<FakeData> data;
    data.Attach(new FakeData);
    return data;
}

// The program of #513: no text as an HGLOBAL, then an HGLOBAL when asked for
// a stream.
ComPtr<FakeData> wrongMedium(const QString& text)
{
    ComPtr<FakeData> data = makeData();
    data->offer(CF_UNICODETEXT, TYMED_HGLOBAL | TYMED_ISTREAM);
    data->answer(CF_UNICODETEXT, TYMED_HGLOBAL, FakeData::Give::Nothing);
    data->answer(CF_UNICODETEXT, TYMED_ISTREAM, FakeData::Give::Global, unicodeBytes(text));
    return data;
}

class DropWindow : public QWindow {
public:
    QString text;
    QByteArray bytes;
    bool dropped = false;

protected:
    bool event(QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::DragEnter:
        case QEvent::DragMove:
            static_cast<QDropEvent*>(event)->acceptProposedAction();
            return true;
        case QEvent::Drop: {
            auto* drop = static_cast<QDropEvent*>(event);
            text = drop->mimeData()->text(); // what a paste reads, through the same reader
            bytes = drop->mimeData()->data(u"text/plain"_s);
            dropped = true;
            drop->acceptProposedAction();
            return true;
        }
        default:
            return QWindow::event(event);
        }
    }
};

} // namespace

class TestClipboardText : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QCOMPARE(QGuiApplication::platformName(), u"windows"_s);
        if (!qEnvironmentVariableIsSet("WS_WITHOUT_TEXT_READER"))
            ws::clipboardtext::install();
        else { // to tell the crash's place from #513's (qwindows.dll+94ca0); stderr: the log dies unflushed
            std::fprintf(stderr, "qwindows.dll at %p\n", static_cast<void*>(::GetModuleHandleW(L"qwindows.dll")));
            std::fflush(stderr);
        }
    }

    // The answer #513's program gave: read as the HGLOBAL it is.
    void streamAskedForHGlobalGiven()
    {
        const ComPtr<FakeData> data = wrongMedium(u"粘贴的文字\r\n第二行"_s);
        QVERIFY(ws::clipboardtext::offered(data.Get()));
        QCOMPARE(ws::clipboardtext::read(data.Get()), u"粘贴的文字\n第二行"_s);
        QCOMPARE(data->asked(CF_UNICODETEXT, TYMED_ISTREAM), 1);
    }

    // An empty HGLOBAL first (Qt asks again then too, QTBUG-126980).
    void emptyHGlobalThenHGlobalForTheStream()
    {
        const ComPtr<FakeData> data = makeData();
        data->offer(CF_UNICODETEXT, TYMED_HGLOBAL | TYMED_ISTREAM);
        data->answer(CF_UNICODETEXT, TYMED_HGLOBAL, FakeData::Give::Global, {});
        data->answer(CF_UNICODETEXT, TYMED_ISTREAM, FakeData::Give::Global, unicodeBytes(u"第二次给的"_s));
        QCOMPARE(ws::clipboardtext::read(data.Get()), u"第二次给的"_s);
    }

    // A real stream, handed over at its end: read from the start.
    void realStream()
    {
        const ComPtr<FakeData> data = makeData();
        data->offer(CF_UNICODETEXT, TYMED_ISTREAM);
        data->answer(CF_UNICODETEXT, TYMED_ISTREAM, FakeData::Give::Stream, unicodeBytes(u"流里的文字"_s));
        QVERIFY(ws::clipboardtext::offered(data.Get()));
        QCOMPARE(ws::clipboardtext::read(data.Get()), u"流里的文字"_s);
    }

    // S_OK with nothing in it, or an HGLOBAL with no handle: no text.
    void answersHoldingNothing()
    {
        const ComPtr<FakeData> data = makeData();
        data->offer(CF_UNICODETEXT, TYMED_HGLOBAL | TYMED_ISTREAM);
        data->answer(CF_UNICODETEXT, TYMED_HGLOBAL, FakeData::Give::NullGlobal);
        data->answer(CF_UNICODETEXT, TYMED_ISTREAM, FakeData::Give::Empty);
        QCOMPARE(ws::clipboardtext::read(data.Get()), QString());
    }

    // No NUL at the end and an odd last byte: the text up to the end, no
    // further.
    void unterminated()
    {
        const ComPtr<FakeData> data = makeData();
        data->offer(CF_UNICODETEXT, TYMED_HGLOBAL);
        data->answer(CF_UNICODETEXT, TYMED_HGLOBAL, FakeData::Give::Global,
            unicodeBytes(u"没有结尾"_s, false) + QByteArray(1, 'x'));
        QCOMPARE(ws::clipboardtext::read(data.Get()), u"没有结尾"_s);
    }

    // Only CF_TEXT: read as Qt reads it, CRs dropped.
    void ansiOnly()
    {
        const ComPtr<FakeData> data = makeData();
        data->offer(CF_TEXT, TYMED_HGLOBAL);
        data->answer(CF_TEXT, TYMED_HGLOBAL, FakeData::Give::Global, QByteArrayLiteral("plain words\r\nline two\0"));
        QVERIFY(ws::clipboardtext::offered(data.Get()));
        QCOMPARE(ws::clipboardtext::read(data.Get()), u"plain words\nline two"_s);
    }

    void noText()
    {
        const ComPtr<FakeData> data = makeData();
        data->offer(CF_HDROP, TYMED_HGLOBAL);
        QVERIFY(!ws::clipboardtext::offered(data.Get()));
        QCOMPARE(ws::clipboardtext::read(data.Get()), QString());
    }

    // Through Qt itself: the window's drop target handed #513's data object,
    // the text read as a paste reads it (QMimeData::text()), and as bytes.
    // Qt asks its converters from the last one installed: ours, or Qt's
    // reader calls Seek on the HGLOBAL and the test dies. The text is long
    // enough for that Seek to be taken from its characters, as in #513: an
    // address no x64 code can be at.
    void dropThroughQt()
    {
        DropWindow window;
        window.setFlag(Qt::WindowDoesNotAcceptFocus);
        window.resize(120, 80);
        window.create();
        const HWND hwnd = reinterpret_cast<HWND>(window.winId());
        auto* target = static_cast<IDropTarget*>(::GetPropW(hwnd, L"OleDropTargetInterface"));
        QVERIFY2(target, "Qt registered no drop target for the window");

        const ComPtr<FakeData> data = wrongMedium(u"拖进来的一段文字，比一句话长一些，好让崩溃的地方对上\r\n第二行"_s);
        POINT center {60, 40};
        ::ClientToScreen(hwnd, &center);
        const POINTL at {center.x, center.y};
        DWORD effect = DROPEFFECT_COPY;
        QCOMPARE(target->DragEnter(data.Get(), MK_LBUTTON, at, &effect), S_OK);
        effect = DROPEFFECT_COPY;
        QCOMPARE(target->Drop(data.Get(), 0, at, &effect), S_OK);
        QVERIFY(window.dropped);
        const QString read = u"拖进来的一段文字，比一句话长一些，好让崩溃的地方对上\n第二行"_s;
        QCOMPARE(window.text, read);
        QCOMPARE(window.bytes, read.toUtf8());
    }
};

QTEST_MAIN(TestClipboardText)
#include "tst_clipboardtext.moc"
