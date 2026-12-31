// Which file the shell's view says is selected, where a program that draws the
// desktop's icons itself answers for it: 酷呆桌面 2 as it was seen to answer in
// Windows 10, one question with its own pick and the next with an old one.
#include "platform/ExplorerSelection.h"

#include <QDir>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <wrl/implements.h>

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

namespace {

using Picks = std::vector<ComPtr<IShellItem>>;

class View final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          Microsoft::WRL::ChainInterfaces<IFolderView2, IFolderView>> {
public:
    Picks picked; // SVGIO_SELECTION: what the user sees marked
    int count = 0;
    Picks stale; // GetSelection
    ComPtr<IShellItem> focused; // selected too

    STDMETHODIMP ItemCount(UINT, int* items) override { return *items = count, S_OK; }
    STDMETHODIMP Items(UINT, REFIID riid, void** out) override { return arrayOf(picked, riid, out); }
    STDMETHODIMP GetSelection(BOOL, IShellItemArray** out) override { return arrayOf(stale, IID_IShellItemArray, reinterpret_cast<void**>(out)); }
    STDMETHODIMP GetFocusedItem(int* item) override { return *item = focused ? 0 : -1, S_OK; }
    STDMETHODIMP Item(int, PITEMID_CHILD* child) override
    {
        PIDLIST_ABSOLUTE whole = nullptr;
        const HRESULT hr = ::SHGetIDListFromObject(focused.Get(), &whole);
        *child = whole ? ::ILCloneChild(::ILFindLastID(whole)) : nullptr;
        ::ILFree(whole);
        return hr;
    }
    STDMETHODIMP GetItem(int, REFIID riid, void** out) override { return focused.CopyTo(riid, out); }
    STDMETHODIMP GetSelectionState(PCUITEMID_CHILD, DWORD* state) override { return *state = focused ? SVSI_SELECT | SVSI_FOCUSED : 0, S_OK; }

    // Not asked about.
    STDMETHODIMP GetCurrentViewMode(UINT*) override { return E_NOTIMPL; }
    STDMETHODIMP SetCurrentViewMode(UINT) override { return E_NOTIMPL; }
    STDMETHODIMP GetFolder(REFIID, void**) override { return E_NOTIMPL; }
    STDMETHODIMP GetSelectionMarkedItem(int*) override { return E_NOTIMPL; }
    STDMETHODIMP GetItemPosition(PCUITEMID_CHILD, POINT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSpacing(POINT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetDefaultSpacing(POINT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetAutoArrange() override { return E_NOTIMPL; }
    STDMETHODIMP SelectItem(int, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP SelectAndPositionItems(UINT, PCUITEMID_CHILD_ARRAY, POINT*, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP SetGroupBy(REFPROPERTYKEY, BOOL) override { return E_NOTIMPL; }
    STDMETHODIMP GetGroupBy(PROPERTYKEY*, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP SetViewProperty(PCUITEMID_CHILD, REFPROPERTYKEY, REFPROPVARIANT) override { return E_NOTIMPL; }
    STDMETHODIMP GetViewProperty(PCUITEMID_CHILD, REFPROPERTYKEY, PROPVARIANT*) override { return E_NOTIMPL; }
    STDMETHODIMP SetTileViewProperties(PCUITEMID_CHILD, LPCWSTR) override { return E_NOTIMPL; }
    STDMETHODIMP SetExtendedTileViewProperties(PCUITEMID_CHILD, LPCWSTR) override { return E_NOTIMPL; }
    STDMETHODIMP SetText(FVTEXTTYPE, LPCWSTR) override { return E_NOTIMPL; }
    STDMETHODIMP SetCurrentFolderFlags(DWORD, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP GetCurrentFolderFlags(DWORD*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSortColumnCount(int*) override { return E_NOTIMPL; }
    STDMETHODIMP SetSortColumns(const SORTCOLUMN*, int) override { return E_NOTIMPL; }
    STDMETHODIMP GetSortColumns(SORTCOLUMN*, int) override { return E_NOTIMPL; }
    STDMETHODIMP GetVisibleItem(int, BOOL, int*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSelectedItem(int, int*) override { return E_NOTIMPL; }
    STDMETHODIMP InvokeVerbOnSelection(LPCSTR) override { return E_NOTIMPL; }
    STDMETHODIMP SetViewModeAndIconSize(FOLDERVIEWMODE, int) override { return E_NOTIMPL; }
    STDMETHODIMP GetViewModeAndIconSize(FOLDERVIEWMODE*, int*) override { return E_NOTIMPL; }
    STDMETHODIMP SetGroupSubsetCount(UINT) override { return E_NOTIMPL; }
    STDMETHODIMP GetGroupSubsetCount(UINT*) override { return E_NOTIMPL; }
    STDMETHODIMP SetRedraw(BOOL) override { return E_NOTIMPL; }
    STDMETHODIMP IsMoveInSameFolder() override { return E_NOTIMPL; }
    STDMETHODIMP DoRename() override { return E_NOTIMPL; }

private:
    static HRESULT arrayOf(const Picks& items, REFIID riid, void** out)
    {
        *out = nullptr;
        if (items.empty())
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND); // as Windows' view does
        std::vector<PIDLIST_ABSOLUTE> ids;
        for (const ComPtr<IShellItem>& item : items)
            ::SHGetIDListFromObject(item.Get(), &ids.emplace_back());
        ComPtr<IShellItemArray> array;
        const HRESULT hr = ::SHCreateShellItemArrayFromIDLists(
            UINT(ids.size()), const_cast<PCIDLIST_ABSOLUTE_ARRAY>(ids.data()), &array);
        for (const PIDLIST_ABSOLUTE id : ids)
            ::ILFree(id);
        return array ? array.CopyTo(riid, out) : hr;
    }
};

QString nameOf(IShellItem* item)
{
    PWSTR text = nullptr;
    if (!item || FAILED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &text)))
        return {};
    const QString name = QString::fromWCharArray(text);
    ::CoTaskMemFree(text);
    return name;
}

} // namespace

class TestExplorerSelection : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir;
    ComPtr<IShellItem> m_alpha, m_beta, m_gamma;

private slots:
    void initTestCase()
    {
        QVERIFY(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
        QVERIFY(m_dir.isValid());
        const auto make = [this](const QString& name, ComPtr<IShellItem>& item) {
            QFile file(m_dir.filePath(name));
            const std::wstring path = QDir::toNativeSeparators(file.fileName()).toStdWString();
            return file.open(QIODevice::WriteOnly) && SUCCEEDED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)));
        };
        QVERIFY(make(u"alpha.txt"_s, m_alpha) && make(u"beta.txt"_s, m_beta) && make(u"gamma.txt"_s, m_gamma));
    }

    void selectedArchiveEntry()
    {
        const QString source = QStringLiteral(WINSHUN_ARCHIVE_FIXTURES "/names-utf8.zip");
        const QString path = QDir::toNativeSeparators(m_dir.filePath(u"资料 2026.zip"_s));
        QVERIFY(QFile::copy(source, path));
        const auto inspect = [&](const QString& relative) {
            ComPtr<IShellItem> item;
            const std::wstring full = (path + u'\\' + relative).toStdWString();
            const HRESULT result = SHCreateItemFromParsingName(full.c_str(), nullptr, IID_PPV_ARGS(&item));
            if (FAILED(result))
                QSKIP("The Windows compressed folder namespace is unavailable");
            const auto selected = ws::explorerselection::describe(item.Get());
            QCOMPARE(QString::fromStdWString(selected.path), path);
            QCOMPARE(QString::fromStdWString(selected.archiveMember), relative);
            QVERIFY(!selected.folder);
        };
        inspect(u"notes\\Read Me.TXT"_s);
        inspect(u"notes\\会议纪要.md"_s);
        QVERIFY(ws::explorerselection::describe(m_alpha.Get()).archiveMember.empty());
    }

    void cleanupTestCase()
    {
        m_alpha.Reset();
        m_beta.Reset();
        m_gamma.Reset();
        ::CoUninitialize();
    }

    // beta was opened by a double click, then gamma clicked.
    void theFilePickedNotTheOneOpenedBefore()
    {
        const auto view = Microsoft::WRL::Make<View>();
        view->picked = {m_gamma};
        view->count = 1;
        view->stale = {m_beta};
        QCOMPARE(nameOf(ws::explorerselection::chosenIn(view.Get()).Get()), u"gamma.txt"_s);
        view->focused = m_beta; // Explorer's own focus can also be stale.
        QCOMPARE(nameOf(ws::explorerselection::chosenIn(view.Get()).Get()), u"gamma.txt"_s);
    }

    // ... then blank space: the count alone says so, both lists still name beta.
    void nothingPickedIsNothing()
    {
        const auto view = Microsoft::WRL::Make<View>();
        view->picked = {m_beta};
        view->stale = {m_beta};
        view->focused = m_beta;
        QVERIFY(!ws::explorerselection::chosenIn(view.Get()));
        QVERIFY(!ws::explorerselection::selectionOf(view.Get()));
    }

    // Windows' own view: of several, the one last clicked.
    void ofSeveralTheOneWithTheFocus()
    {
        const auto view = Microsoft::WRL::Make<View>();
        view->picked = view->stale = {m_alpha, m_beta, m_gamma};
        view->count = 3;
        view->focused = m_beta;
        QCOMPARE(nameOf(ws::explorerselection::chosenIn(view.Get()).Get()), u"beta.txt"_s);
        DWORD count = 0;
        QVERIFY(SUCCEEDED(ws::explorerselection::selectionOf(view.Get())->GetCount(&count)));
        QCOMPARE(count, 3u);
    }
};

QTEST_GUILESS_MAIN(TestExplorerSelection)
#include "tst_explorerselection.moc"
