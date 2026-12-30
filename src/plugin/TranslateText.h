#pragma once

// A text translated by the plugins that say they translate (GitHub #191,
// #340): what translate_text answers the plugin that asked (the capture's
// OCR window and its pins).

#include "Items.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>

namespace ws::plugin {

class Host;

// What a translate plugin's rows say: the row "t", or any first row with
// copy text, is the translation (its copy text whole, the title may be cut
// for showing); "setup" asks for a service; anything else says what went
// wrong. {"state": ok + "text" | service | failed + "message"}.
QJsonObject translationAnswer(bool ok, const Items& items, const QString& error);

// What a dictionary command's rows (a `wordLookup` command's) say, as lines
// to show under a translation (GitHub #731): the first row, a "word" (the word
// and its reading), and then the meanings (rows that are a "definition", with
// their part of speech first), and the readings that head them when a word has
// several. At most `most` lines, each cut; none when the first row is not a
// word that was found (not downloaded, not in the dictionary), or has no
// meaning to show.
QJsonArray dictionaryLines(const Items& items, int most = 6);

// `text` to the translate plugins that are on (Catalog::translators), in
// turn until one translates: one not set up, or failing, hands over to the
// next, and when none can, the first one's answer stands. None on:
// {"state": "plugin"}, with "off": true when one is installed. `done` is
// called once. With `dictionary`, the plugin that translated is also asked
// (its `wordLookup` command, when it has one) what the dictionary says of the
// text, for an answer that is "ok": {"dictionary": [lines]} when it knows it;
// the translation does not wait for it more than a moment.
void translateText(Host& host, const QString& text, std::function<void(QJsonObject)> done, bool dictionary = false,
    const QString& target = {}, std::function<void(const QString&)> preview = {});

} // namespace ws::plugin
