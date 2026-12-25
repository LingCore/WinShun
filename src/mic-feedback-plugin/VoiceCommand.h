// Fast, safe, two-stage Voice Command engine for WinShun (winshun.mic-feedback).
//
// Stage 1 (built-in local intent parser, < 0.2 ms, 0 extra RAM, 100% offline):
//   Recognizes high-frequency Chinese & English spoken commands:
//     - Volume & mute (direct WASAPI endpoint control)
//     - Media playback (play/pause, next, previous)
//     - Windows switches (dark/light theme, hidden files, file extensions,
//       Bluetooth, Wi-Fi, keep-awake, lock screen)
//     - WinShun search, web search, screenshot/OCR/pin, translate
//     - Launch apps/folders (built-ins + Start Menu shortcuts + launcher fallback)
//     - Close apps safely via WinShun's `kill` list (user confirms with Enter)
//     - Export WinShun diagnostics zip (`WinShun-diagnostics.zip`) on bug reports
//     - Open WinShun or Windows settings pages
//
// Stage 2 (optional AI semantic fallback):
//   When Stage 1 does not recognize free-form speech and the user has WinShun's
//   Local models plugin or a Cloud LLM configured, maps speech strictly onto
//   the same whitelisted VoiceIntent actions (never arbitrary shell execution).
#pragma once

#include "CloudAsr.h"
#include "winshun.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace micfeedback {

enum class VoiceIntentKind {
    None,
    VolumeSet,         // intValue: 0..100
    VolumeStep,        // intValue: +delta / -delta
    VolumeMute,        // boolValue: true=mute, false=unmute
    MicMute,           // boolValue: true=mute mic, false=unmute mic
    MediaControl,      // arg: "play_pause" | "next" | "prev"
    ThemeDark,         // boolValue: true=dark, false=light
    HiddenFiles,       // boolValue: true=show, false=hide
    FileExtensions,    // boolValue: true=show, false=hide
    SystemSwitch,      // arg: "bluetooth" | "wlan" | "keep-awake", hasBool, boolValue
    ToggleSetting,     // arg: "Section/Key" or "Section/Key=choice", boolValue: on/off
    TogglePlugin,      // arg: plugin id (e.g. "winshun.gestures"), boolValue: on/off
    LockScreen,        // LockWorkStation()
    ExportDiagnostics, // export WinShun-diagnostics.zip
    OpenSettings,      // arg: WinShun page/option/plugin/"search:<kw>" or "ms-settings:..."
    ShowClipboard,     // open WinShun clipboard history panel
    Screenshot,        // arg: "start" | "ocr" | "last"
    Translate,         // arg: text to translate
    WebSearch,         // arg: query, site: optional target site name/keyword (empty = user's default engine)
    SearchLauncher,    // arg: launcher query text (empty opens launcher), boolValue: true = content scope
    OpenApp,           // arg: app, favorite folder/file, or website name
    CloseApp,          // arg: process/app name -> safe `kill <arg>` in launcher
};

struct VoiceIntent {
    VoiceIntentKind kind = VoiceIntentKind::None;
    std::string arg;
    int intValue = 0;
    bool boolValue = false;
    bool hasBool = false;
    std::string site; // optional target site for WebSearch (empty = default web search engine)
};

struct VoiceCommandOutcome {
    bool ok = false;
    bool isError = false;
    bool handled = false;
    std::string summary; // concise pill banner text (<= 44 chars recommended)
    std::string toast;   // optional longer detail for notification bar
};

struct VoiceHostBridge {
    std::filesystem::path appDir; // WS_APP_DIR (for WinShunSearch.exe fallback on older hosts)
    std::function<winshun::Json(const std::string& toolName, winshun::Json args)> callTool;
};

// Default wake words chosen for zero polyphones and high ASR clarity.
inline constexpr const char* kDefaultWakeWords = "小助手, 嘿助手, Hey WinShun";

// Parses comma / Chinese-comma / newline separated custom wake words.
std::vector<std::string> parseWakeWordList(const std::string& rawList);

// Detects & strips configured wake-word prefixes from dictation transcripts.
// Also accepts natural greeting prefixes ("嘿"/"嗨"/"喂"/"Hey ") before any
// configured wake word. Returns true only if a non-empty command remains.
bool stripWakeWord(const std::string& utf8Text, std::string& outCommand,
    const std::string& wakeWordsCsv = kDefaultWakeWords);

// Parses Arabic or spoken Chinese percentage numerals ("50%", "五十", "百分之八十",
// "一半", "最大") into [0, 100].
std::optional<int> parseSpokenPercent(const std::string& utf8Text);

// Stage 1: Deterministic sub-millisecond local intent parser (zero network, zero RAM).
VoiceIntent parseLocalVoiceCommand(const std::string& utf8Text,
    const std::string& wakeWordsCsv = kDefaultWakeWords);

// Parses strict whitelisted JSON returned by Stage 2 LLM intent router.
VoiceIntent parseAiVoiceCommandJson(const std::string& rawJsonText);

// Stage 2: Optional LLM semantic intent router using the configured local/cloud LLM.
VoiceIntent resolveVoiceCommandWithLlm(const std::string& utf8Text, const PolishRequest& llmConfig,
    const std::atomic_bool& cancel, bool chinese);

struct DefaultBrowserInfo {
    std::wstring executable;
    std::string displayName;
};

// Resolves the user's Windows default browser via the https/http protocol association.
DefaultBrowserInfo resolveWindowsDefaultBrowser();

// Executes a validated VoiceIntent safely via Windows APIs and/or WinShun host tools.
VoiceCommandOutcome executeVoiceCommand(const VoiceIntent& intent, const VoiceHostBridge& host, bool chinese);

} // namespace micfeedback
