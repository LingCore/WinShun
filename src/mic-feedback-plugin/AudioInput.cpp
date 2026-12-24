#include "AudioInput.h"

#include "Fbank.h"

#include <audioclient.h>
#include <endpointvolume.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <utility>

namespace micfeedback {

namespace {

// PKEY_Device_FriendlyName without initguid.h.
constexpr PROPERTYKEY kFriendlyName {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

constexpr DWORD kPollMs = 14;
constexpr DWORD kRetryMs = 1500;
constexpr ULONGLONG kMutePollMs = 180;
constexpr ULONGLONG kSessionPollMs = 400;
constexpr REFERENCE_TIME kBufferDuration100Ns = 1000000; // 100 ms shared buffer
constexpr std::size_t kMaxRecordSamples16k = 120u * static_cast<std::size_t>(kAsrSampleRate); // 2 min safety cap
constexpr std::size_t kPreRollSamples16k = static_cast<std::size_t>(kAsrSampleRate) / 4u; // 250 ms ring buffer

template <class T>
void releaseCom(T*& p) noexcept
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

ERole winRole(DeviceRole role) noexcept
{
    return role == DeviceRole::Communications ? eCommunications : eConsole;
}

std::wstring idOf(IMMDevice* device)
{
    if (!device)
        return {};
    LPWSTR raw = nullptr;
    if (FAILED(device->GetId(&raw)) || !raw)
        return {};
    std::wstring id(raw);
    ::CoTaskMemFree(raw);
    return id;
}

std::wstring friendlyNameOf(IMMDevice* device)
{
    if (!device)
        return {};
    IPropertyStore* store = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &store)) || !store)
        return {};
    PROPVARIANT value;
    ::PropVariantInit(&value);
    std::wstring name;
    if (SUCCEEDED(store->GetValue(kFriendlyName, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
        name.assign(value.pwszVal);
    ::PropVariantClear(&value);
    store->Release();
    return name;
}

enum class CaptureFormat {
    Pcm16,
    Float32,
};

bool formatSupported(const WAVEFORMATEX* fmt, CaptureFormat& outKind, std::uint16_t& outChannels, std::uint32_t& outRate) noexcept
{
    if (!fmt || fmt->nChannels == 0 || fmt->nSamplesPerSec == 0)
        return false;
    outChannels = fmt->nChannels;
    outRate = fmt->nSamplesPerSec;
    if (fmt->wFormatTag == WAVE_FORMAT_PCM && fmt->wBitsPerSample == 16) {
        outKind = CaptureFormat::Pcm16;
        return true;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && fmt->wBitsPerSample == 32) {
        outKind = CaptureFormat::Float32;
        return true;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        if (::IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) && fmt->wBitsPerSample == 32) {
            outKind = CaptureFormat::Float32;
            return true;
        }
        if (::IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) && fmt->wBitsPerSample == 16) {
            outKind = CaptureFormat::Pcm16;
            return true;
        }
    }
    return false;
}

// Watches default capture device changes, plug/unplug, and renames.
// Never calls into Core Audio from these callbacks: only flags a rebind and
// wakes the capture thread.
class DeviceNotification final : public IMMNotificationClient {
public:
    DeviceNotification(std::atomic<bool>& rebind, HANDLE wakeEvent) noexcept
        : m_rebind(rebind)
        , m_wake(wakeEvent)
    {
    }

    ULONG STDMETHODCALLTYPE AddRef() noexcept override
    {
        return static_cast<ULONG>(m_refs.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() noexcept override
    {
        const long next = m_refs.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0)
            delete this;
        return static_cast<ULONG>(next);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) noexcept override
    {
        if (!ppv)
            return E_POINTER;
        if (::IsEqualIID(riid, __uuidof(IUnknown)) || ::IsEqualIID(riid, __uuidof(IMMNotificationClient))) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole, LPCWSTR) noexcept override
    {
        if (flow == eCapture)
            signal();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) noexcept override
    {
        signal();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) noexcept override
    {
        signal();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) noexcept override
    {
        signal();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) noexcept override
    {
        if (key.fmtid == kFriendlyName.fmtid && key.pid == kFriendlyName.pid)
            signal();
        return S_OK;
    }

private:
    void signal() noexcept
    {
        m_rebind.store(true, std::memory_order_release);
        if (m_wake)
            ::SetEvent(m_wake);
    }

    std::atomic<long> m_refs {1};
    std::atomic<bool>& m_rebind;
    HANDLE m_wake = nullptr;
};

AudioStatus statusFromHr(HRESULT hr) noexcept
{
    if (hr == E_NOTFOUND)
        return AudioStatus::NoDevice;
    if (hr == E_ACCESSDENIED)
        return AudioStatus::AccessDenied;
    if (hr == AUDCLNT_E_DEVICE_IN_USE || hr == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED)
        return AudioStatus::InUse;
    return AudioStatus::Error;
}

} // namespace

class AudioInput::Impl {
public:
    Impl(LevelCallback onLevel, StateCallback onState, ConsumerCallback onConsumer)
        : m_onLevel(std::move(onLevel))
        , m_onState(std::move(onState))
        , m_onConsumer(std::move(onConsumer))
        , m_selfPid(::GetCurrentProcessId())
    {
        m_wake = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_thread = std::thread([this] { run(); });
    }

    ~Impl()
    {
        m_stop.store(true, std::memory_order_release);
        if (m_wake)
            ::SetEvent(m_wake);
        if (m_thread.joinable())
            m_thread.join();
        if (m_wake) {
            ::CloseHandle(m_wake);
            m_wake = nullptr;
        }
    }

    void setPaused(bool paused)
    {
        const bool prev = m_paused.exchange(paused, std::memory_order_acq_rel);
        if (prev != paused && m_wake)
            ::SetEvent(m_wake);
    }

    bool paused() const noexcept { return m_paused.load(std::memory_order_acquire); }

    void setStandbyWhenIdle(bool standby)
    {
        const bool prev = m_standbyWhenIdle.exchange(standby, std::memory_order_acq_rel);
        if (prev != standby && m_wake)
            ::SetEvent(m_wake);
    }

    void setPreRollEnabled(bool enabled)
    {
        m_preRollEnabled.store(enabled, std::memory_order_release);
        if (!enabled) {
            const std::lock_guard lock(m_recMutex);
            m_preRoll.clear();
            m_preRoll.shrink_to_fit();
            m_preRollWrite = 0;
            m_preRollFilled = 0;
        }
    }

    void setRole(DeviceRole role)
    {
        const DeviceRole prev = m_role.exchange(role, std::memory_order_acq_rel);
        if (prev != role) {
            m_rebind.store(true, std::memory_order_release);
            if (m_wake)
                ::SetEvent(m_wake);
        }
    }

    void setDeviceId(const std::wstring& deviceId)
    {
        bool changed = false;
        {
            const std::lock_guard lock(m_targetMutex);
            if (m_targetDeviceId != deviceId) {
                m_targetDeviceId = deviceId;
                changed = true;
            }
        }
        if (changed) {
            m_rebind.store(true, std::memory_order_release);
            if (m_wake)
                ::SetEvent(m_wake);
        }
    }

    void startRecording()
    {
        {
            const std::lock_guard lock(m_recMutex);
            m_recBuffer.clear();
            m_recBuffer.reserve(static_cast<std::size_t>(kAsrSampleRate) * 8u);
            // Prepend up to 250 ms of ring pre-roll (only populated in Both mode)
            // so the very first syllable spoken while pressing the key is intact.
            if (m_preRollEnabled.load(std::memory_order_acquire) && m_preRollFilled > 0 && !m_preRoll.empty()) {
                const std::size_t cap = m_preRoll.size();
                const std::size_t start = (m_preRollWrite + cap - m_preRollFilled) % cap;
                const std::size_t firstPart = std::min(m_preRollFilled, cap - start);
                m_recBuffer.insert(m_recBuffer.end(), m_preRoll.begin() + static_cast<std::ptrdiff_t>(start),
                    m_preRoll.begin() + static_cast<std::ptrdiff_t>(start + firstPart));
                if (m_preRollFilled > firstPart) {
                    m_recBuffer.insert(m_recBuffer.end(), m_preRoll.begin(),
                        m_preRoll.begin() + static_cast<std::ptrdiff_t>(m_preRollFilled - firstPart));
                }
                m_preRollFilled = 0;
                m_preRollWrite = 0;
            }
            m_recStartMs = ::GetTickCount64();
        }
        m_recording.store(true, std::memory_order_release);
        if (m_wake)
            ::SetEvent(m_wake);
    }

    RecordedAudio stopRecording()
    {
        m_recording.store(false, std::memory_order_release);
        RecordedAudio out;
        {
            const std::lock_guard lock(m_recMutex);
            out.pcm16k = std::move(m_recBuffer);
            m_recBuffer.clear();
            m_recBuffer.shrink_to_fit();
            const ULONGLONG now = ::GetTickCount64();
            out.durationMs = m_recStartMs != 0 && now >= m_recStartMs ? static_cast<int>(now - m_recStartMs) : 0;
            m_recStartMs = 0;
        }
        if (m_wake)
            ::SetEvent(m_wake);
        return out;
    }

    void cancelRecording()
    {
        m_recording.store(false, std::memory_order_release);
        {
            const std::lock_guard lock(m_recMutex);
            m_recBuffer.clear();
            m_recBuffer.shrink_to_fit();
            m_recStartMs = 0;
        }
        if (m_wake)
            ::SetEvent(m_wake);
    }

    bool isRecording() const noexcept { return m_recording.load(std::memory_order_acquire); }

    std::vector<CaptureDevice> listDevices() const
    {
        std::vector<CaptureDevice> result;
        const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInit = SUCCEEDED(comHr);

        IMMDeviceEnumerator* enumerator = nullptr;
        if (SUCCEEDED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))
            && enumerator) {
            std::wstring defaultConsoleId;
            std::wstring defaultCommsId;
            IMMDevice* def = nullptr;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &def)) && def) {
                defaultConsoleId = idOf(def);
                def->Release();
            }
            def = nullptr;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, &def)) && def) {
                defaultCommsId = idOf(def);
                def->Release();
            }

            IMMDeviceCollection* collection = nullptr;
            if (SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection)) && collection) {
                UINT count = 0;
                if (SUCCEEDED(collection->GetCount(&count))) {
                    result.reserve(count);
                    for (UINT i = 0; i < count; ++i) {
                        IMMDevice* dev = nullptr;
                        if (SUCCEEDED(collection->Item(i, &dev)) && dev) {
                            CaptureDevice entry;
                            entry.id = idOf(dev);
                            entry.name = friendlyNameOf(dev);
                            entry.isDefaultConsole = !entry.id.empty() && entry.id == defaultConsoleId;
                            entry.isDefaultComms = !entry.id.empty() && entry.id == defaultCommsId;
                            if (!entry.id.empty())
                                result.push_back(std::move(entry));
                            dev->Release();
                        }
                    }
                }
                collection->Release();
            }
            enumerator->Release();
        }
        if (comInit)
            ::CoUninitialize();
        return result;
    }

    AudioStateInfo state() const
    {
        const std::lock_guard lock(m_stateMutex);
        return m_state;
    }

    ConsumerSummary consumers() const
    {
        const std::lock_guard lock(m_consumerMutex);
        return m_consumers;
    }

private:
    void publishConsumers(ConsumerSummary next)
    {
        bool changed = false;
        {
            const std::lock_guard lock(m_consumerMutex);
            if (!m_consumers.sameMetadata(next) || m_consumers.primaryIcon.empty() != next.primaryIcon.empty()) {
                m_consumers = next;
                changed = true;
            }
        }
        if (changed && m_onConsumer)
            m_onConsumer(next);
    }

    void publishState(AudioStatus status, std::wstring deviceId, std::wstring deviceName, HRESULT hr = S_OK)
    {
        AudioStateInfo next {status, std::move(deviceId), std::move(deviceName), hr};
        bool changed = false;
        {
            const std::lock_guard lock(m_stateMutex);
            if (m_state.status != next.status || m_state.deviceId != next.deviceId || m_state.deviceName != next.deviceName
                || m_state.errorCode != next.errorCode) {
                m_state = next;
                changed = true;
            }
        }
        if (changed && m_onState)
            m_onState(next);
    }

    struct Stream {
        IMMDevice* device = nullptr;
        IAudioClient* client = nullptr;
        IAudioCaptureClient* capture = nullptr;
        IAudioEndpointVolume* volume = nullptr;
        std::wstring deviceId;
        std::wstring deviceName;
        CaptureFormat format = CaptureFormat::Pcm16;
        std::uint16_t channels = 1;
        std::uint32_t sampleRate = 48000;
        bool muted = false;
        ULONGLONG lastMuteCheck = 0;
        ULONGLONG lastSessionCheck = 0;

        void close() noexcept
        {
            if (client)
                client->Stop();
            releaseCom(volume);
            releaseCom(capture);
            releaseCom(client);
            releaseCom(device);
            deviceId.clear();
            deviceName.clear();
            muted = false;
            lastMuteCheck = 0;
            lastSessionCheck = 0;
        }
    };

    bool openStream(IMMDeviceEnumerator* enumerator, DeviceRole role, const std::wstring& pinnedId, Stream& stream, AudioStateInfo& failure)
    {
        stream.close();
        IMMDevice* device = nullptr;
        HRESULT hr = S_OK;
        if (!pinnedId.empty()) {
            hr = enumerator->GetDevice(pinnedId.c_str(), &device);
            if (SUCCEEDED(hr) && device) {
                DWORD devState = 0;
                if (FAILED(device->GetState(&devState)) || devState != DEVICE_STATE_ACTIVE) {
                    const std::wstring name = friendlyNameOf(device);
                    device->Release();
                    failure = {AudioStatus::SelectedMissing, pinnedId, name, E_NOTFOUND};
                    return false;
                }
            } else {
                failure = {AudioStatus::SelectedMissing, pinnedId, {}, hr};
                return false;
            }
        } else {
            hr = enumerator->GetDefaultAudioEndpoint(eCapture, winRole(role), &device);
            if (FAILED(hr) || !device) {
                failure = {statusFromHr(hr), {}, {}, hr};
                return false;
            }
        }
        stream.deviceId = idOf(device);
        stream.deviceName = friendlyNameOf(device);

        // Endpoint volume is optional: muted state is helpful, never fatal if absent.
        IAudioEndpointVolume* vol = nullptr;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&vol)))) {
            stream.volume = vol;
            BOOL mute = FALSE;
            if (SUCCEEDED(vol->GetMute(&mute)))
                stream.muted = mute != FALSE;
            stream.lastMuteCheck = ::GetTickCount64();
        }

        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&stream.client));
        if (FAILED(hr) || !stream.client) {
            device->Release();
            failure = {statusFromHr(hr), stream.deviceId, stream.deviceName, hr};
            stream.close();
            return false;
        }
        stream.device = device;

        // Always AUDCLNT_SHAREMODE_SHARED: never preempts or blocks other apps.
        WAVEFORMATEX pcm {};
        pcm.wFormatTag = WAVE_FORMAT_PCM;
        pcm.nChannels = 1;
        pcm.nSamplesPerSec = 48000;
        pcm.wBitsPerSample = 16;
        pcm.nBlockAlign = 2;
        pcm.nAvgBytesPerSec = 48000 * 2;
        const DWORD autoFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        hr = stream.client->Initialize(AUDCLNT_SHAREMODE_SHARED, autoFlags, kBufferDuration100Ns, 0, &pcm, nullptr);
        if (SUCCEEDED(hr)) {
            stream.format = CaptureFormat::Pcm16;
            stream.channels = 1;
            stream.sampleRate = 48000;
        } else {
            WAVEFORMATEX* mix = nullptr;
            const HRESULT mixHr = stream.client->GetMixFormat(&mix);
            CaptureFormat kind = CaptureFormat::Float32;
            std::uint16_t ch = 1;
            std::uint32_t rate = 48000;
            if (SUCCEEDED(mixHr) && mix && formatSupported(mix, kind, ch, rate)) {
                hr = stream.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kBufferDuration100Ns, 0, mix, nullptr);
                if (SUCCEEDED(hr)) {
                    stream.format = kind;
                    stream.channels = ch;
                    stream.sampleRate = rate;
                }
            }
            if (mix)
                ::CoTaskMemFree(mix);
        }
        if (FAILED(hr)) {
            failure = {statusFromHr(hr), stream.deviceId, stream.deviceName, hr};
            stream.close();
            return false;
        }

        hr = stream.client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&stream.capture));
        if (FAILED(hr) || !stream.capture) {
            failure = {statusFromHr(hr), stream.deviceId, stream.deviceName, hr};
            stream.close();
            return false;
        }

        hr = stream.client->Start();
        if (FAILED(hr)) {
            failure = {statusFromHr(hr), stream.deviceId, stream.deviceName, hr};
            stream.close();
            return false;
        }
        return true;
    }

    bool drainPackets(Stream& stream, HRESULT& outError)
    {
        UINT32 packetFrames = 0;
        HRESULT hr = stream.capture->GetNextPacketSize(&packetFrames);
        if (FAILED(hr)) {
            outError = hr;
            return false;
        }
        const ULONGLONG now = ::GetTickCount64();
        if (stream.device && (stream.lastSessionCheck == 0 || (now - stream.lastSessionCheck) >= kSessionPollMs)) {
            stream.lastSessionCheck = now;
            publishConsumers(inspectDeviceConsumers(stream.device, m_selfPid));
        }
        if (stream.volume && (now - stream.lastMuteCheck) >= kMutePollMs) {
            BOOL mute = FALSE;
            if (SUCCEEDED(stream.volume->GetMute(&mute)))
                stream.muted = mute != FALSE;
            stream.lastMuteCheck = now;
        }
        if (stream.muted) {
            while (packetFrames > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = stream.capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr)) {
                    outError = hr;
                    return false;
                }
                stream.capture->ReleaseBuffer(frames);
                hr = stream.capture->GetNextPacketSize(&packetFrames);
                if (FAILED(hr)) {
                    outError = hr;
                    return false;
                }
            }
            publishState(AudioStatus::Muted, stream.deviceId, stream.deviceName);
            return true;
        }

        publishState(AudioStatus::Active, stream.deviceId, stream.deviceName);
        const bool rec = m_recording.load(std::memory_order_acquire);
        const bool preRoll = !rec && m_preRollEnabled.load(std::memory_order_acquire);
        while (packetFrames > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            hr = stream.capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) {
                outError = hr;
                return false;
            }
            SampleStats stats {};
            const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || !data || frames == 0;
            if (!silent) {
                const std::size_t sampleCount = static_cast<std::size_t>(frames) * stream.channels;
                if (stream.format == CaptureFormat::Pcm16)
                    stats = measurePcm16(reinterpret_cast<const std::int16_t*>(data), sampleCount);
                else
                    stats = measureFloat32(reinterpret_cast<const float*>(data), sampleCount);
            }

            // Buffer 16 kHz audio only during explicit dictation OR tiny 250 ms pre-roll
            // (never populated in pure Detect mode).
            if ((rec || preRoll) && frames > 0) {
                m_scratch16k.clear();
                if (silent) {
                    const std::size_t silentOut = static_cast<std::size_t>((static_cast<std::uint64_t>(frames) * kAsrSampleRate)
                        / std::max<std::uint32_t>(stream.sampleRate, 1));
                    m_scratch16k.assign(std::min<std::size_t>(silentOut, kPreRollSamples16k), 0.f);
                } else if (stream.format == CaptureFormat::Pcm16) {
                    resampleTo16kMonoPcm16(reinterpret_cast<const std::int16_t*>(data), frames, stream.channels, stream.sampleRate, m_scratch16k);
                } else {
                    resampleTo16kMonoFloat32(reinterpret_cast<const float*>(data), frames, stream.channels, stream.sampleRate, m_scratch16k);
                }

                const std::lock_guard lock(m_recMutex);
                if (rec) {
                    if (m_recBuffer.size() < kMaxRecordSamples16k && !m_scratch16k.empty()) {
                        const std::size_t take = std::min(m_scratch16k.size(), kMaxRecordSamples16k - m_recBuffer.size());
                        m_recBuffer.insert(m_recBuffer.end(), m_scratch16k.begin(),
                            m_scratch16k.begin() + static_cast<std::ptrdiff_t>(take));
                    }
                } else if (m_preRollEnabled.load(std::memory_order_acquire) && !m_scratch16k.empty()) {
                    if (m_preRoll.size() != kPreRollSamples16k) {
                        m_preRoll.assign(kPreRollSamples16k, 0.f);
                        m_preRollWrite = 0;
                        m_preRollFilled = 0;
                    }
                    for (float s : m_scratch16k) {
                        m_preRoll[m_preRollWrite] = s;
                        m_preRollWrite = (m_preRollWrite + 1u) % kPreRollSamples16k;
                        if (m_preRollFilled < kPreRollSamples16k)
                            ++m_preRollFilled;
                    }
                }
            }

            stream.capture->ReleaseBuffer(frames);
            if (m_onLevel)
                m_onLevel(stats, ::GetTickCount64());

            hr = stream.capture->GetNextPacketSize(&packetFrames);
            if (FAILED(hr)) {
                outError = hr;
                return false;
            }
        }
        return true;
    }

    void run()
    {
        try {
            const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool comInit = SUCCEEDED(comHr);

            IMMDeviceEnumerator* enumerator = nullptr;
            DeviceNotification* notify = nullptr;
            const HRESULT enumHr = ::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
            if (SUCCEEDED(enumHr) && enumerator) {
                notify = new DeviceNotification(m_rebind, m_wake);
                if (FAILED(enumerator->RegisterEndpointNotificationCallback(notify))) {
                    notify->Release();
                    notify = nullptr;
                }
            } else {
                publishState(AudioStatus::Error, {}, {}, enumHr);
            }

            Stream stream;
            while (!m_stop.load(std::memory_order_acquire)) {
                const bool recordingNow = m_recording.load(std::memory_order_acquire);
                if (m_paused.load(std::memory_order_acquire) && !recordingNow) {
                    stream.close();
                    publishConsumers({});
                    publishState(AudioStatus::Paused, {}, {});
                    ::WaitForSingleObject(m_wake, 250);
                    continue;
                }
                if (m_standbyWhenIdle.load(std::memory_order_acquire) && !recordingNow) {
                    stream.close();
                    publishConsumers({});
                    publishState(AudioStatus::Standby, {}, {});
                    ::WaitForSingleObject(m_wake, 250);
                    continue;
                }
                if (!enumerator) {
                    ::WaitForSingleObject(m_wake, kRetryMs);
                    continue;
                }
                if (!stream.client || m_rebind.exchange(false, std::memory_order_acq_rel)) {
                    std::wstring pinned;
                    {
                        const std::lock_guard lock(m_targetMutex);
                        pinned = m_targetDeviceId;
                    }
                    AudioStateInfo failure {};
                    if (openStream(enumerator, m_role.load(std::memory_order_acquire), pinned, stream, failure)) {
                        publishConsumers(inspectDeviceConsumers(stream.device, m_selfPid));
                        stream.lastSessionCheck = ::GetTickCount64();
                        publishState(stream.muted ? AudioStatus::Muted : AudioStatus::Active, stream.deviceId, stream.deviceName);
                    } else {
                        publishConsumers({});
                        publishState(failure.status, failure.deviceId, failure.deviceName, failure.errorCode);
                        ::WaitForSingleObject(m_wake, kRetryMs);
                        continue;
                    }
                }

                HRESULT err = S_OK;
                if (!drainPackets(stream, err)) {
                    stream.close();
                    if (err == AUDCLNT_E_DEVICE_INVALIDATED) {
                        m_rebind.store(true, std::memory_order_release);
                        ::WaitForSingleObject(m_wake, 120);
                    } else {
                        publishState(statusFromHr(err), {}, {}, err);
                        ::WaitForSingleObject(m_wake, kRetryMs);
                    }
                    continue;
                }
                ::WaitForSingleObject(m_wake, kPollMs);
            }

            stream.close();
            if (enumerator && notify)
                enumerator->UnregisterEndpointNotificationCallback(notify);
            releaseCom(notify);
            releaseCom(enumerator);
            if (comInit)
                ::CoUninitialize();
        } catch (...) {
        }
    }

    LevelCallback m_onLevel;
    StateCallback m_onState;
    ConsumerCallback m_onConsumer;
    DWORD m_selfPid = 0;
    std::atomic<bool> m_stop {false};
    std::atomic<bool> m_paused {false};
    std::atomic<bool> m_standbyWhenIdle {false};
    std::atomic<bool> m_preRollEnabled {false};
    std::atomic<bool> m_recording {false};
    std::atomic<bool> m_rebind {true};
    std::atomic<DeviceRole> m_role {DeviceRole::Console};
    HANDLE m_wake = nullptr;
    std::thread m_thread;
    mutable std::mutex m_targetMutex;
    std::wstring m_targetDeviceId;
    mutable std::mutex m_stateMutex;
    AudioStateInfo m_state {};
    mutable std::mutex m_consumerMutex;
    ConsumerSummary m_consumers {};
    std::mutex m_recMutex;
    std::vector<float> m_recBuffer;
    std::vector<float> m_preRoll;
    std::vector<float> m_scratch16k;
    std::size_t m_preRollWrite = 0;
    std::size_t m_preRollFilled = 0;
    ULONGLONG m_recStartMs = 0;
};

AudioInput::AudioInput(LevelCallback onLevel, StateCallback onState, ConsumerCallback onConsumer)
    : m_impl(std::make_unique<Impl>(std::move(onLevel), std::move(onState), std::move(onConsumer)))
{
}

AudioInput::~AudioInput() = default;

void AudioInput::setPaused(bool paused) { m_impl->setPaused(paused); }
bool AudioInput::paused() const noexcept { return m_impl->paused(); }
void AudioInput::setStandbyWhenIdle(bool standby) { m_impl->setStandbyWhenIdle(standby); }
void AudioInput::setPreRollEnabled(bool enabled) { m_impl->setPreRollEnabled(enabled); }
void AudioInput::setRole(DeviceRole role) { m_impl->setRole(role); }
void AudioInput::setDeviceId(const std::wstring& deviceId) { m_impl->setDeviceId(deviceId); }
void AudioInput::startRecording() { m_impl->startRecording(); }
RecordedAudio AudioInput::stopRecording() { return m_impl->stopRecording(); }
void AudioInput::cancelRecording() { m_impl->cancelRecording(); }
bool AudioInput::isRecording() const noexcept { return m_impl->isRecording(); }
std::vector<CaptureDevice> AudioInput::listDevices() const { return m_impl->listDevices(); }
AudioStateInfo AudioInput::state() const { return m_impl->state(); }
ConsumerSummary AudioInput::consumers() const { return m_impl->consumers(); }

} // namespace micfeedback
