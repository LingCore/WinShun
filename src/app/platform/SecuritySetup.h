#pragma once

#include <QJsonArray>

// What stands between Win顺 and starting its own programs, for an export's
// summary ("security" in summary.json): a plugin Windows refused to start
// (error 5) at every start for days, other plugins fine, and nothing in the
// package said whose refusal it was (2026-11-30). Names of products and of
// Win顺's own files only: no paths, nothing of the user's.
namespace ws::diagnostics {

// The antivirus products Windows' Security Center knows of (360, Huorong,
// Defender …): [{name, state: "0x061100", on, up_to_date}]. Empty when
// Security Center does not answer (some trimmed-down Windows copies).
QJsonArray securityProducts();

// What Windows' own guards wrote, within `days`, about a file of Win顺's (a
// name with "WinShun" in it): Defender (1116, 1117 found and dealt with,
// 1121 an attack surface rule's block), Code Integrity (3033, 3077 a program
// or DLL refused) and AppLocker (8004). Events about anything else are not
// kept. [{time (UTC), log, id, files: ["WinShunCapture.exe"]}]
QJsonArray programBlocks(int days = 14, int most = 20);

} // namespace ws::diagnostics
