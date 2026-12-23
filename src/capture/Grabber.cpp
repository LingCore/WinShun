// C++/WinRT before Qt's headers: Qt's "signals" and "slots" macros would
// rewrite what is in it (as in platform/TextRecognizer.cpp).
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

#include "Grabber.h"

#include "Hdr.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QScopeGuard>

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_5.h>

#include <Windows.Graphics.Capture.Interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <cwchar>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>

using namespace Qt::StringLiterals;

namespace wgc = winrt::Windows::Graphics::Capture;
namespace wdx = winrt::Windows::Graphics::DirectX;
namespace wd3d = winrt::Windows::Graphics::DirectX::Direct3D11;

namespace ws::capture {

namespace {

constexpr DWORD kFrameWaitMs = 1000; // a frame comes in 6–11 ms (stage 0); a second means WGC is stuck
constexpr qint64 kDupWaitMs = 250; // DXGI Desktop Duplication returns a frame in 5-8 ms; fall back to WGC if stalled

// Borderless WGC access is granted once per process; caching Allowed avoids a
// cross-process WinRT round-trip if a Grabber is recreated after low-memory release.
std::atomic<bool> s_borderlessAllowed {false};

std::uint64_t packLuid(LUID luid) noexcept
{
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(luid.HighPart)) << 32)
        | static_cast<std::uint32_t>(luid.LowPart);
}

std::uint64_t adapterLuidOf(ID3D11Device* device) noexcept
{
    if (!device)
        return 0;
    winrt::com_ptr<IDXGIDevice> dxgi;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(dxgi.put()))))
        return 0;
    winrt::com_ptr<IDXGIAdapter> adapter;
    if (FAILED(dxgi->GetAdapter(adapter.put())))
        return 0;
    DXGI_ADAPTER_DESC desc {};
    if (FAILED(adapter->GetDesc(&desc)))
        return 0;
    return packLuid(desc.AdapterLuid);
}

QRect toRect(const RECT& r)
{
    return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

// The screen's pixels in `r` through GDI: CAPTUREBLT takes layered windows
// in too. SDR only (HDR monitors come out washed out).
//
// Straight into a DIB section whose pixels the picture then is: a
// compatible bitmap read back with GetDIBits is the same pixels copied a
// second time, into memory touched for the first time (4,000 page faults
// for 2560x1600). The section goes with the last copy of the picture.
QImage bitblt(const QRect& r)
{
    if (r.isEmpty())
        return {};
    const HDC screen = ::GetDC(nullptr);
    if (!screen)
        return {};
    const auto releaseScreen = qScopeGuard([screen] { ::ReleaseDC(nullptr, screen); });
    const HDC memory = ::CreateCompatibleDC(screen);
    if (!memory)
        return {};
    const auto releaseMemory = qScopeGuard([memory] { ::DeleteDC(memory); });
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = r.width();
    info.bmiHeader.biHeight = -r.height(); // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap)
            ::DeleteObject(bitmap);
        return {};
    }
    auto releaseBitmap = qScopeGuard([bitmap] { ::DeleteObject(bitmap); });
    const HGDIOBJ old = ::SelectObject(memory, bitmap);
    if (!old || old == HGDI_ERROR)
        return {};
    const bool ok = ::BitBlt(memory, 0, 0, r.width(), r.height(), screen, r.x(), r.y(), SRCCOPY | CAPTUREBLT);
    ::SelectObject(memory, old); // out of the DC before the pixels are read
    ::GdiFlush();
    if (!ok)
        return {};
    // A 32-bit section's rows are width x 4 bytes, as QImage's.
    QImage image(static_cast<uchar*>(bits), r.width(), r.height(), r.width() * 4, QImage::Format_RGB32,
        [](void* handle) { ::DeleteObject(static_cast<HBITMAP>(handle)); }, bitmap);
    if (image.isNull())
        return {};
    releaseBitmap.dismiss(); // the picture's now
    return image;
}

} // namespace

// A stream's state, shared by the capture thread's job, WGC's thread that
// hands frames over and the thread that asks for them.
struct StreamState {
    explicit StreamState(const QRect& r)
        : region(r)
    {
    }
    ~StreamState()
    {
        ::CloseHandle(wake);
        ::CloseHandle(stop);
    }

    const QRect region; // physical pixels, virtual desktop
    bool hdr = false; // set before `started`
    HANDLE wake = ::CreateEventW(nullptr, FALSE, FALSE, nullptr); // a frame came, or one is asked for
    HANDLE stop = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::promise<bool> started;
    std::promise<void> finished;

    std::mutex mutex;
    std::condition_variable read; // a frame was read back
    wgc::Direct3D11CaptureFrame pending {nullptr}; // the newest frame WGC gave, not read yet
    quint64 given = 0; // frames WGC gave
    quint64 pendingNumber = 0;
    bool wanted = false; // next() waits for a frame after `wantedAfter`
    quint64 wantedAfter = 0;
    QImage image; // the last frame read back
    quint64 imageNumber = 0;
    bool ended = false;
};

class StreamImpl : public Grabber::Stream {
public:
    StreamImpl(std::shared_ptr<StreamState> state, std::future<void> finished)
        : m_state(std::move(state))
        , m_finished(std::move(finished))
    {
    }
    ~StreamImpl() override
    {
        ::SetEvent(m_state->stop);
        m_finished.wait();
    }

    Frame next(quint64 after, int timeoutMs) override
    {
        StreamState& s = *m_state;
        std::unique_lock lock(s.mutex);
        if (s.imageNumber <= after) {
            s.wanted = true;
            s.wantedAfter = after;
            ::SetEvent(s.wake);
            s.read.wait_for(lock, std::chrono::milliseconds(std::max(0, timeoutMs)),
                [&] { return s.ended || s.imageNumber > after; });
        }
        if (s.imageNumber <= after)
            return {};
        return {s.image, s.imageNumber};
    }

    bool hdr() const override { return m_state->hdr; }

private:
    std::shared_ptr<StreamState> m_state;
    std::future<void> m_finished;
};

struct Grabber::Worker {
    struct Monitor {
        HMONITOR handle = nullptr;
        std::wstring deviceName;
        QRect rect;
        DisplayColorMode color;
        bool simulatedHdr = false; // WINSHUN_TEST_HDR_CAPTURE forced on an SDR screen
        wgc::GraphicsCaptureItem item {nullptr};
    };

    // Per-adapter D3D11 device for DXGI Desktop Duplication (handles hybrid-GPU
    // laptops where the internal HDR panel sits on a different adapter from the dGPU).
    struct DupDevice {
        std::uint64_t luid = 0;
        winrt::com_ptr<ID3D11Device> d3d;
        winrt::com_ptr<ID3D11DeviceContext> context;
    };

    std::thread thread;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::function<void()>> jobs;
    bool stopping = false;
    HANDLE quit = ::CreateEventW(nullptr, TRUE, FALSE, nullptr); // ends a stream's job too

    // Only touched on the thread:
    winrt::com_ptr<ID3D11Device> d3d;
    winrt::com_ptr<ID3D11DeviceContext> context;
    wd3d::IDirect3DDevice device {nullptr};
    std::vector<DupDevice> dupDevices;
    bool borderless = s_borderlessAllowed.load(std::memory_order_relaxed);
    std::vector<Monitor> monitors;
    // Published from the worker thread for lock-free idle retention checks on the GUI thread.
    std::atomic<bool> hdrDeviceReady {false};
    std::atomic<std::uint64_t> adapterLuid {0};

    Worker()
    {
        thread = std::thread([this] { run(); });
        post([this] { prepare(); });
    }

    ~Worker()
    {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        ::SetEvent(quit);
        thread.join();
        ::CloseHandle(quit);
    }

    void post(std::function<void()> job)
    {
        {
            const std::lock_guard lock(mutex);
            jobs.push_back(std::move(job));
        }
        wake.notify_all();
    }

    void run()
    {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stopping || !jobs.empty(); });
                if (jobs.empty())
                    break; // stopping, nothing left
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            job();
        }
        // The WinRT and D3D objects go on the thread that made them.
        releaseDevice();
        monitors.clear();
        winrt::uninit_apartment();
    }

    bool hasHdrMonitor() const
    {
        return std::ranges::any_of(monitors, [](const Monitor& m) { return m.color.hdr; });
    }

    bool hasRealHdrMonitor() const
    {
        return std::ranges::any_of(monitors, [](const Monitor& m) { return m.color.hdr && !m.simulatedHdr; });
    }

    static bool testDxgiDup()
    {
        return qEnvironmentVariableIsSet("WINSHUN_TEST_DXGI_DUP");
    }

    static void trimOne(ID3D11Device* dev, ID3D11DeviceContext* ctx)
    {
        if (!dev || !ctx)
            return;
        ctx->ClearState();
        ctx->Flush();
        winrt::com_ptr<IDXGIDevice3> dxgi;
        if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(dxgi.put()))))
            dxgi->Trim();
    }

    void trimDevice()
    {
        trimOne(d3d.get(), context.get());
        for (const DupDevice& dup : dupDevices)
            trimOne(dup.d3d.get(), dup.context.get());
    }

    void releaseDevice()
    {
        hdrDeviceReady.store(false, std::memory_order_release);
        adapterLuid.store(0, std::memory_order_release);
        for (Monitor& m : monitors)
            m.item = nullptr;
        trimDevice();
        dupDevices.clear();
        if (device) {
            try {
                device.Close();
            } catch (const winrt::hresult_error&) {
            }
            device = nullptr;
        }
        context = nullptr;
        d3d = nullptr;
    }

    bool findOutput(const Monitor& m, winrt::com_ptr<IDXGIAdapter1>& adapterOut, winrt::com_ptr<IDXGIOutput>& outputOut) const
    {
        winrt::com_ptr<IDXGIFactory1> factory;
        if (FAILED(::CreateDXGIFactory1(IID_PPV_ARGS(factory.put()))))
            return false;
        for (UINT ai = 0;; ++ai) {
            winrt::com_ptr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(ai, adapter.put()) == DXGI_ERROR_NOT_FOUND)
                break;
            for (UINT oi = 0;; ++oi) {
                winrt::com_ptr<IDXGIOutput> output;
                if (adapter->EnumOutputs(oi, output.put()) == DXGI_ERROR_NOT_FOUND)
                    break;
                DXGI_OUTPUT_DESC desc {};
                if (FAILED(output->GetDesc(&desc)))
                    continue;
                if (desc.Monitor == m.handle || (!m.deviceName.empty() && std::wcscmp(desc.DeviceName, m.deviceName.c_str()) == 0)) {
                    adapterOut = std::move(adapter);
                    outputOut = std::move(output);
                    return true;
                }
            }
        }
        return false;
    }

    std::pair<ID3D11Device*, ID3D11DeviceContext*> ensureDupDevice(IDXGIAdapter1* adapter)
    {
        if (!adapter)
            return {nullptr, nullptr};
        DXGI_ADAPTER_DESC1 desc {};
        if (FAILED(adapter->GetDesc1(&desc)))
            return {nullptr, nullptr};
        const std::uint64_t luid = packLuid(desc.AdapterLuid);
        if (d3d && context && adapterLuidOf(d3d.get()) == luid)
            return {d3d.get(), context.get()};
        for (const DupDevice& existing : dupDevices) {
            if (existing.luid == luid)
                return {existing.d3d.get(), existing.context.get()};
        }
        DupDevice made;
        made.luid = luid;
        if (FAILED(::D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                D3D11_SDK_VERSION, made.d3d.put(), nullptr, made.context.put())))
            return {nullptr, nullptr};
        if (adapterLuid.load(std::memory_order_relaxed) == 0)
            adapterLuid.store(luid, std::memory_order_release);
        hdrDeviceReady.store(hasHdrMonitor() || testDxgiDup(), std::memory_order_release);
        dupDevices.push_back(std::move(made));
        return {dupDevices.back().d3d.get(), dupDevices.back().context.get()};
    }

    void prepareDuplication()
    {
        const bool forceDup = testDxgiDup();
        for (const Monitor& m : monitors) {
            if (!forceDup && (!m.color.hdr || m.simulatedHdr))
                continue;
            winrt::com_ptr<IDXGIAdapter1> adapter;
            winrt::com_ptr<IDXGIOutput> output;
            if (findOutput(m, adapter, output))
                ensureDupDevice(adapter.get());
        }
    }

    // A single SDR picture needs no resident GPU capture device. Real HDR
    // monitors warm a lightweight per-adapter D3D11 device for DXGI Desktop
    // Duplication (0 MB VRAM leak, ~6-8 ms capture) and only spin up WGC if
    // duplication cannot serve a frame or a continuous stream is requested.
    void prepare()
    {
        QElapsedTimer clock;
        clock.start();
        enumerate();
        const bool forceDup = testDxgiDup();
        if (hasRealHdrMonitor() || forceDup)
            prepareDuplication();
        if (hasHdrMonitor() && !hasRealHdrMonitor() && !forceDup)
            ensureDevice(); // WINSHUN_TEST_HDR_CAPTURE on SDR exercises WGC
        else if (!hasHdrMonitor() && !forceDup)
            releaseDevice();
        qInfo().noquote() << u"Screen capture: prepared in %1 ms (%2 monitor(s), DXGI %3, WGC %4, borderless %5)"_s
                                 .arg(clock.elapsed())
                                 .arg(monitors.size())
                                 .arg(!dupDevices.empty() ? u"yes"_s : u"no"_s, device ? u"yes"_s : u"no"_s,
                                     borderless ? u"yes"_s : u"no"_s);
    }

    bool ensureDevice()
    {
        try {
            if (!wgc::GraphicsCaptureSession::IsSupported()) {
                qWarning() << "Screen capture: Windows.Graphics.Capture is not supported here; BitBlt is used";
                return false;
            }
            // Borderless capture (GraphicsCaptureAccess) came with build
            // 20348: on Windows 10 every session draws a yellow border round
            // the screen, and before 2004 the pointer cannot be left out.
            // BitBlt there, as before, yet said so at once: asking threw
            // after a Direct3D device had been made for nothing.
            static const bool access = winrt::Windows::Foundation::Metadata::ApiInformation::IsTypePresent(
                L"Windows.Graphics.Capture.GraphicsCaptureAccess");
            if (!access) {
                static std::once_flag told;
                std::call_once(told, [] {
                    qInfo() << "Screen capture: no borderless Windows.Graphics.Capture before Windows 11; BitBlt is used";
                });
                return false;
            }
            if (!device) {
                winrt::check_hresult(::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                    D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, d3d.put(), nullptr, context.put()));
                const auto dxgi = d3d.as<IDXGIDevice>();
                winrt::com_ptr<::IInspectable> inspectable;
                winrt::check_hresult(::CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
                device = inspectable.as<wd3d::IDirect3DDevice>();
            }
            if (!borderless) {
                // Allowed for an unpackaged program without asking (stage 0);
                // without it the session draws a yellow border on the screen.
                const auto access = wgc::GraphicsCaptureAccess::RequestAccessAsync(wgc::GraphicsCaptureAccessKind::Borderless).get();
                borderless = access == winrt::Windows::Security::Authorization::AppCapabilityAccess::AppCapabilityAccessStatus::Allowed;
                if (borderless)
                    s_borderlessAllowed.store(true, std::memory_order_relaxed);
            }
            createItems();
            adapterLuid.store(adapterLuidOf(d3d.get()), std::memory_order_release);
            hdrDeviceReady.store(hasHdrMonitor(), std::memory_order_release);
        } catch (const winrt::hresult_error& e) {
            qWarning().noquote() << u"Screen capture: Windows.Graphics.Capture not ready (0x%1 %2); BitBlt is used"_s
                                        .arg(static_cast<quint32>(e.code().value), 8, 16, QChar(u'0'))
                                        .arg(QString::fromWCharArray(e.message().c_str()));
            releaseDevice();
        }
        return device != nullptr;
    }

    void enumerate()
    {
        monitors.clear();
        ::EnumDisplayMonitors(nullptr, nullptr,
            [](HMONITOR handle, HDC, LPRECT, LPARAM param) -> BOOL {
                auto* self = reinterpret_cast<Worker*>(param);
                MONITORINFOEXW info {};
                info.cbSize = sizeof info;
                if (!::GetMonitorInfoW(handle, &info))
                    return TRUE;
                Monitor m;
                m.handle = handle;
                m.deviceName = info.szDevice;
                m.rect = toRect(info.rcMonitor);
                m.color = displayColorMode(info.szDevice);
                if (!m.color.hdr && qEnvironmentVariableIsSet("WINSHUN_TEST_HDR_CAPTURE")) {
                    m.color = {true, 80.0}; // see Grabber::grab
                    m.simulatedHdr = true;
                }
                self->monitors.push_back(std::move(m));
                return TRUE;
            },
            reinterpret_cast<LPARAM>(this));
    }

    void createItems()
    {
        const auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        for (Monitor& m : monitors) {
            if (m.item)
                continue;
            try {
                winrt::check_hresult(interop->CreateForMonitor(m.handle, winrt::guid_of<wgc::GraphicsCaptureItem>(),
                    winrt::put_abi(m.item)));
            } catch (const winrt::hresult_error& e) {
                qWarning().noquote() << u"Screen capture: no capture item for a monitor (0x%1)"_s.arg(
                    static_cast<quint32>(e.code().value), 8, 16, QChar(u'0'));
                m.item = nullptr;
            }
        }
    }

    // One frame of every monitor that has an item, all sessions started
    // together; a monitor whose frame does not come is left with a null image.
    struct Pending {
        wgc::Direct3D11CaptureFramePool pool {nullptr};
        wgc::GraphicsCaptureSession session {nullptr};
        winrt::event_token token;
        HANDLE arrived = nullptr;
        std::atomic<bool> taken {false};
        wgc::Direct3D11CaptureFrame frame {nullptr};
    };

    static QImage readMappedTexture(const D3D11_MAPPED_SUBRESOURCE& mapped, const D3D11_TEXTURE2D_DESC& desc, const Monitor& m,
        HdrPixels* keep)
    {
        if (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
            QImage image = mapScRgbToSdr(static_cast<const std::uint16_t*>(mapped.pData), static_cast<int>(desc.Width),
                static_cast<int>(desc.Height), static_cast<int>(mapped.RowPitch), m.color.sdrWhiteNits);
            if (keep) {
                *keep = HdrPixels::fromScRgb(static_cast<const std::uint16_t*>(mapped.pData), static_cast<int>(desc.Width),
                    static_cast<int>(desc.Height), static_cast<int>(mapped.RowPitch), m.color.sdrWhiteNits);
            }
            return image;
        }
        QImage image(static_cast<int>(desc.Width), static_cast<int>(desc.Height), QImage::Format_RGB32);
        const std::size_t row = std::size_t(desc.Width) * 4;
        for (UINT y = 0; y < desc.Height; ++y)
            std::memcpy(image.scanLine(static_cast<int>(y)),
                static_cast<const std::uint8_t*>(mapped.pData) + std::size_t(mapped.RowPitch) * y, row);
        return image;
    }

    // `keep`: an HDR monitor's pixels as they are too.
    QImage readFrame(const wgc::Direct3D11CaptureFrame& frame, const Monitor& m, HdrPixels* keep)
    {
        winrt::com_ptr<ID3D11Texture2D> texture;
        const auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
        D3D11_TEXTURE2D_DESC desc {};
        texture->GetDesc(&desc);
        if (static_cast<int>(desc.Width) != m.rect.width() || static_cast<int>(desc.Height) != m.rect.height())
            return {}; // the monitor changed under its item: BitBlt this time
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.MiscFlags = 0;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        winrt::com_ptr<ID3D11Texture2D> staging;
        winrt::check_hresult(d3d->CreateTexture2D(&desc, nullptr, staging.put()));
        context->CopyResource(staging.get(), texture.get());
        D3D11_MAPPED_SUBRESOURCE mapped {};
        winrt::check_hresult(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        QImage image = readMappedTexture(mapped, desc, m, keep);
        context->Unmap(staging.get(), 0);
        return image;
    }

    // One frame via DXGI Desktop Duplication (IDXGIOutput5::DuplicateOutput1):
    // avoids Windows 11's WGC per-session ~32.5 MB VRAM leak on HDR monitors,
    // captures without the hardware cursor, and returns in ~6-8 ms. Returns a
    // null image whenever duplication is unavailable or unsupported (rotated
    // output, RDP, protected desktop, non-FP16 on an HDR monitor) so grabAll
    // falls back to WGC cleanly.
    QImage grabByDuplication(const Monitor& m, HdrPixels* keep, bool allowSdrFormat, bool* gotFp16 = nullptr)
    {
        winrt::com_ptr<IDXGIAdapter1> adapter;
        winrt::com_ptr<IDXGIOutput> output;
        if (!findOutput(m, adapter, output))
            return {};
        const auto out5 = output.try_as<IDXGIOutput5>();
        if (!out5)
            return {};
        const auto [dev, ctx] = ensureDupDevice(adapter.get());
        if (!dev || !ctx)
            return {};
        constexpr DXGI_FORMAT formats[] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
        winrt::com_ptr<IDXGIOutputDuplication> dup;
        if (FAILED(out5->DuplicateOutput1(dev, 0, 2, formats, dup.put())) || !dup)
            return {};
        DXGI_OUTDUPL_DESC duplDesc {};
        dup->GetDesc(&duplDesc);
        if (duplDesc.Rotation != DXGI_MODE_ROTATION_IDENTITY && duplDesc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED)
            return {}; // let WGC handle rotated outputs

        QElapsedTimer deadline;
        deadline.start();
        for (;;) {
            const qint64 remaining = kDupWaitMs - deadline.elapsed();
            if (remaining <= 0)
                return {};
            DXGI_OUTDUPL_FRAME_INFO info {};
            winrt::com_ptr<IDXGIResource> resource;
            const HRESULT hr = dup->AcquireNextFrame(static_cast<UINT>(remaining), &info, resource.put());
            if (FAILED(hr) || !resource)
                return {};
            const auto releaseFrame = qScopeGuard([&] { dup->ReleaseFrame(); });
            if (info.LastPresentTime.QuadPart == 0)
                continue; // initial empty handshake frame right after DuplicateOutput1
            const auto texture = resource.try_as<ID3D11Texture2D>();
            if (!texture)
                return {};
            D3D11_TEXTURE2D_DESC desc {};
            texture->GetDesc(&desc);
            if (static_cast<int>(desc.Width) != m.rect.width() || static_cast<int>(desc.Height) != m.rect.height())
                return {};
            const bool isFp16 = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
            const bool isBgra8 = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
            if (m.color.hdr && !allowSdrFormat && !isFp16)
                return {}; // HDR monitor must deliver FP16 scRGB; else fall back to WGC
            if (!isFp16 && !isBgra8)
                return {};
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags = 0;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            winrt::com_ptr<ID3D11Texture2D> staging;
            if (FAILED(dev->CreateTexture2D(&desc, nullptr, staging.put())))
                return {};
            ctx->CopyResource(staging.get(), texture.get());
            D3D11_MAPPED_SUBRESOURCE mapped {};
            if (FAILED(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped)))
                return {};
            QImage image = readMappedTexture(mapped, desc, m, isFp16 ? keep : nullptr);
            ctx->Unmap(staging.get(), 0);
            if (gotFp16)
                *gotFp16 = isFp16;
            ctx->Flush();
            return image;
        }
    }

    // Whether the monitors listed are the ones Windows has now: the same
    // handles, places, and HDR color modes. A monitor that went and came back
    // (or had Windows HDR toggled on/off) updates without restarting.
    bool monitorsCurrent() const
    {
        struct Snapshot {
            HMONITOR handle = nullptr;
            QRect rect;
            bool hdr = false;
            double sdrWhiteNits = 80.0;
        };
        std::vector<Snapshot> now;
        ::EnumDisplayMonitors(nullptr, nullptr,
            [](HMONITOR handle, HDC, LPRECT, LPARAM param) -> BOOL {
                MONITORINFOEXW info {};
                info.cbSize = sizeof info;
                if (::GetMonitorInfoW(handle, &info)) {
                    DisplayColorMode color = displayColorMode(info.szDevice);
                    if (!color.hdr && qEnvironmentVariableIsSet("WINSHUN_TEST_HDR_CAPTURE"))
                        color = {true, 80.0};
                    reinterpret_cast<std::vector<Snapshot>*>(param)->push_back({handle, toRect(info.rcMonitor), color.hdr, color.sdrWhiteNits});
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&now));
        return std::ranges::equal(now, monitors, [](const Snapshot& n, const Monitor& m) {
            return n.handle == m.handle && n.rect == m.rect && n.hdr == m.color.hdr
                && std::abs(n.sdrWhiteNits - m.color.sdrWhiteNits) < 0.5;
        });
    }

    void keepCurrent()
    {
        // Lost since the last picture (a driver update, a card reset): found
        // here, not by a picture of an HDR monitor washed out by BitBlt.
        const bool lost = (d3d && d3d->GetDeviceRemovedReason() != S_OK)
            || std::ranges::any_of(dupDevices, [](const DupDevice& d) { return d.d3d && d.d3d->GetDeviceRemovedReason() != S_OK; });
        if (!lost && monitorsCurrent())
            return;
        qInfo().noquote() << "Screen capture:" << (lost ? "the graphics device was lost; made again" : "the monitors changed with no word of it; listed again");
        releaseDevice(); // its items were the old list's
        prepare();
    }

    std::vector<Shot> grabAll(QString* report, bool keepHdr)
    {
        keepCurrent();
        QElapsedTimer clock;
        clock.start();
        std::vector<Shot> shots(monitors.size());
        const bool forceDup = testDxgiDup();
        int viaDxgi = 0;
        bool needWgc = false;
        for (std::size_t i = 0; i < monitors.size(); ++i) {
            const Monitor& m = monitors[i];
            shots[i].monitor = m.handle;
            shots[i].rect = m.rect;
            shots[i].hdr = m.color.hdr;
            if (!forceDup && (!m.color.hdr || m.simulatedHdr)) {
                if (m.color.hdr)
                    needWgc = true;
                continue;
            }
            auto kept = keepHdr && m.color.hdr ? std::make_shared<HdrPixels>() : nullptr;
            bool gotFp16 = false;
            shots[i].image = grabByDuplication(m, kept.get(), forceDup, &gotFp16);
            if (!shots[i].image.isNull()) {
                shots[i].hdr = gotFp16;
                if (kept && !kept->isNull())
                    shots[i].hdrPixels = std::move(kept);
                ++viaDxgi;
            } else if (m.color.hdr) {
                needWgc = true; // DXGI duplication unavailable: fall back to WGC
            }
        }
        if (needWgc && !device)
            ensureDevice();

        std::vector<std::unique_ptr<Pending>> pending(monitors.size());
        std::vector<HANDLE> events;
        for (std::size_t i = 0; i < monitors.size(); ++i) {
            if (!shots[i].image.isNull())
                continue;
            const Monitor& m = monitors[i];
            // Only use WGC for monitors that still need HDR capture (or if WGC
            // is already up for simulated HDR), avoiding WGC's per-session VRAM leak on SDR.
            if (!m.color.hdr || !device || !m.item)
                continue;
            auto p = std::make_unique<Pending>();
            try {
                const auto format = m.color.hdr ? wdx::DirectXPixelFormat::R16G16B16A16Float
                                                : wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized;
                p->pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(device, format, 1, m.item.Size());
                p->session = p->pool.CreateCaptureSession(m.item);
                p->session.IsCursorCaptureEnabled(false); // the overlay shows the real one
                if (borderless)
                    p->session.IsBorderRequired(false);
                p->arrived = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
                Pending* raw = p.get();
                p->token = p->pool.FrameArrived([raw](const wgc::Direct3D11CaptureFramePool& sender, const auto&) {
                    if (raw->taken.exchange(true))
                        return;
                    raw->frame = sender.TryGetNextFrame();
                    ::SetEvent(raw->arrived);
                });
                p->session.StartCapture();
                events.push_back(p->arrived);
                pending[i] = std::move(p);
            } catch (const winrt::hresult_error& e) {
                qWarning().noquote() << u"Screen capture: could not start capturing a monitor (0x%1)"_s.arg(
                    static_cast<quint32>(e.code().value), 8, 16, QChar(u'0'));
                if (p && p->arrived)
                    ::CloseHandle(p->arrived);
            }
        }
        if (!events.empty())
            ::WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), TRUE, kFrameWaitMs);
        const qint64 framesMs = clock.elapsed();
        int viaWgc = 0;
        for (std::size_t i = 0; i < monitors.size(); ++i) {
            if (!shots[i].image.isNull())
                continue;
            Pending* p = pending[i].get();
            if (p) {
                try {
                    if (::WaitForSingleObject(p->arrived, 0) == WAIT_OBJECT_0 && p->frame) {
                        auto kept = keepHdr && monitors[i].color.hdr ? std::make_shared<HdrPixels>() : nullptr;
                        shots[i].image = readFrame(p->frame, monitors[i], kept.get());
                        if (kept && !kept->isNull() && !shots[i].image.isNull())
                            shots[i].hdrPixels = std::move(kept);
                    }
                } catch (const winrt::hresult_error& e) {
                    qWarning().noquote() << u"Screen capture: could not read a frame (0x%1)"_s.arg(
                        static_cast<quint32>(e.code().value), 8, 16, QChar(u'0'));
                }
                try {
                    p->pool.FrameArrived(p->token);
                    // Close session before frame so WGC does not enqueue another frame into the 1-slot pool.
                    p->session.Close();
                    p->session = nullptr;
                    if (p->frame) {
                        p->frame.Close();
                        p->frame = nullptr;
                    }
                    p->pool.Close();
                    p->pool = nullptr;
                } catch (const winrt::hresult_error&) {
                }
                ::CloseHandle(p->arrived);
                pending[i].reset();
            }
            if (!shots[i].image.isNull()) {
                shots[i].wgc = true;
                ++viaWgc;
                continue;
            }
            shots[i].hdr = false;
            shots[i].image = bitblt(shots[i].rect);
        }
        if (viaWgc > 0 && context)
            context->Flush();
        if (report) {
            if (viaDxgi > 0) {
                *report = u"%1 monitor(s), %2 by DXGI, %3 by WGC (frames in %4 ms), the rest by BitBlt, %5 ms in all"_s
                              .arg(monitors.size())
                              .arg(viaDxgi)
                              .arg(viaWgc)
                              .arg(framesMs)
                              .arg(clock.elapsed());
            } else {
                *report = u"%1 monitor(s), %2 by WGC (frames in %3 ms), the rest by BitBlt, %4 ms in all"_s.arg(monitors.size())
                              .arg(viaWgc)
                              .arg(framesMs)
                              .arg(clock.elapsed());
            }
        }
        // Every monitor failing through WGC: the device may be lost (a driver
        // update, a GPU reset). Made again for the next time.
        if (viaWgc == 0 && viaDxgi == 0 && device && hasHdrMonitor()) {
            releaseDevice();
            post([this] { prepare(); });
        }
        return shots;
    }

    // `region` of the frame (`m`'s pixels; `region` in the virtual desktop's)
    // through `staging`, a texture of the region's size.
    QImage readRegion(const wgc::Direct3D11CaptureFrame& frame, const Monitor& m, const QRect& region, ID3D11Texture2D* staging)
    {
        winrt::com_ptr<ID3D11Texture2D> texture;
        const auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
        D3D11_TEXTURE2D_DESC desc {};
        texture->GetDesc(&desc);
        if (static_cast<int>(desc.Width) != m.rect.width() || static_cast<int>(desc.Height) != m.rect.height())
            return {}; // the monitor changed under its item
        const int left = region.x() - m.rect.x();
        const int top = region.y() - m.rect.y();
        const D3D11_BOX box {UINT(left), UINT(top), 0, UINT(left + region.width()), UINT(top + region.height()), 1};
        context->CopySubresourceRegion(staging, 0, 0, 0, 0, texture.get(), 0, &box);
        D3D11_MAPPED_SUBRESOURCE mapped {};
        winrt::check_hresult(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
        QImage image;
        if (m.color.hdr) {
            image = mapScRgbToSdr(static_cast<const std::uint16_t*>(mapped.pData), region.width(), region.height(),
                static_cast<int>(mapped.RowPitch), m.color.sdrWhiteNits);
        } else {
            image = QImage(region.width(), region.height(), QImage::Format_RGB32);
            const std::size_t row = std::size_t(region.width()) * 4;
            for (int y = 0; y < region.height(); ++y)
                std::memcpy(image.scanLine(y), static_cast<const std::uint8_t*>(mapped.pData) + std::size_t(mapped.RowPitch) * std::size_t(y), row);
        }
        context->Unmap(staging, 0);
        return image;
    }

    // A stream's job: runs until it is stopped (or the grabber goes), the
    // other jobs waiting behind it.
    void streamJob(const std::shared_ptr<StreamState>& s)
    {
        // Release an SDR stream's capture engine after all of its frame and
        // session objects. Keeping the worker and monitor geometry is cheap.
        const auto releaseUnusedDevice = qScopeGuard([this] {
            if (!hasHdrMonitor())
                releaseDevice();
        });
        keepCurrent();
        const Monitor* m = nullptr;
        for (const Monitor& candidate : monitors)
            if (candidate.rect.contains(s->region))
                m = &candidate;
        if (!m || s->region.isEmpty() || !ensureDevice() || !m->item) {
            s->started.set_value(false);
            s->finished.set_value();
            return;
        }
        const Monitor monitor = *m; // the list may be made again after the job
        wgc::Direct3D11CaptureFramePool pool {nullptr};
        wgc::GraphicsCaptureSession session {nullptr};
        winrt::event_token token {};
        winrt::com_ptr<ID3D11Texture2D> staging;
        try {
            const bool hdr = monitor.color.hdr;
            D3D11_TEXTURE2D_DESC desc {};
            desc.Width = UINT(s->region.width());
            desc.Height = UINT(s->region.height());
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            winrt::check_hresult(d3d->CreateTexture2D(&desc, nullptr, staging.put()));
            const auto format = hdr ? wdx::DirectXPixelFormat::R16G16B16A16Float : wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized;
            pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(device, format, 2, monitor.item.Size());
            session = pool.CreateCaptureSession(monitor.item);
            session.IsCursorCaptureEnabled(false);
            if (borderless)
                session.IsBorderRequired(false);
            // On WGC's thread; the state lives as long as the handler.
            token = pool.FrameArrived([state = s](const wgc::Direct3D11CaptureFramePool& sender, const auto&) {
                wgc::Direct3D11CaptureFrame frame = sender.TryGetNextFrame();
                if (!frame)
                    return;
                {
                    const std::lock_guard lock(state->mutex);
                    if (state->ended) {
                        frame.Close();
                        return;
                    }
                    if (state->pending)
                        state->pending.Close(); // only the newest is kept
                    state->pending = frame;
                    state->pendingNumber = ++state->given;
                }
                ::SetEvent(state->wake);
            });
            session.StartCapture();
            s->hdr = hdr;
        } catch (const winrt::hresult_error& e) {
            qWarning().noquote() << u"Screen capture: could not stream a region (0x%1)"_s.arg(
                static_cast<quint32>(e.code().value), 8, 16, QChar(u'0'));
            try {
                if (pool)
                    pool.FrameArrived(token);
                if (session)
                    session.Close();
                if (pool)
                    pool.Close();
            } catch (const winrt::hresult_error&) {
            }
            s->started.set_value(false);
            s->finished.set_value();
            return;
        }
        s->started.set_value(true);
        const HANDLE waits[] = {s->stop, quit, s->wake};
        for (;;) {
            const DWORD woke = ::WaitForMultipleObjects(3, waits, FALSE, INFINITE);
            if (woke != WAIT_OBJECT_0 + 2)
                break; // stopped, the grabber going, or failed
            wgc::Direct3D11CaptureFrame frame {nullptr};
            quint64 number = 0;
            {
                const std::lock_guard lock(s->mutex);
                if (!s->wanted || !s->pending || s->pendingNumber <= s->wantedAfter)
                    continue;
                frame = std::exchange(s->pending, nullptr);
                number = s->pendingNumber;
            }
            QImage image;
            try {
                image = readRegion(frame, monitor, s->region, staging.get());
                frame.Close();
            } catch (const winrt::hresult_error& e) {
                qWarning().noquote() << u"Screen capture: could not read a streamed frame (0x%1)"_s.arg(
                    static_cast<quint32>(e.code().value), 8, 16, QChar(u'0'));
            }
            {
                const std::lock_guard lock(s->mutex);
                s->image = std::move(image);
                s->imageNumber = number;
                s->wanted = false;
            }
            s->read.notify_all();
        }
        try {
            pool.FrameArrived(token);
            session.Close();
            pool.Close();
        } catch (const winrt::hresult_error&) {
        }
        {
            const std::lock_guard lock(s->mutex);
            if (s->pending)
                s->pending.Close();
            s->pending = nullptr;
            s->image = QImage();
            s->ended = true;
        }
        // What the frames took goes back now: the driver keeps freed
        // textures for the next ones otherwise (two of the monitor's size).
        staging = nullptr;
        pool = nullptr;
        session = nullptr;
        trimDevice();
        s->read.notify_all();
        s->finished.set_value();
    }
};

Grabber::Grabber()
    : m_worker(std::make_unique<Worker>())
{
}

Grabber::~Grabber() = default;

void Grabber::refresh()
{
    Worker* worker = m_worker.get();
    worker->post([worker] {
        worker->prepare();
    });
}

void Grabber::trim()
{
    Worker* worker = m_worker.get();
    worker->post([worker] {
        worker->trimDevice();
    });
}

bool Grabber::hasHdrDevice() const noexcept
{
    return m_worker->hdrDeviceReady.load(std::memory_order_acquire);
}

bool Grabber::keepsAdapter(ID3D11Device* other) const noexcept
{
    if (!hasHdrDevice())
        return false;
    const std::uint64_t own = m_worker->adapterLuid.load(std::memory_order_acquire);
    return own != 0 && own == adapterLuidOf(other);
}

void Grabber::forgetMonitorsForTest()
{
    Worker* worker = m_worker.get();
    worker->post([worker] {
        std::intptr_t gone = 0x7fff0001; // no monitor's
        for (Worker::Monitor& m : worker->monitors) {
            m.handle = reinterpret_cast<HMONITOR>(gone++);
            m.item = nullptr;
        }
    });
}

std::vector<Grabber::Shot> Grabber::grab(QString* report, bool keepHdr)
{
    std::promise<std::vector<Shot>> promise;
    auto future = promise.get_future();
    Worker* worker = m_worker.get();
    worker->post([worker, &promise, report, keepHdr] { promise.set_value(worker->grabAll(report, keepHdr)); });
    return future.get();
}

std::unique_ptr<Grabber::Stream> Grabber::stream(const QRect& region)
{
    // The way out where WGC cannot, tried where it can (the long screenshot's probe, --bitblt).
    if (qEnvironmentVariableIsSet("WINSHUN_TEST_BITBLT_FRAMES"))
        return nullptr;
    auto state = std::make_shared<StreamState>(region);
    std::future<bool> started = state->started.get_future();
    std::future<void> finished = state->finished.get_future();
    Worker* worker = m_worker.get();
    worker->post([worker, state] { worker->streamJob(state); });
    if (!started.get()) {
        finished.wait();
        return nullptr;
    }
    return std::make_unique<StreamImpl>(std::move(state), std::move(finished));
}

} // namespace ws::capture
