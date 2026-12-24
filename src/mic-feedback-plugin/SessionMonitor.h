// Per-device Windows Core Audio capture session inspector and icon extractor
// for winshun.mic-feedback.
//
// Queries IAudioSessionManager2 on the exact monitored IMMDevice (never
// guessing from the foreground window), excludes this plugin's own PID,
// deduplicates multi-process apps, and distinguishes:
//   - None: no other app has an active capture session on this microphone
//   - Single: one other app has an active capture session with a resolved icon
//   - Multiple: 2+ distinct other apps have active capture sessions
//   - Unknown: 1+ other active sessions exist (or session query failed) but
//              the app/icon could not be reliably identified (e.g. elevated
//              process access denied or icon unavailable)
//
// Having an active Windows audio capture session only means the process opened
// the local microphone device; it NEVER proves the app received or understood
// speech.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

struct IMMDevice;

namespace micfeedback {

enum class ConsumerKind {
    None,
    Single,
    Multiple,
    Unknown,
};

struct IconBitmap {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bgra; // premultiplied 32-bit BGRA

    bool empty() const noexcept
    {
        return width <= 0 || height <= 0 || bgra.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    }
};

struct RawCaptureSession {
    bool active = false;
    bool systemSounds = false;
    DWORD pid = 0;
    std::wstring sessionId;
    std::wstring exePath;
    std::wstring aumid;
    std::wstring displayName;
    bool accessDenied = false;
    bool hasOwnIcon = false;
};

struct ConsumerApp {
    DWORD pid = 0;
    std::wstring key;
    std::wstring displayName;
    std::wstring exePath;
    std::wstring aumid;
    bool accessDenied = false;
    bool hasOwnIcon = false;
    bool isGenericHost = false;
};

struct ConsumerSummary {
    ConsumerKind kind = ConsumerKind::None;
    int totalCount = 0;
    bool queryFailed = false;
    HRESULT queryError = S_OK;
    std::vector<ConsumerApp> apps;
    std::wstring primaryKey;
    IconBitmap primaryIcon;

    bool sameMetadata(const ConsumerSummary& other) const noexcept;
};

// Pure classifier (unit-tested in tst_micfeedback.cpp without Core Audio).
ConsumerSummary classifySessions(const std::vector<RawCaptureSession>& raw, DWORD selfPid, bool queryFailed = false,
    HRESULT queryError = S_OK);

// Extracts a 32-bit premultiplied BGRA icon for a packaged AUMID or Win32 exe
// path at `sizePx` x `sizePx` using Windows Shell (IShellItemImageFactory).
// Returns an empty IconBitmap if the icon cannot be reliably obtained.
IconBitmap extractAppIcon(const std::wstring& aumid, const std::wstring& exePath, bool hasOwnIcon, int sizePx);

// Extracts WinShun's own program logo (embedded IDI_ICON1 in the current
// executable, or fallback exe path such as WinShun.exe) as premultiplied BGRA.
IconBitmap extractSelfAppLogo(int sizePx = 48, const std::wstring& fallbackExePath = {});

// Queries active non-self capture sessions on `device` (must be called on a
// COM-initialized thread). Never guesses from foreground windows.
ConsumerSummary inspectDeviceConsumers(IMMDevice* device, DWORD selfPid, int iconSizePx = 48);

} // namespace micfeedback
