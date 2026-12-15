// What is read of a drag (platform/DropData): a browser's link, Explorer's
// files. The data objects are the shell's own, filled as the sources fill them.
#include "platform/DropData.h"

#include <QTest>

#include <ole2.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <cstring>

using namespace ws;
using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;

namespace {

ComPtr<IDataObject> dataObject()
{
    ComPtr<IDataObject> data;
    ::SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&data));
    return data;
}

void put(IDataObject* data, CLIPFORMAT format, const void* bytes, std::size_t size)
{
    HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
    std::memcpy(::GlobalLock(memory), bytes, size);
    ::GlobalUnlock(memory);
    FORMATETC format_ {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium {};
    medium.tymed = TYMED_HGLOBAL;
    medium.hGlobal = memory;
    QVERIFY(SUCCEEDED(data->SetData(&format_, &medium, TRUE))); // the object frees it
}

void putText(IDataObject* data, const wchar_t* format, const QString& text)
{
    put(data, static_cast<CLIPFORMAT>(::RegisterClipboardFormatW(format)), text.utf16(), (text.size() + 1) * sizeof(char16_t));
}

void putShortcutName(IDataObject* data, const QString& name)
{
    FILEGROUPDESCRIPTORW group {};
    group.cItems = 1;
    name.left(MAX_PATH - 1).toWCharArray(group.fgd[0].cFileName);
    put(data, static_cast<CLIPFORMAT>(::RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW)), &group, sizeof group);
}

} // namespace

class TestDropData : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(SUCCEEDED(::OleInitialize(nullptr))); }
    void cleanupTestCase() { ::OleUninitialize(); }

    // Chrome, Edge: the address, and a shortcut file named after the page.
    void chromiumLink()
    {
        const auto data = dataObject();
        QVERIFY(data);
        putText(data.Get(), CFSTR_INETURLW, u"https://www.zhihu.com/"_s);
        putShortcutName(data.Get(), u"知乎 - 有问题，就会有答案.url"_s);
        const auto link = dropdata::link(data.Get());
        QVERIFY(link);
        QCOMPARE(link->url, u"https://www.zhihu.com/"_s);
        QCOMPARE(link->title, u"知乎 - 有问题，就会有答案"_s);
        QVERIFY(dropdata::files(data.Get()).isEmpty());
    }

    // Firefox: its own format carries the title as it is.
    void firefoxLink()
    {
        const auto data = dataObject();
        putText(data.Get(), L"text/x-moz-url", u"https://github.com/LingCore/WinShun\nLingCore/WinShun: a launcher"_s);
        const auto link = dropdata::link(data.Get());
        QVERIFY(link);
        QCOMPARE(link->url, u"https://github.com/LingCore/WinShun"_s);
        QCOMPARE(link->title, u"LingCore/WinShun: a launcher"_s);
    }

    void onlyWebAddresses()
    {
        const auto script = dataObject();
        putText(script.Get(), CFSTR_INETURLW, u"javascript:alert(1)"_s);
        QVERIFY(!dropdata::link(script.Get()));
        const auto text = dataObject();
        putText(text.Get(), L"UnicodeText is not a link", u"https://a.com/"_s);
        QVERIFY(!dropdata::link(text.Get()));
        QVERIFY(!dropdata::link(nullptr));
        QVERIFY(dropdata::files(nullptr).isEmpty());
    }

    void explorerFiles()
    {
        std::wstring paths; // each ends with a NUL, the list with one more
        for (const wchar_t* path : {L"C:\\a\\b.txt", L"D:\\项目"})
            paths.append(path).push_back(L'\0');
        paths.push_back(L'\0');
        QByteArray drop(sizeof(DROPFILES), '\0');
        auto* header = reinterpret_cast<DROPFILES*>(drop.data());
        header->pFiles = sizeof(DROPFILES);
        header->fWide = TRUE;
        drop.append(reinterpret_cast<const char*>(paths.data()), static_cast<qsizetype>(paths.size() * sizeof(wchar_t)));
        const auto data = dataObject();
        put(data.Get(), CF_HDROP, drop.constData(), static_cast<std::size_t>(drop.size()));
        QCOMPARE(dropdata::files(data.Get()), QStringList({u"C:\\a\\b.txt"_s, u"D:\\项目"_s}));
    }
};

QTEST_GUILESS_MAIN(TestDropData)

#include "tst_dropdata.moc"
