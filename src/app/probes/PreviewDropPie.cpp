// --preview-results' checks of the drop pie.
#include "Preview.h"
#include "PreviewParts.h"
#include "NavigationProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "ContentPaneProbe.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "App.h"
#include "Clipboard.h"
#include "platform/WindowSearch.h"
#include "FilePreview.h"
#include "Settings.h"
#include "SettingsCommand.h"
#include "SettingsSyncFiles.h"
#include "DropPieHelper.h"
#include "DropPie.h"
#include "Secrets.h"
#include "platform/Integrity.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/DragOut.h"
#include "platform/Shell.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QSaveFile>
#include <QTemporaryDir>

#include <windows.h>
#include <dbt.h>
#include <winioctl.h>
#include <ncrypt.h>
#include <ole2.h>
#include <shellapi.h>
#include <exdisp.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

// A shell data object dropped asynchronously, as File Explorer's and the
// desktop's drags are (the shell's own, made here in process, does not keep
// what SetAsyncMode tells it).
class AsyncDataObject : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                            IDataObject, IDataObjectAsyncCapability> {
public:
    explicit AsyncDataObject(IDataObject* inner) : m_inner(inner) { }
    bool inOperation() const noexcept { return m_inOperation; }
    int started() const noexcept { return m_started; }

    STDMETHODIMP GetData(FORMATETC* f, STGMEDIUM* m) override { return m_inner->GetData(f, m); }
    STDMETHODIMP GetDataHere(FORMATETC* f, STGMEDIUM* m) override { return m_inner->GetDataHere(f, m); }
    STDMETHODIMP QueryGetData(FORMATETC* f) override { return m_inner->QueryGetData(f); }
    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC* in, FORMATETC* out) override { return m_inner->GetCanonicalFormatEtc(in, out); }
    STDMETHODIMP SetData(FORMATETC* f, STGMEDIUM* m, BOOL release) override { return m_inner->SetData(f, m, release); }
    STDMETHODIMP EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override { return m_inner->EnumFormatEtc(direction, out); }
    STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP SetAsyncMode(BOOL) override { return S_OK; }
    STDMETHODIMP GetAsyncMode(BOOL* on) override { *on = TRUE; return S_OK; }
    STDMETHODIMP StartOperation(IBindCtx*) override { ++m_started; m_inOperation = true; return S_OK; }
    STDMETHODIMP InOperation(BOOL* on) override { *on = m_inOperation; return S_OK; }
    STDMETHODIMP EndOperation(HRESULT, IBindCtx*, DWORD) override { m_inOperation = false; return S_OK; }

private:
    Microsoft::WRL::ComPtr<IDataObject> m_inner;
    bool m_inOperation = false; // called on this thread, the others' by COM
    int m_started = 0;
};

} // namespace

bool checkDropPieSources(QQmlEngine* engine, const QDir& output)
{
    bool passed = true;
    const auto check = [&](bool condition, const QString& what) {
        if (!condition)
            say(u"drop pie sources: %1 FAILED"_s.arg(what));
        passed = passed && condition;
    };
    QTemporaryDir temporary; // the folder dropped on
    // Outside %TEMP%, as such a program's own folder is: taken for lasting files.
    QTemporaryDir source(output.absoluteFilePath(u"source-XXXXXX"_s));
    check(temporary.isValid() && source.isValid(), u"temporary folders"_s);
    const QString folder = QDir::toNativeSeparators(temporary.filePath(u"项目资料"_s));
    QDir().mkpath(folder);
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    favorites.add({Favorite::Kind::Folder, folder, u"项目资料"_s});
    piedrop::FileOperations operations; // gone, its copies over, before the folders
    DropPie pie(&favorites, nullptr, &operations, DropPie::Notify {});
    QQmlComponent component(engine, u"WinShun"_s, u"DropPieWindow"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(&pie)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    check(window, component.errorString());
    if (!window)
        return false;
    pie.setWindow(window);
    const auto wait = [&](const auto& done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 5000)
            pump(20);
        return done();
    };
    check(wait([&] { return pie.folderCount() == 1; }), u"its folder"_s);
    QScreen* primary = QGuiApplication::primaryScreen();
    const QPoint middle = primary->availableGeometry().center();
    const qreal scale = primary->devicePixelRatio();
    const POINT at {LONG(std::lround(middle.x() * scale)), LONG(std::lround(middle.y() * scale))};

    const auto make = [&](const QString& name) {
        const QString path = QDir::toNativeSeparators(source.filePath(name));
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(name.toUtf8()) > 0, name + u" made"_s);
        return path;
    };
    const auto arrived = [&](const QStringList& files) {
        return std::ranges::all_of(files, [&](const QString& path) {
            QFile copy(QDir(folder).filePath(QFileInfo(path).fileName()));
            return copy.open(QIODevice::ReadOnly) && copy.readAll() == QFileInfo(path).fileName().toUtf8();
        });
    };
    // A drag of `data` over the chip and let go with `key` held (MK_CONTROL:
    // a copy, MK_SHIFT: a move): the effect the source is told.
    const auto drop = [&](IDataObject* data, DWORD key = MK_CONTROL) -> DWORD {
        pie.preview(at, -1);
        IDropTarget* target = pie.dropSite();
        check(target, u"the drop site"_s);
        if (!target)
            return DROPEFFECT_NONE;
        const DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        DWORD effect = allowed;
        target->DragEnter(data, MK_LBUTTON | key, POINTL {at.x, at.y}, &effect);
        const QVariantMap sector = pie.sectors().value(0).toMap();
        const QPointF chip = pie.centre() + QPointF(sector.value(u"x"_s).toReal() + sector.value(u"width"_s).toReal() / 2,
            sector.value(u"y"_s).toReal() + pie.chipHeight() / 2);
        RECT rect {};
        ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &rect);
        const POINTL over {rect.left + static_cast<LONG>(std::lround(chip.x() * scale)),
            rect.top + static_cast<LONG>(std::lround(chip.y() * scale))};
        effect = allowed;
        target->DragOver(MK_LBUTTON | key, over, &effect);
        check(pie.picked() == 0, u"the chip chosen"_s);
        effect = allowed;
        target->Drop(data, key, over, &effect);
        return effect;
    };

    { // Foxmail's and the like: CF_HDROP, not asynchronous
        const QStringList files {make(u"电子发票.zip"_s), make(u"电子发票 (1).zip"_s)};
        const auto data = dragout::fileNamesObject(files, false);
        check(piedrop::readItems(data.Get()).plain, u"the fixture's files look lasting"_s);
        const DWORD effect = drop(data.Get());
        check(arrived(files), u"a source keeping its files only till Drop returns: there when it does"_s);
        check(effect == DROPEFFECT_NONE, u"... told nothing was dropped, so it deletes nothing itself (%1)"_s.arg(effect));
        check(wait([&] { return arrived(files); }), u"... and there in the end"_s);
    }
    check(wait([&] { return !pie.revealed(); }), u"the pie gone after it"_s);
    { // ... moved with Shift: the folder's drop target moves them itself
        const QStringList files {make(u"合同.pdf"_s)};
        const auto data = dragout::fileNamesObject(files, false);
        const DWORD effect = drop(data.Get(), MK_SHIFT);
        check(arrived(files) && !QFile::exists(files.front()), u"a move: in the folder and gone from where it was"_s);
        // Never "move": the shell says that even when its question of a name
        // taken was cancelled, and a source would delete the only copy.
        check(effect == DROPEFFECT_NONE, u"... and the source told nothing to delete (%1)"_s.arg(effect));
    }
    check(wait([&] { return !pie.revealed(); }), u"the pie gone after the move"_s);
    { // File Explorer's way: asynchronous, held until the copy is over
        const QStringList files {make(u"报告.docx"_s)};
        const auto inner = dragout::fileNamesObject(files, false);
        const auto data = Microsoft::WRL::Make<AsyncDataObject>(inner.Get());
        const DWORD effect = drop(data.Get());
        check(effect == DROPEFFECT_NONE, u"an asynchronous source: copied by our own operation (%1)"_s.arg(effect));
        check(data->started() == 1, u"... told the drop goes on"_s);
        check(wait([&] { return arrived(files); }), u"... and there"_s);
        check(wait([&] { return !data->inOperation(); }), u"... and the source let go after"_s);
    }
    check(wait([&] { return !pie.revealed(); }), u"the pie gone after async copy"_s);
    { // Recent folders chip: hovering opens the recent column and dropping on a row copies there
        const QString recentDir = QDir::toNativeSeparators(temporary.filePath(u"最近目录"_s));
        const QString recentSub = QDir::toNativeSeparators(QDir(recentDir).filePath(u"子目录"_s));
        QDir().mkpath(recentSub);
        pie.setRecentFoldersForPreview({recentDir});
        const QStringList files {make(u"发票.pdf"_s)};
        const auto data = dragout::fileNamesObject(files, false);
        pie.preview(at, -1);
        IDropTarget* target = pie.dropSite();
        check(target != nullptr, u"recent: drop site"_s);
        if (target) {
            const DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_MOVE;
            DWORD effect = allowed;
            target->DragEnter(data.Get(), MK_LBUTTON | MK_CONTROL, POINTL {at.x, at.y}, &effect);
            RECT rect {};
            ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &rect);
            const QPointF recentCenter = pie.recentRect().center();
            const POINTL overRecent {rect.left + static_cast<LONG>(std::lround(recentCenter.x() * scale)),
                rect.top + static_cast<LONG>(std::lround(recentCenter.y() * scale))};
            effect = allowed;
            target->DragOver(MK_LBUTTON | MK_CONTROL, overRecent, &effect);
            check(pie.onRecent() && pie.recentOpened() && pie.columns().size() == 1,
                u"recent: hovering opens the recent column immediately"_s);
            check(pie.openedSector() == -1, u"recent: sector dot stays hidden for recent column"_s);
            const QVariantMap col = pie.columns().value(0).toMap();
            const QPointF row0(col.value(u"x"_s).toReal() + col.value(u"width"_s).toReal() / 2,
                col.value(u"y"_s).toReal() + 20);
            const POINTL overRow {rect.left + static_cast<LONG>(std::lround(row0.x() * scale)),
                rect.top + static_cast<LONG>(std::lround(row0.y() * scale))};
            effect = allowed;
            target->DragOver(MK_LBUTTON | MK_CONTROL, overRow, &effect);
            check(pie.onFolder() && pie.statusName() == u"最近目录"_s, u"recent: row hovered"_s);
            effect = allowed;
            target->Drop(data.Get(), MK_CONTROL, overRow, &effect);
            check(QFile::exists(QDir(recentDir).filePath(u"发票.pdf"_s)), u"recent: file copied into recent folder"_s);
        }
    }
    say(passed ? u"drop pie sources: passed"_s : u"drop pie sources: failed"_s);
    return passed;
}

} // namespace ws::preview

#pragma optimize("", on)
