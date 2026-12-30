#include "TranslateText.h"

#include "Host.h"

#include <QPointer>
#include <QTimer>

#include <memory>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::plugin {

QJsonObject translationAnswer(bool ok, const Items& items, const QString& error)
{
    if (!ok || items.isEmpty())
        return {{u"state"_s, u"failed"_s}, {u"message"_s, error}};
    const Item& first = items.first();
    if (first.id == u"setup") // not set up, or a key the service refused: what to set, in its words
        return {{u"state"_s, u"service"_s}, {u"message"_s, first.title}};
    if (first.id == u"t" || !first.copy.trimmed().isEmpty())
        return {{u"state"_s, u"ok"_s}, {u"text"_s, first.copy.isEmpty() ? first.title : first.copy}};
    return {{u"state"_s, u"failed"_s},
        {u"message"_s, first.subtitle.isEmpty() || first.id == u"empty" ? first.title : first.title + u": "_s + first.subtitle}};
}

QJsonArray dictionaryLines(const Items& items, int most)
{
    constexpr int kLine = 110; // a meaning that long is cut: the bubble is not a dictionary page
    if (items.isEmpty() || items.first().presentation != u"word" || !items.first().valid)
        return {};
    const auto cut = [](QString line) {
        line.replace(u'\n', u' ').replace(u'\r', u' ').replace(u'\t', u' ');
        line = line.trimmed();
        return line.size() > kLine ? line.left(kLine - 1) + u"…"_s : line;
    };
    QJsonArray lines {cut(items.first().title)};
    bool meaning = false;
    bool headingLast = false;
    for (qsizetype i = 1; i < items.size() && lines.size() < most; ++i) {
        const Item& row = items[i];
        if (row.presentation == u"definition") {
            lines.push_back(cut(row.partOfSpeech.isEmpty() ? row.title : row.partOfSpeech + u' ' + row.title));
            meaning = true;
            headingLast = false;
        } else if (row.presentation == u"heading" && row.id.startsWith(u"reading")) { // a word read several ways
            lines.push_back(cut(row.title));
            headingLast = true;
        }
    }
    if (headingLast) // a reading with nothing under it, where the lines ran out
        lines.removeLast();
    return meaning ? lines : QJsonArray {};
}

namespace {

// How long a translation waits for the dictionary: a lookup in a file on this
// disk, of a plugin that has just answered.
constexpr int kDictionaryMs = 1500;

// One text on its way through the translators, until one translates.
struct Asking {
    QPointer<Host> host;
    QString text; // original text (for dictionary lookup)
    QString queryText; // with optional :target prefix for the translator plugin
    std::vector<Catalog::Translator> translators;
    std::function<void(QJsonObject)> done;
    std::function<void(const QString&)> preview;
    bool dictionary = false;
    QJsonObject first; // the first one's answer: what stands when none translates

    // The translation `answer`, with what the translator's dictionary says of
    // the text when that was asked for and it has one. Whichever of the lookup
    // and the wait comes first ends it, once.
    static void finish(const std::shared_ptr<Asking>& self, const Catalog::Translator& translator, const QJsonObject& answer)
    {
        if (!self->dictionary || translator.lookupCommandId.isEmpty() || !self->host) {
            self->done(answer);
            return;
        }
        auto settled = std::make_shared<bool>(false);
        const auto end = [self, settled](QJsonObject a) {
            if (*settled)
                return;
            *settled = true;
            self->done(std::move(a));
        };
        QTimer::singleShot(kDictionaryMs, self->host, [end, answer] { end(answer); });
        self->host->callCommand(translator.pluginId, translator.lookupCommandId, self->text, 12,
            [end, answer](bool ok, const Items& items, const QString&) {
                QJsonObject a = answer;
                if (ok) {
                    if (const QJsonArray lines = dictionaryLines(items); !lines.isEmpty())
                        a.insert(u"dictionary"_s, lines);
                }
                end(std::move(a));
            });
    }

    static void next(const std::shared_ptr<Asking>& self, std::size_t i)
    {
        if (!self->host) {
            self->done(self->first);
            return;
        }
        const Catalog::Translator t = self->translators[i];
        Host::CommandPartial partial;
        if (self->preview) {
            partial = [self](const Items& items) {
                if (!items.isEmpty() && !items.first().copy.isEmpty())
                    self->preview(items.first().copy);
            };
        }
        self->host->callCommand(t.pluginId, t.commandId, self->queryText, 4,
            [self, i, t](bool ok, const Items& items, const QString& error) {
                const QJsonObject answer = translationAnswer(ok, items, error);
                if (i == 0)
                    self->first = answer;
                if (answer.value(u"state"_s) == u"ok"_s)
                    finish(self, t, answer);
                else if (i + 1 < self->translators.size())
                    next(self, i + 1);
                else
                    self->done(self->first);
            }, std::move(partial));
    }
};

} // namespace

void translateText(Host& host, const QString& text, std::function<void(QJsonObject)> done, bool dictionary,
    const QString& target, std::function<void(const QString&)> preview)
{
    const std::vector<Catalog::Translator> installed = host.catalog().translators();
    QString code = target.trimmed().toLower();
    const bool validTarget = code.size() == 2 && code[0] >= u'a' && code[0] <= u'z' && code[1] >= u'a' && code[1] <= u'z';
    const QString queryText = validTarget ? u':' + code + u'\n' + text : text;
    auto asking = std::make_shared<Asking>(Asking {&host, text, queryText, {}, std::move(done), std::move(preview), dictionary, {}});
    for (const Catalog::Translator& t : installed) {
        if (host.catalog().enabled(t.pluginId))
            asking->translators.push_back(t);
    }
    if (asking->translators.empty()) {
        QJsonObject answer {{u"state"_s, u"plugin"_s}};
        if (!installed.empty())
            answer.insert(u"off"_s, true);
        QTimer::singleShot(0, &host, [asking, answer] { asking->done(answer); });
        return;
    }
    Asking::next(asking, 0);
}

} // namespace ws::plugin
