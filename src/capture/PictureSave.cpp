#include "PictureSave.h"

#include "Geometry.h"
#include "PictureWrite.h"
#include "platform/Shell.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QLocale>
#include <QThreadPool>

#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <future>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::capture {

namespace {

using Microsoft::WRL::ComPtr;

bool centerPicker(IFileDialog* dialog, HMONITOR monitor)
{
    ComPtr<IOleWindow> window;
    HWND hwnd = nullptr;
    RECT rect {};
    MONITORINFO info {sizeof(info)};
    if (FAILED(dialog->QueryInterface(IID_PPV_ARGS(&window))) || FAILED(window->GetWindow(&hwnd))
        || !::IsWindowVisible(hwnd) || !::GetWindowRect(hwnd, &rect) || !::GetMonitorInfoW(monitor, &info))
        return false;
    if (::IsZoomed(hwnd))
        return true;
    const RECT& work = info.rcWork;
    const int x = work.left + std::max(0L, (work.right - work.left - (rect.right - rect.left)) / 2);
    const int y = work.top + std::max(0L, (work.bottom - work.top - (rect.bottom - rect.top)) / 2);
    return ::SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE | SWP_NOOWNERZORDER);
}

struct Selection {
    SaveFormat format;
    int quality;
    bool operator==(const Selection&) const = default;
};

// The shell runs a modal message loop on its own STA. All COM calls stay there.
// At most one encoder runs per picker. Cancelling never waits for that worker.
class PictureDialog {
public:
    explicit PictureDialog(const QImage& image) : m_image(image) {}

    HRESULT show(IFileDialog* dialog, HWND owner)
    {
        m_dialog = dialog;
        POINT cursor {};
        ::GetCursorPos(&cursor);
        m_monitor = owner ? ::MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST)
                          : ::MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        if (FAILED(dialog->QueryInterface(IID_PPV_ARGS(&m_controls))))
            return dialog->Show(owner);

        const QString quality = QCoreApplication::translate("ws::capture::PictureWrite", "画质");
        const QString automatic = QCoreApplication::translate("ws::capture::PictureWrite", "自动");
        m_controls->StartVisualGroup(kGroup, reinterpret_cast<LPCWSTR>(quality.utf16()));
        m_controls->AddComboBox(kQuality);
        m_controls->AddControlItem(kQuality, kAuto, reinterpret_cast<LPCWSTR>(automatic.utf16()));
        for (int value = 100; value >= 5; value -= 5) {
            const QString label = QString::number(value) + u'%';
            m_controls->AddControlItem(kQuality, value, reinterpret_cast<LPCWSTR>(label.utf16()));
        }
        m_controls->SetSelectedControlItem(kQuality, kAuto);
        m_controls->EndVisualGroup();
        const QString size = QCoreApplication::translate("ws::capture::PictureWrite", "文件大小");
        m_controls->StartVisualGroup(kSizeGroup, reinterpret_cast<LPCWSTR>(size.utf16()));
        m_controls->AddText(kSize, L"…");
        m_controls->EndVisualGroup();
        update();
        active = this;
        const UINT_PTR timer = ::SetTimer(nullptr, 0, 80, [](HWND, UINT, UINT_PTR, DWORD) {
            if (active)
                active->update();
        });
        const HRESULT result = dialog->Show(owner);
        if (timer)
            ::KillTimer(nullptr, timer);
        active = nullptr;
        if (SUCCEEDED(result))
            readSelection();
        m_controls.Reset();
        return result;
    }

    PictureTarget take(QString path)
    {
        if (path.isEmpty() || !m_selection)
            return {path};
        const auto [format, quality] = *m_selection;
        // A typed extension can override the filter. Never put bytes of another format in it.
        const auto suffix = QFileInfo(path).suffix().toLower();
        if (suffix != fileExtension(format).sliced(1) && !(format == SaveFormat::Jpeg && suffix == u"jpeg")
            && !(format == SaveFormat::Tiff && suffix == u"tiff"))
            return {path};
        if (m_encoding != *m_selection)
            return {path, quality};
        return {path, quality, std::move(m_pending)};
    }

private:
    static constexpr DWORD kGroup = 1001, kQuality = 1002, kSize = 1003, kSizeGroup = 1004, kAuto = 101;
    static inline thread_local PictureDialog* active = nullptr;
    const QImage& m_image;
    IFileDialog* m_dialog = nullptr;
    ComPtr<IFileDialogCustomize> m_controls;
    HMONITOR m_monitor = nullptr;
    std::optional<Selection> m_selection;
    Selection m_encoding {};
    std::shared_future<QByteArray> m_pending;
    bool m_reported = false;
    bool m_dirty = false;

    void label(const QString& value)
    {
        m_controls->SetControlLabel(kSize, reinterpret_cast<LPCWSTR>(value.utf16()));
    }

    void readSelection()
    {
        UINT index = 0;
        if (FAILED(m_dialog->GetFileTypeIndex(&index)) || !index || index > static_cast<UINT>(SaveFormat::Tiff) + 1)
            return;
        const auto format = static_cast<SaveFormat>(index - 1);
        const bool adjustable = format == SaveFormat::Jpeg || format == SaveFormat::Webp;
        DWORD item = kAuto;
        if (adjustable)
            m_controls->GetSelectedControlItem(kQuality, &item);
        const Selection current {format, item <= 100 ? static_cast<int>(item) : 0};
        if (m_selection == current)
            return;
        m_selection = current;
        m_controls->SetControlState(kGroup, adjustable ? CDCS_ENABLEDVISIBLE : CDCS_INACTIVE);
        m_reported = false;
        m_dirty = true;
        label(u"…"_s);
    }

    void update()
    {
        if (m_monitor && m_selection && centerPicker(m_dialog, m_monitor))
            m_monitor = nullptr;
        readSelection();
        if (m_pending.valid() && !m_reported) {
            if (m_pending.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
                return;
            if (m_selection == m_encoding) {
                m_dirty = false;
                m_reported = true;
                const auto& bytes = m_pending.get();
                label(bytes.isEmpty() ? u"—"_s
                                      : QLocale().formattedDataSize(bytes.size(), 2, QLocale::DataSizeTraditionalFormat));
            } else {
                m_pending = {};
            }
        }
        if (!m_dirty)
            return;
        m_dirty = false;
        // Bound the extra memory for very long captures. Saving itself is still available.
        if (m_image.sizeInBytes() > 96 * 1024 * 1024) {
            label(u"—"_s);
            return;
        }
        m_encoding = *m_selection;
        std::packaged_task<QByteArray()> encode([image = m_image, selection = m_encoding] {
            try {
                return picturePreview(image, selection.format, selection.quality);
            } catch (...) {
                return QByteArray();
            }
        });
        m_pending = encode.get_future().share();
        QThreadPool::globalInstance()->start(std::move(encode));
    }
};

} // namespace

PictureTarget choosePictureSavePath(HWND owner, const QString& title, SaveFormat defaultFormat, const QString& suggestedBaseName,
    const QString& nameFormat, const QImage& image, const QString& sourceApp)
{
    const std::vector<shell::SaveFileFilter> filters {
        {QCoreApplication::translate("ws::capture::PictureWrite", "PNG 图片"), u"*.png"_s, u"png"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "PDF 文档"), u"*.pdf"_s, u"pdf"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "JPEG 图片"), u"*.jpg;*.jpeg"_s, u"jpg"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "WebP 图片（文件小）"), u"*.webp"_s, u"webp"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "BMP 图片"), u"*.bmp"_s, u"bmp"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "TIFF 图片"), u"*.tif;*.tiff"_s, u"tiff"_s},
    };
    const QSize imageSize = image.size();
    const int index = static_cast<int>(fittingFormat(defaultFormat, imageSize));
    const int clamped = std::clamp(index, 0, static_cast<int>(filters.size()) - 1);
    const QString base = suggestedBaseName.isEmpty()
        ? QFileInfo(screenshotFileName(QDateTime::currentDateTime(), {}, nameFormat, imageSize, sourceApp)).completeBaseName()
        : suggestedBaseName;
    const QString fileName = base + u'.' + filters[static_cast<std::size_t>(clamped)].extension;
    PictureDialog picker(image);
    const QString path = shell::pickSaveFile(owner, title, fileName, filters, clamped,
        [&](IFileDialog* dialog, HWND parent) { return picker.show(dialog, parent); });
    return picker.take(path);
}

} // namespace ws::capture
