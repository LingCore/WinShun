#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace winfind {

// Supported UI languages matching WinShun's own locale set (zh | en | ru).
enum class Lang : std::uint8_t {
    Zh = 0,
    En,
    Ru,
};

Lang langFromLocale(std::string_view locale) noexcept;

// Kind of interactive control discovered in a target window or list.
enum class Kind : std::uint8_t {
    ListItem = 0,
    TreeItem,
    Tab,
    Button,
    CheckBox,
    MenuItem,
    Link,
    ComboBox,
    Input, // Edit / search text field (focus jump)
    Other,
};

// Which mode the popup is currently showing.
enum class Mode : std::uint8_t {
    Control, // focused list or tree control alone (list typing)
    Window,  // interactive elements across the whole active window
};

// Filter category pill in Window mode (or @prefix in the query).
enum class Filter : std::uint8_t {
    All = 0,
    List,   // ListItem, TreeItem
    Tab,    // Tab
    Button, // Button, Link, MenuItem, ComboBox
    Toggle, // CheckBox (checkboxes, switches, radio buttons)
    Input,  // Input (Edit fields)
};

// Semantic action to perform when confirming a result row.
enum class Action : std::uint8_t {
    SelectAndClose, // select + scroll into view, return focus without pressing Enter on dialog
    ActivateItem,   // select + invoke / expand / double-click
    Invoke,         // invoke button, link, or menu item
    Toggle,         // toggle checkbox / switch / radio button
    SelectTab,      // switch to tab item
    FocusControl,   // focus (and expand combobox) input or other control
};

struct Target {
    std::size_t id = 0;
    Kind kind = Kind::Other;
    std::wstring name;     // primary display label
    std::wstring detail;   // sub-columns or container breadcrumb
    std::wstring shortcut; // access key (e.g. "Alt+S") if exposed by UIA
    RECT bounds {};        // screen pixels at scan time
    int listIndex = -1;    // native index for ListBox / ListView
    bool selected = false;
    bool checked = false;
    bool hasToggle = false;
    bool offscreen = false;
    bool enabled = true;
};

// Highlight span in UTF-16 code units of the original display text.
struct Span {
    std::size_t start = 0;
    std::size_t length = 0;
    bool operator==(const Span&) const = default;
};

struct Match {
    std::size_t targetIndex = 0;
    int score = 0;
    std::vector<Span> nameSpans;
    std::vector<Span> detailSpans;
};

struct ParsedQuery {
    Filter filter = Filter::All;
    bool explicitFilter = false;
    std::vector<std::wstring> terms;
};

// Unicode case + diacritic fold with per-character original UTF-16 offset map:
// - Uses Win32 LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE) so Cyrillic,
//   Greek, and Latin Extended lowercase accurately regardless of C runtime locale.
// - Folds Russian 'ё' -> 'е' while preserving distinct Cyrillic 'й'.
// - Folds Latin diacritics ('é'->'e', 'ü'->'u', 'ñ'->'n', 'ł'->'l', 'ß'->'ss', etc.).
struct FoldedText {
    std::wstring text;
    std::vector<std::size_t> origStart;
    std::vector<std::size_t> origLen;
};

FoldedText foldUnicode(std::wstring_view raw);

// Parse query text into optional category filter (@tab/@btn/@list/@toggle/@input or
// Chinese/Russian equivalents) and whitespace-separated search terms.
ParsedQuery parseQuery(std::wstring_view raw);

// Whether a control kind belongs to a filter category.
bool matchesFilter(Kind kind, Filter filter) noexcept;

// Decide the safe semantic action for a row.
Action actionFor(Kind kind, bool secondary) noexcept;

// Match & rank targets against a raw query string (plus active UI filter).
// Supports exact/prefix/substring across ZH/EN/RU/European scripts, WinShun Pinyin
// (initials, full pinyin, polyphones, single-letter initial), and ordered subsequence
// fuzzy matching with exact original UTF-16 highlight spans.
std::vector<Match> filterTargets(const std::vector<Target>& targets, std::wstring_view query,
    Filter uiFilter = Filter::All, std::size_t limit = 400);

// Merge overlapping or adjacent highlight spans into sorted disjoint spans.
std::vector<Span> mergeSpans(std::vector<Span> spans);

// Localized short label for a Kind (zh / en / ru).
const wchar_t* kindLabel(Kind kind, Lang lang) noexcept;

// --- Control & window eligibility rules (pure logic, safe on hook thread) ---

bool isClassicListClass(std::wstring_view className) noexcept;
bool isTextInputClass(std::wstring_view className) noexcept;
bool isCoreManagedTopClass(std::wstring_view className) noexcept;
bool isCoreManagedAncestorClass(std::wstring_view className) noexcept;

std::vector<std::wstring> parseExcludedPrograms(std::wstring_view raw);
bool isExcludedProgram(std::wstring_view programOrPath, const std::vector<std::wstring>& excluded);

// Whether a virtual-key press may produce a typing character in a list control
// (includes OEM keys because Cyrillic Б/Ю/Ж/Э/Х/Ъ/Ё, German Ü/Ö/Ä/ß, French M,
// and Spanish Ñ sit on OEM keys; actual text is verified via isTypingText()).
bool mayStartListTyping(unsigned vk, bool press, bool combination, bool mouseDown) noexcept;

// Whether translated keyboard text from ToUnicodeEx contains at least one
// Unicode letter or digit (filters out raw punctuation on US layouts while
// accepting Cyrillic/Latin/accented letters on international layouts).
bool isTypingText(std::wstring_view translated);

// --- Placement geometry (pure physical-pixel math, unit-tested) ---

RECT computePopupRect(Mode mode, const RECT& anchor, const RECT& windowBounds, const RECT& work,
    int width, int height) noexcept;

RECT clipTargetRect(const RECT& item, const RECT& container) noexcept;

} // namespace winfind
