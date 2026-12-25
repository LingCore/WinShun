// Deterministic transcript post-processing:
// - SenseVoice rich-tag stripping (<|zh|><|NEUTRAL|>...)
// - Personal hotword & replacement dictionary ("错词 = 正确词", "old -> new", or bare hotword)
// - Optional smart CJK/Latin spacing and trailing period removal
// - Prompt & hotword list generation for cloud ASR and AI polish
#pragma once

#include "Meter.h"

#include <string>
#include <utility>
#include <vector>

namespace micfeedback {

struct HotwordSlot {
    char32_t codepoint = 0;
    bool isHan = false;
    std::string pinnedPinyin; // non-empty when user wrote e.g. "解(xie)老师"
};

struct HomophoneHotword {
    std::string canonical;         // clean target text (without "(xie)")
    std::vector<HotwordSlot> chars;
    std::size_t hanCount = 0;
};

struct TermDictionary {
    std::vector<std::pair<std::string, std::string>> replacements; // UTF-8 (from, to)
    std::vector<std::string> hotwords;                             // UTF-8 glossary terms (clean)
    std::vector<HomophoneHotword> homophones;                      // >=2 Han chars for offline polyphonic/homophone correction
};

// Parses the user's multiline "customTerms" setting:
//   - Blank lines and `#` comments are ignored.
//   - `from = to`, `from ＝ to`, or `from -> to` defines a replacement rule
//     (and also registers `to` as a hotword).
//   - A plain word/phrase line registers a hotword for ASR prompts & AI polish.
TermDictionary parseTermDictionary(const std::string& raw);

// Removes SenseVoice rich metadata tags such as <|zh|>, <|NEUTRAL|>, <|Speech|>,
// <|withitn|> and normalizes surrounding whitespace.
std::string stripSenseVoiceTags(const std::string& text);

// Applies local deterministic cleanup: tag stripping, dictionary replacements
// (longer keys first; ASCII segments matched case-insensitively; ASCII-only
// keys require word boundaries; mixed CJK/Latin rules tolerate optional spaces
// at CJK-Latin boundaries), optional CJK-Latin spacing, and optional trailing
// period removal.
std::string applyLocalPostProcess(const std::string& raw, const TermDictionary& dict,
    bool smartSpacing, bool stripTrailingPeriod);

// Builds a concise ASR prompt hint from the user's hotwords (for Whisper / OpenAI / Groq).
std::string buildAsrPrompt(const TermDictionary& dict, std::size_t maxBytes = 400);

// Foreground app category for zero-config app-aware dictation formatting.
enum class TargetAppKind {
    General,
    ChatOrSearch, // WeChat, QQ, Feishu, DingTalk, Slack, WinShun search -> strip trailing period
    CodeOrTerm,   // VS Code, Cursor, JetBrains, Terminal -> preserve technical identifiers
};

// Pure classifier from executable base name (e.g. "WeChat.exe" or "Code.exe").
TargetAppKind classifyTargetApp(const std::string& exeFileName) noexcept;

// Builds the system prompt for optional AI polish (localmodel or cloud LLM).
std::string buildPolishSystemPrompt(PolishStyle style, const std::string& customInstruction,
    const TermDictionary& dict, bool chinese, TargetAppKind appKind = TargetAppKind::General);

// Truncates a UTF-8 string cleanly on codepoint boundaries for compact UI preview.
std::string previewExcerpt(const std::string& utf8, std::size_t maxCodepoints = 26);

} // namespace micfeedback
