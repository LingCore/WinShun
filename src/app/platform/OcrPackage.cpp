#include "OcrPackage.h"

#include "DiagnosticLog.h"
#include "OcrFiles.h"
#include "PaddleOcr.h"
#include "Http.h"
#include "Version.h"
#include "Win32Util.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QPointer>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QUrl>
#include <QUuid>

#include <miniz.h>

#include <algorithm>
#include <chrono>

using namespace Qt::StringLiterals;

namespace ws {
namespace {
constexpr qint64 kMaxArchive = 64ll << 20;
// lupdate files a tr() in ws::ocr under "ws::ocr": the same here, or English never shows.
QString tr(const char* text) { return QCoreApplication::translate("ws::ocr", text); }

// What a download came to, into the journal a diagnostics package carries
// ("it downloads without the proxy, not with it", GitHub #594): the last
// source's answer, which is all download::fetch keeps. Not a file picked by
// hand, nor one given up.
void recordDownload(const QString& model, const QString& source, const download::Fetched& fetched, const std::atomic_bool& cancelled)
{
    const QString scheme = QUrl(source).scheme();
    if (cancelled.load() || (scheme != u"https" && scheme != u"http"))
        return;
    diagnostics::record(u"model-download"_s, {{u"model"_s, model}, {u"ok"_s, fetched.status == 200 && fetched.error == 0},
        {u"status"_s, fetched.status}, {u"error"_s, static_cast<qint64>(fetched.error)}, {u"proxy"_s, http::proxyFacts()}});
}
}

namespace ocr {

Package package()
{
    QFile file(u":/components/ocr.json"_s);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    Package result {json.value(u"version"_s).toString(), json.value(u"name"_s).toString(),
        json.value(u"downloadBytes"_s).toInteger(), {}};
    for (const QJsonValue& value : json.value(u"files"_s).toArray()) {
        const QJsonObject item = value.toObject();
        result.files.append({item.value(u"path"_s).toString(), item.value(u"sha256"_s).toString().toLatin1(), item.value(u"size"_s).toInteger()});
    }
    return result;
}

namespace {
QString readArchive(const QByteArray& bytes, const Package& spec, const std::atomic_bool& cancelled, const QString& folder = {})
{
    if (bytes.isEmpty() || bytes.size() > kMaxArchive || spec.files.isEmpty() || spec.version != QString(kVersion))
        return tr("增强识别包无效，请重新下载。");
    mz_zip_archive archive {};
    if (!mz_zip_reader_init_mem(&archive, bytes.constData(), static_cast<size_t>(bytes.size()), 0))
        return tr("增强识别包已损坏，请重新下载。");
    const auto close = qScopeGuard([&] { mz_zip_reader_end(&archive); });
    QSet<QString> seen;
    const auto count = mz_zip_reader_get_num_files(&archive);
    if (count > 32)
        return tr("增强识别包包含不需要的文件。");
    for (mz_uint index = 0; index < count; ++index) {
        if (cancelled.load())
            return tr("已取消，稍后可以重新安装。");
        mz_zip_archive_file_stat info {};
        if (!mz_zip_reader_file_stat(&archive, index, &info) || info.m_is_encrypted)
            return tr("增强识别包已损坏，请重新下载。");
        if (info.m_is_directory)
            continue;
        const QString path = QString::fromUtf8(info.m_filename);
        const auto found = std::ranges::find(spec.files, path, &File::path);
        if (found == spec.files.end() || seen.contains(path) || path.contains(u'\\') || path.startsWith(u'/') || path.split(u'/').contains(u".."_s))
            return tr("增强识别包包含不需要的文件。");
        if (found->size <= 0 || found->size > (32ll << 20) || info.m_uncomp_size != static_cast<mz_uint64>(found->size))
            return tr("增强识别包的文件大小不符，请重新下载。");
        QByteArray content(found->size, Qt::Uninitialized);
        if (!mz_zip_reader_extract_to_mem(&archive, index, content.data(), static_cast<size_t>(content.size()), 0)
            || QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex() != found->sha256)
            return tr("增强识别包未通过校验，请重新下载。");
        if (!folder.isEmpty()) {
            const QString target = QDir(folder).filePath(path);
            if (!QDir().mkpath(QFileInfo(target).absolutePath()))
                return tr("无法保存增强识别文件。");
            QSaveFile file(target);
            if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit())
                return tr("无法保存增强识别文件。");
        }
        seen.insert(path);
    }
    if (seen.size() != spec.files.size())
        return tr("增强识别包缺少文件，请重新下载。");
    return {};
}

bool removeWideTree(const std::wstring& wide)
{
    const DWORD attrs = ::GetFileAttributesW(wide.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES)
        return ::GetLastError() == ERROR_FILE_NOT_FOUND || ::GetLastError() == ERROR_PATH_NOT_FOUND;
    if (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
        return false; // never touch a link at the root of removal
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY))
        return ::DeleteFileW(wide.c_str()) != FALSE;

    const std::wstring pattern = wide + (wide.ends_with(L'\\') ? L"*" : L"\\*");
    WIN32_FIND_DATAW found {};
    const HANDLE find = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, 0);
    bool ok = true;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring_view name(found.cFileName);
            if (name == L"." || name == L"..")
                continue;
            const std::wstring child = wide + (wide.ends_with(L'\\') ? L"" : L"\\") + found.cFileName;
            if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    ok = ::RemoveDirectoryW(child.c_str()) != FALSE && ok;
                else
                    ok = ::DeleteFileW(child.c_str()) != FALSE && ok;
            } else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                ok = removeWideTree(child) && ok;
            } else {
                if (found.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    ::SetFileAttributesW(child.c_str(), found.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
                ok = ::DeleteFileW(child.c_str()) != FALSE && ok;
            }
        } while (::FindNextFileW(find, &found));
        ::FindClose(find);
    }
    return ::RemoveDirectoryW(wide.c_str()) != FALSE && ok;
}

// Removes a component directory tree owned by WinShun without ever following
// directory junctions or symlinks (nested links are unlinked directly).
bool removeTreeWithoutFollowingLinks(const QString& path)
{
    if (path.isEmpty())
        return true;
    const std::wstring wide = win32::longPath(QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString());
    return removeWideTree(wide);
}
}

QString verify(const QByteArray& bytes, const Package& spec, const std::atomic_bool& cancelled)
{
    return readArchive(bytes, spec, cancelled);
}

quint32 renameComponentFolder(const QString& source, const QString& destination, const std::atomic_bool* cancelled)
{
    using namespace std::chrono_literals;
    const auto native = [](const QString& path) {
        return win32::longPath(QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString());
    };
    const auto from = native(source);
    const auto to = native(destination);

    // A scanner or reader can hold the directory open just as it is published.
    // Use a same-volume rename with no overwrite, even when retrying.
    for (int attempt = 0; ; ++attempt) {
        if (cancelled && cancelled->load())
            return ERROR_CANCELLED;
        if (::MoveFileExW(from.c_str(), to.c_str(), 0))
            return ERROR_SUCCESS;
        const DWORD error = ::GetLastError();
        const bool retryable = error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION;
        if (!retryable || attempt == 15) {
            qWarning("OCR: could not rename a component folder (Windows error %lu)", error);
            return error;
        }
        std::this_thread::sleep_for(100ms);
    }
}

QString install(const QByteArray& bytes, const QString& root, const Package& spec, const std::atomic_bool& cancelled)
{
    if (bytes.isEmpty() || bytes.size() > kMaxArchive || spec.files.isEmpty() || spec.version != QString(kVersion))
        return tr("增强识别包无效，请重新下载。");
    if (!QDir().mkpath(root))
        return tr("无法创建增强识别的安装目录。");
    QLockFile lock(root + u"/ocr-install.lock"_s);
    if (!lock.tryLock(0))
        return tr("另一个窗口正在安装增强识别，完成后会自动可用。");
    QTemporaryDir staged(root + u"/ocr-install-XXXXXX"_s);
    if (!staged.isValid())
        return tr("无法创建增强识别的安装目录。");
    if (const QString error = readArchive(bytes, spec, cancelled, staged.path()); !error.isEmpty())
        return error;
    QSaveFile receipt(staged.path() + u"/.ready"_s);
    const QByteArray version = spec.version.toUtf8();
    if (!receipt.open(QIODevice::WriteOnly) || receipt.write(version) != version.size() || !receipt.commit())
        return tr("无法保存增强识别文件。");
    const QString cancelledText = tr("已取消，稍后可以重新安装。");
    if (cancelled.load())
        return cancelledText;
    const QString destination = QDir(root).filePath(spec.version);
    QString previous;
    if (QFileInfo::exists(destination)) {
        previous = destination + u".previous-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (const auto error = renameComponentFolder(destination, previous, &cancelled); error == ERROR_CANCELLED)
            return cancelledText;
        else if (error != ERROR_SUCCESS)
            return tr("无法移走原来的增强识别文件（Windows 错误 %1）。请关闭识别窗口或检查组件目录的权限后重试。").arg(error);
    }
    if (const auto error = renameComponentFolder(staged.path(), destination, &cancelled); error != ERROR_SUCCESS) {
        if (!previous.isEmpty() && renameComponentFolder(previous, destination) != ERROR_SUCCESS)
            return tr("无法恢复原来的增强识别文件，备份仍在组件目录的 %1 中。").arg(QFileInfo(previous).fileName());
        if (error == ERROR_CANCELLED)
            return cancelledText;
        if (previous.isEmpty())
            return tr("无法完成增强识别安装（Windows 错误 %1），请稍后重试。").arg(error);
        return tr("无法完成增强识别安装（Windows 错误 %1），原来的文件已恢复。").arg(error);
    }
    if (!previous.isEmpty())
        removeTreeWithoutFollowingLinks(previous);
    staged.setAutoRemove(false);
    return {};
}

int sweepLeftovers(const QString& root)
{
    if (root.isEmpty())
        return 0;
    const QFileInfo rootInfo(root);
    if (!rootInfo.isDir() || rootInfo.isSymLink() || rootInfo.isJunction())
        return 0;

    QLockFile ocrLock(root + u"/ocr-install.lock"_s);
    const bool ocrFree = ocrLock.tryLock(0);
    QLockFile modelLock(root + u"/ocr-model-install.lock"_s);
    const bool modelFree = modelLock.tryLock(0);
    QLockFile formulaLock(root + u"/formula-install.lock"_s);
    const bool formulaFree = formulaLock.tryLock(0);

    const QDir dir(root);
    int removed = 0;
    for (const QFileInfo& entry : dir.entryInfoList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)) {
        if (entry.isSymLink() || entry.isJunction())
            continue;
        const QString name = entry.fileName();
        const QString path = entry.absoluteFilePath();
        // Never touch any active component folder (note: kOwnVersion starts with "ocr-own-"
        // and kFormulaVersion starts with "formula-").
        if (name.compare(QString(kVersion), Qt::CaseInsensitive) == 0
            || name.compare(QString(kPreciseVersion), Qt::CaseInsensitive) == 0
            || name.compare(QString(kOwnVersion), Qt::CaseInsensitive) == 0
            || name.compare(QString(kFormulaVersion), Qt::CaseInsensitive) == 0) {
            continue;
        }
        bool stale = false;
        if (ocrFree) {
            if (name.contains(u".previous-"_s, Qt::CaseInsensitive)
                || name.startsWith(u"ocr-install-"_s, Qt::CaseInsensitive)
                || name.startsWith(u"ppocr-"_s, Qt::CaseInsensitive)) {
                stale = true;
            }
        }
        if (!stale && modelFree) {
            if (name.startsWith(u"ocr-model-"_s, Qt::CaseInsensitive)
                || name.startsWith(u"ocr-own-"_s, Qt::CaseInsensitive)) {
                stale = true;
            }
        }
        if (!stale && formulaFree) {
            if (name.startsWith(u"formula-"_s, Qt::CaseInsensitive)
                && !QFileInfo(path + u"/.ready"_s).isFile()) {
                stale = true;
            }
        }
        if (stale && removeTreeWithoutFollowingLinks(path))
            ++removed;
    }
    return removed;
}

Model preciseSpec()
{
    return {u"https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv6/rec/PP-OCRv6_rec_small.onnx"_s,
        "6f327246b50388f3c176ae304bd95767ea6dc0c9ae92153ef8cbe210b3c14884", 21234383};
}

QString installPrecise(const QByteArray& model, const Model& spec, const std::atomic_bool& cancelled)
{
    if (spec.size <= 0 || model.size() != spec.size || QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex() != spec.sha256)
        return tr("高精度模型未通过校验，请重新下载。");
    const QString root = componentsRoot();
    if (!QDir().mkpath(root))
        return tr("无法创建高精度模型的安装目录。");
    QLockFile lock(root + u"/ocr-model-install.lock"_s);
    if (!lock.tryLock(0))
        return tr("另一个窗口正在安装高精度模型，完成后会自动可用。");
    QTemporaryDir staged(root + u"/ocr-model-XXXXXX"_s);
    if (!staged.isValid())
        return tr("无法创建高精度模型的安装目录。");
    const auto save = [&](const QString& name, const QByteArray& content) {
        QSaveFile file(staged.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size() && file.commit();
    };
    if (!save(QString(kPreciseModel), model) || !save(u".ready"_s, QString(kPreciseVersion).toUtf8()))
        return tr("无法保存高精度模型，请检查磁盘空间。");
    if (cancelled.load())
        return tr("已取消，稍后可以重新安装。");
    // What is left of an earlier copy (no receipt, or one being read) out of the way first.
    const QString destination = preciseFolder();
    if (QFileInfo::exists(destination) && !QDir(destination).removeRecursively())
        return tr("高精度模型正在使用，请关闭识别窗口后重试。");
    if (!QDir().rename(staged.path(), destination))
        return tr("无法完成高精度模型的安装。");
    staged.setAutoRemove(false);
    return {};
}

QString removePrecise()
{
    const QString folder = preciseFolder();
    if (!QFileInfo::exists(folder))
        return {};
    // The receipt first: no reader takes the model from here on, whatever
    // of the rest a reader still holds open goes with the next removal.
    QFile::remove(folder + u"/.ready"_s);
    if (!preciseModel().isEmpty())
        return tr("高精度模型正在使用，请关闭识别窗口后重试。");
    QDir(folder).removeRecursively();
    return {};
}

QString installOwn(const QString& file, const QString& programFolder, const std::atomic_bool& cancelled)
{
    const QFileInfo picked(file);
    if (!picked.isFile() || picked.size() <= 0 || picked.size() > (512ll << 20))
        return tr("这个文件不能用作识别模型。");
    if (ocr::folder(programFolder).isEmpty())
        return tr("请先安装增强文字识别。");
    // Its characters: in the model, else the .txt of its name beside it.
    QString dictionary;
    QString why;
    if (!PaddleOcr::tryReadingModel(programFolder, file, {}, &why)) {
        const QString beside = picked.absolutePath() + u'/' + picked.completeBaseName() + u".txt"_s;
        if (why != u"no characters in the reading model")
            return tr("这个文件不能用作识别模型：它不是 PP-OCR 的文字识别（rec）模型。");
        if (!QFileInfo(beside).isFile())
            return tr("这个模型里没有字典。把它的字典文件改成同名的 %1，和模型放在同一个文件夹里再选。").arg(QFileInfo(beside).fileName());
        if (!PaddleOcr::tryReadingModel(programFolder, file, beside, &why))
            return tr("这个模型和旁边的字典 %1 对不上（字数不符），或不是 PP-OCR 的文字识别（rec）模型。").arg(QFileInfo(beside).fileName());
        dictionary = beside;
    }
    if (cancelled.load())
        return tr("已取消。");
    const QString root = componentsRoot();
    if (!QDir().mkpath(root))
        return tr("无法保存这个模型，请检查磁盘空间。");
    QLockFile lock(root + u"/ocr-model-install.lock"_s);
    if (!lock.tryLock(0))
        return tr("另一个窗口正在安装模型，请稍后再试。");
    QTemporaryDir staged(root + u"/ocr-own-XXXXXX"_s);
    QSaveFile receipt(staged.filePath(u".ready"_s));
    const QByteArray name = picked.fileName().toUtf8();
    if (!staged.isValid() || !QFile::copy(file, staged.filePath(u"model.onnx"_s))
        || (!dictionary.isEmpty() && !QFile::copy(dictionary, staged.filePath(u"dictionary.txt"_s)))
        || !receipt.open(QIODevice::WriteOnly) || receipt.write(name) != name.size() || !receipt.commit())
        return tr("无法保存这个模型，请检查磁盘空间。");
    const QString destination = ownFolder();
    if (QFileInfo::exists(destination) && !QDir(destination).removeRecursively())
        return tr("原来的模型正在使用，请关闭识别窗口后重试。");
    if (!QDir().rename(staged.path(), destination))
        return tr("无法保存这个模型，请检查磁盘空间。");
    staged.setAutoRemove(false);
    return {};
}

QString removeOwn()
{
    const QString folder = ownFolder();
    if (!QFileInfo::exists(folder))
        return {};
    QFile::remove(folder + u"/.ready"_s); // no reader takes it from here on
    if (!ownModel().file.isEmpty())
        return tr("原来的模型正在使用，请关闭识别窗口后重试。");
    QDir(folder).removeRecursively();
    return {};
}

QList<Language> languages()
{
    // Sizes and hashes as ModelScope lists them for RapidOCR v3.10.0.
    const auto at = [](const char16_t* id, const char16_t* file, const char* sha256, qint64 size) {
        return Language {QString(id),
            {u"https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv5/rec/"_s + QString(file), sha256, size}};
    };
    return {
        at(u"korean", u"korean_PP-OCRv5_rec_mobile.onnx", "cd6e2ea50f6943ca7271eb8c56a877a5a90720b7047fe9c41a2e541a25773c9b", 13488748),
        at(u"eslav", u"eslav_PP-OCRv5_rec_mobile.onnx", "08705d6721849b1347d26187f15a5e362c431963a2a62bfff4feac578c489aab", 7911802),
        at(u"latin", u"latin_PP-OCRv5_rec_mobile.onnx", "b20bd37c168a570f583afbc8cd7925603890efbcdc000a59e22c269d160b5f5a", 7904513),
        at(u"th", u"th_PP-OCRv5_rec_mobile.onnx", "de541dd83161c241ff426f7ecfd602a0ba77d686cf3ab9a6c255ea82fd08006e", 7915294),
        at(u"el", u"el_PP-OCRv5_rec_mobile.onnx", "b4368bccd557123c702b7549fee6cd1e94b581337d1c9b65310f109131542b7f", 7832350),
        at(u"devanagari", u"devanagari_PP-OCRv5_rec_mobile.onnx", "d6f0a906580e3fa6b324a318718f1f31f268b6ea8ef985f91c2012a37f52c91e", 7940361),
        at(u"arabic", u"arabic_PP-OCRv5_rec_mobile.onnx", "c1192e632d0baa9146ae5b756a0e635e3dc63c1733737ebfd1629e87144e9295", 8023828),
    };
}

QString fileName(const Model& model)
{
    return QString(model.url).replace(u'\\', u'/').section(u'/', -1);
}

QJsonObject diagnosticStatus(const QString& programFolder)
{
    const bool installed = !folder(programFolder).isEmpty();
    QJsonObject out {{u"installed"_s, installed}};
    if (!installed) {
        out.insert(u"model"_s, u"none"_s);
        return out;
    }
    if (const OwnModel own = ownModel(); !own.file.isEmpty()) {
        if (const QString lang = activeLanguageId(); !lang.isEmpty()) {
            out.insert(u"model"_s, u"language"_s);
            out.insert(u"language"_s, lang);
        } else {
            out.insert(u"model"_s, u"own"_s);
        }
        return out;
    }
    out.insert(u"model"_s, preciseModel().isEmpty() ? u"tiny"_s : u"precise"_s);
    return out;
}

} // namespace ocr

OcrModel::OcrModel(QObject* parent, download::Fetcher fetcher, ocr::Model spec, const QString& programFolder)
    : QObject(parent)
    , m_fetcher(std::move(fetcher))
    , m_spec(std::move(spec))
    , m_programFolder(programFolder.isEmpty() ? QCoreApplication::applicationDirPath() : programFolder)
{
    QDir().mkpath(ocr::componentsRoot());
    m_watcher.addPath(ocr::componentsRoot());
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &OcrModel::refresh);
    refresh();
}

OcrModel::~OcrModel()
{
    if (m_cancel)
        m_cancel->store(true);
}

QString OcrModel::downloadSize() const
{
    return tr("约 %1 MB").arg((m_spec.size + 999999) / 1000000);
}

void OcrModel::refresh()
{
    // The components folder alone is watched: the model's own folder comes
    // and goes whole, and a watch on it would hold it open against that.
    const bool installed = !ocr::preciseModel().isEmpty();
    const QString ownName = ocr::ownModel().name;
    if (m_installed != installed || m_ownName != ownName) {
        m_installed = installed;
        m_ownName = ownName;
        // A language's model is known by its file's name, picked by hand too.
        const auto found = std::ranges::find_if(m_languages, [&](const ocr::Language& language) { return ocr::fileName(language.model) == ownName; });
        m_language = found == m_languages.end() ? QString() : found->id;
        if (!m_busy) {
            m_status.clear();
            m_languageStatus.clear();
            m_languageLink.clear();
        }
        emit changed();
    }
}

QVariantList OcrModel::languages() const
{
    // By the ids of ocr::languages(); one not named here shows by its id.
    const QHash<QString, QString> names {
        {u"korean"_s, tr("韩文")},
        {u"eslav"_s, tr("俄文、乌克兰文、白俄罗斯文")},
        {u"latin"_s, tr("法文、德文、西班牙文等（拉丁字母）")},
        {u"th"_s, tr("泰文")},
        {u"el"_s, tr("希腊文")},
        {u"devanagari"_s, tr("印地文等（天城文）")},
        {u"arabic"_s, tr("阿拉伯文、波斯文等")},
    };
    QVariantList list {QVariantMap {{u"value"_s, QString()}, {u"text"_s, tr("不用")}}};
    for (const ocr::Language& language : m_languages)
        list.append(QVariantMap {{u"value"_s, language.id}, {u"text"_s, names.value(language.id, language.id)}});
    return list;
}

void OcrModel::useLanguage(const QString& id)
{
    if (m_busy || id == m_language)
        return;
    m_languageLink.clear();
    if (id.isEmpty()) {
        const QString error = ocr::removeOwn();
        refresh();
        m_languageStatus = error;
        emit changed();
        return;
    }
    const auto found = std::ranges::find(m_languages, id, &ocr::Language::id);
    if (found == m_languages.end())
        return;
    m_busy = true;
    m_languageTask = true;
    m_progress = 0;
    m_languageStatus = tr("正在检查这个模型…");
    m_cancel = std::make_shared<std::atomic_bool>(false);
    emit changed();
    m_worker = std::jthread([self = QPointer(this), spec = found->model, folder = m_programFolder, cancel = m_cancel, fetcher = m_fetcher] {
        const auto progress = [self, cancel, spec](qint64 received) {
            if (cancel->load())
                return false;
            if (self)
                QMetaObject::invokeMethod(self, [self, received, spec] {
                    if (self) {
                        self->m_progress = std::min(0.99, static_cast<double>(received) / std::max<qint64>(1, spec.size));
                        emit self->changed();
                    }
                }, Qt::QueuedConnection);
            return true;
        };
        const download::Fetcher web = fetcher ? fetcher : [](const QString& url, qint64 maxBytes, const download::Progress& onProgress) {
            http::Response response = http::get(url, {}, 15000, maxBytes, http::Session::Own, onProgress);
            return download::Fetched {response.status, std::move(response.body), response.error};
        };
        const auto genuine = [&](const QByteArray& content) {
            return content.size() == spec.size && QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex() == spec.sha256;
        };
        // Keep verified downloads apart from the active model. Switching back to
        // the default reader removes only that active copy. Never cache user files.
        const QString name = ocr::fileName(spec);
        const QDir cache(ocr::componentsRoot() + u"/ocr-languages"_s);
        const QString path = cache.filePath(name);
        const auto linked = [](const QFileInfo& entry) { return entry.isJunction() || entry.isSymbolicLink(); };
        const bool local = !linked(QFileInfo(cache.path())) && !linked(QFileInfo(path));
        QByteArray bytes;
        if (QFile saved(path); local && saved.open(QIODevice::ReadOnly) && saved.size() == spec.size)
            bytes = saved.read(spec.size);
        const bool hit = genuine(bytes);
        QString error;
        QString link;
        if (!hit && !cancel->load()) {
            bytes.clear();
            if (self)
                QMetaObject::invokeMethod(self, [self] {
                    if (self && !self->m_cancel->load()) {
                        self->m_languageStatus = tr("正在下载这种语言的识别模型…");
                        emit self->changed();
                    }
                }, Qt::QueuedConnection);
            auto fetched = download::fetch(spec.url, spec.size, web, progress, genuine);
            recordDownload(u"ocr-language"_s, spec.url, fetched, *cancel);
            if (fetched.status == 200 && genuine(fetched.body))
                bytes = std::move(fetched.body);
            else {
                error = tr("下载没有完成，请检查网络后重试。这台电脑连不上网时，点下面的“复制下载地址”。");
                link = spec.url;
            }
        }
        if (error.isEmpty() && !cancel->load()) {
            // Install the exact bytes checked above even if another window replaces
            // the cache entry. The receipt identifies the language by file name.
            QTemporaryDir fetchedTo;
            const QString file = fetchedTo.filePath(name);
            QSaveFile saved(file);
            if (!fetchedTo.isValid() || !saved.open(QIODevice::WriteOnly) || saved.write(bytes) != bytes.size() || !saved.commit())
                error = tr("无法保存这个模型，请检查磁盘空间。");
            else
                error = ocr::installOwn(file, folder, *cancel);
            if (local && !hit && error.isEmpty() && !cancel->load()) {
                QSaveFile keep(path);
                if (!cache.mkpath(u"."_s) || !keep.open(QIODevice::WriteOnly) || keep.write(bytes) != bytes.size() || !keep.commit()) {
                    qWarning("OCR: could not cache the installed language model");
                    diagnostics::record(u"ocr-language-cache-write-failed"_s, {{u"error"_s, int(keep.error())}});
                }
            }
        }
        if (cancel->load()) {
            error = tr("已取消。");
            link.clear();
        }
        if (self)
            QMetaObject::invokeMethod(self, [self, error, link] {
                if (!self)
                    return;
                self->m_busy = false;
                self->m_languageTask = false;
                self->refresh();
                self->m_languageStatus = error;
                self->m_languageLink = link;
                self->m_progress = error.isEmpty() ? 1 : 0;
                emit self->changed();
            }, Qt::QueuedConnection);
    });
}

void OcrModel::chooseOwn()
{
    emit ownRequested();
}

void OcrModel::removeOwn()
{
    if (m_busy || m_ownName.isEmpty())
        return;
    const QString error = ocr::removeOwn();
    refresh();
    m_status = error;
    emit changed();
}

void OcrModel::useOwnFile(const QString& file)
{
    if (m_busy)
        return;
    m_busy = true;
    m_progress = 0;
    m_status = tr("正在检查这个模型…");
    m_cancel = std::make_shared<std::atomic_bool>(false);
    emit changed();
    m_worker = std::jthread([self = QPointer(this), file, folder = m_programFolder, cancel = m_cancel] {
        const QString error = ocr::installOwn(file, folder, *cancel);
        if (self)
            QMetaObject::invokeMethod(self, [self, error] {
                if (!self)
                    return;
                self->m_busy = false;
                self->refresh();
                self->m_status = error;
                emit self->changed();
            }, Qt::QueuedConnection);
    });
}

void OcrModel::download()
{
    const QString given = qEnvironmentVariable("WINSHUN_OCR_MODEL");
    start(given.isEmpty() ? m_spec.url : given);
}

void OcrModel::cancel()
{
    if (m_cancel && m_busy) {
        m_cancel->store(true);
        (m_languageTask ? m_languageStatus : m_status) = tr("正在取消…");
        emit changed();
    }
}

void OcrModel::installLocal()
{
    emit localRequested();
}

void OcrModel::installFile(const QString& file) { start(file); }

void OcrModel::remove()
{
    if (m_busy || !m_installed)
        return;
    const QString error = ocr::removePrecise();
    refresh();
    m_status = error;
    m_progress = 0;
    emit changed();
}

void OcrModel::start(const QString& source)
{
    if (m_busy || m_installed)
        return;
    m_busy = true;
    m_progress = 0;
    m_status = tr("正在下载高精度模型…");
    m_cancel = std::make_shared<std::atomic_bool>(false);
    emit changed();
    m_worker = std::jthread([self = QPointer(this), source, spec = m_spec, cancel = m_cancel, fetcher = m_fetcher] {
        const auto progress = [self, cancel, spec](qint64 received) {
            if (cancel->load())
                return false;
            if (self)
                QMetaObject::invokeMethod(self, [self, received, spec] {
                    if (self) {
                        self->m_progress = std::min(0.99, static_cast<double>(received) / std::max<qint64>(1, spec.size));
                        emit self->changed();
                    }
                }, Qt::QueuedConnection);
            return true;
        };
        const download::Fetcher web = fetcher ? fetcher : [](const QString& url, qint64 maxBytes, const download::Progress& onProgress) {
            http::Response response = http::get(url, {}, 15000, maxBytes, http::Session::Own, onProgress);
            return download::Fetched {response.status, std::move(response.body), response.error};
        };
        const auto genuine = [&](const QByteArray& content) {
            return content.size() == spec.size && QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex() == spec.sha256;
        };
        const download::Fetched fetched = download::fetch(source, spec.size, web, progress, genuine);
        recordDownload(u"ocr-precise"_s, source, fetched, *cancel);
        const QString scheme = QUrl(source).scheme();
        QString error;
        if (scheme != u"http" && scheme != u"https" && (fetched.status != 200 || !genuine(fetched.body)))
            error = tr("这不是高精度模型文件 %1。").arg(QString(ocr::kPreciseModel)); // a file picked by hand
        else if (fetched.status != 200)
            error = tr("下载没有完成，请检查网络后重试，或从本地安装模型文件。");
        else
            error = ocr::installPrecise(fetched.body, spec, *cancel);
        if (cancel->load())
            error = tr("已取消，稍后可以重新安装。");
        if (self)
            QMetaObject::invokeMethod(self, [self, error] {
                if (!self)
                    return;
                self->m_busy = false;
                self->refresh();
                self->m_status = error;
                self->m_progress = error.isEmpty() ? 1 : 0;
                emit self->changed();
            }, Qt::QueuedConnection);
    });
}

OcrPackage::OcrPackage(QObject* parent, const QString& programFolder, download::Fetcher fetcher)
    : QObject(parent)
    , m_programFolder(programFolder.isEmpty() ? QCoreApplication::applicationDirPath() : programFolder)
    , m_fetcher(std::move(fetcher))
    , m_precise(new OcrModel(this, m_fetcher, ocr::preciseSpec(), m_programFolder))
{
    QDir().mkpath(ocr::componentsRoot());
    m_watcher.addPath(ocr::componentsRoot());
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &OcrPackage::refresh);
    refresh();
    m_formula = new FormulaModel(this);
}

OcrPackage::~OcrPackage()
{
    if (m_cancel)
        m_cancel->store(true);
}

QString OcrPackage::downloadSize() const
{
    return tr("约 %1 MB").arg((ocr::package().downloadBytes + 999999) / 1000000);
}

void OcrPackage::refresh()
{
    const QString installed = QDir(ocr::componentsRoot()).filePath(QString(ocr::kVersion));
    for (const QString& path : {installed, installed + u"/ocr"_s, m_programFolder + u"/ocr"_s}) {
        if (QFileInfo(path).isDir() && !m_watcher.directories().contains(path))
            m_watcher.addPath(path);
    }
    const bool available = !ocr::folder(m_programFolder).isEmpty();
    if (m_available != available) {
        m_available = available;
        if (!m_busy)
            m_status.clear();
        emit changed();
    }
}

QString OcrPackage::link() const
{
    return u"https://github.com/LingCore/WinShun/releases/download/v"_s + QString::fromLatin1(WINSHUN_VERSION) + u'/' + ocr::package().name;
}

void OcrPackage::download()
{
    const QString given = qEnvironmentVariable("WINSHUN_OCR_PACKAGE");
    start(given.isEmpty() ? link() : given);
}

void OcrPackage::cancel()
{
    if (m_cancel && m_busy) {
        m_cancel->store(true);
        m_status = tr("正在取消…");
        emit changed();
    }
}

void OcrPackage::installLocal()
{
    emit localRequested();
}

void OcrPackage::installFile(const QString& file) { start(file); }

void OcrPackage::start(const QString& source)
{
    if (m_busy || m_available)
        return;
    const ocr::Package spec = ocr::package();
    m_busy = true;
    m_progress = 0;
    m_status = tr("正在下载安装增强识别…");
    m_cancel = std::make_shared<std::atomic_bool>(false);
    emit changed();
    m_worker = std::jthread([self = QPointer(this), source, spec, root = ocr::componentsRoot(), cancel = m_cancel, fetcher = m_fetcher] {
        QByteArray bytes;
        QString error;
        const auto progress = [self, cancel, spec](qint64 received) {
            if (cancel->load())
                return false;
            if (self)
                QMetaObject::invokeMethod(self, [self, received, spec] {
                    if (self) {
                        self->m_progress = std::min(0.99, static_cast<double>(received) / std::max<qint64>(1, spec.downloadBytes));
                        emit self->changed();
                    }
                }, Qt::QueuedConnection);
            return true;
        };
        const download::Fetcher web = fetcher ? fetcher : [](const QString& url, qint64 maxBytes, const download::Progress& onProgress) {
            http::Response response = http::get(url, {}, 15000, maxBytes, http::Session::Own, onProgress);
            return download::Fetched {response.status, std::move(response.body), response.error};
        };
        const download::Fetched fetched = download::fetch(source, kMaxArchive, web, progress,
            [&](const QByteArray& content) { return ocr::verify(content, spec, *cancel).isEmpty(); });
        recordDownload(u"ocr-package"_s, source, fetched, *cancel);
        if (fetched.status == 200)
            bytes = fetched.body;
        else {
            const QString scheme = QUrl(source).scheme();
            error = scheme == u"http" || scheme == u"https"
                ? tr("下载没有完成，请检查网络后重试，或从本地安装增强识别包。")
                : tr("无法读取增强识别包。");
        }
        if (cancel->load())
            error = tr("已取消，稍后可以重新安装。");
        else if (error.isEmpty())
            error = ocr::install(bytes, root, spec, *cancel);
        if (self)
            QMetaObject::invokeMethod(self, [self, error] {
                if (!self)
                    return;
                self->m_busy = false;
                self->refresh();
                self->m_status = error.isEmpty() ? tr("增强识别已安装，可以离线使用。") : error;
                self->m_progress = error.isEmpty() ? 1 : 0;
                emit self->changed();
            }, Qt::QueuedConnection);
    });
}

} // namespace ws

#include "moc_OcrPackage.cpp"
