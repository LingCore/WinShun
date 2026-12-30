#pragma once

#include "SettingsMatch.h"

#include <QColor>
#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QQuickItem;

namespace ws {

// The settings window's search: the words typed into the box above the
// categories, matched against each option (each SettingRow asks match() for
// itself, in a binding), and which options are on show, by page and by
// section, as the rows report it.
//
// The pages are not all made for it (ten of them hold some 120 MB, GitHub
// #807). The window makes each page once, has its options read (learn) and
// puts it away again; from then on the search knows without the page what the
// words bring up there, and only the pages whose results come into view are
// made (toMake, waiting). A page that is made answers for itself.
class SettingsSearch : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged FINAL)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged FINAL) // some word typed
    Q_PROPERTY(QColor highlightColor READ highlightColor WRITE setHighlightColor NOTIFY highlightColorChanged FINAL)
    // Goes up whenever match() would answer differently: pass it to match(),
    // so that bindings ask again.
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged FINAL)
    Q_PROPERTY(QList<int> counts READ counts NOTIFY countsChanged FINAL) // options on show, by page
    Q_PROPERTY(int total READ total NOTIFY countsChanged FINAL)
    Q_PROPERTY(int known READ known NOTIFY knownChanged FINAL) // how many pages' options were read
    // The first page with results that is not made; -1: none. Nothing after
    // it is shown yet, so that no result comes in above another (SettingsSection).
    Q_PROPERTY(int waiting READ waiting NOTIFY countsChanged FINAL)
    // The option Enter goes to; ↑ and ↓ in the box move it.
    Q_PROPERTY(QObject* current READ current WRITE setCurrent NOTIFY currentChanged FINAL)

public:
    explicit SettingsSearch(QObject* parent = nullptr);

    QString query() const { return m_now.text; }
    void setQuery(const QString& query);
    bool active() const { return !m_now.parsed.isEmpty(); }
    QColor highlightColor() const { return m_color; }
    void setHighlightColor(const QColor& color);
    int revision() const { return m_revision; }
    QList<int> counts() const { return m_counts; }
    int total() const { return m_total; }
    int known() const { return static_cast<int>(m_learned.size()); }
    int waiting() const { return m_waiting; }
    QObject* current() const { return m_current; }
    void setCurrent(QObject* row);

    // How an option fits the query. `fields`: title, description, keywords,
    // options, context, values, inner (see settingsmatch::Fields). Null when
    // it does not; else {score, title, description} with the words found
    // marked (StyledText), and the values and inner titles a word is in.
    Q_INVOKABLE QVariant match(int revision, const QVariantMap& fields) const;
    // SettingRow holds the native fields while the search is active. Only
    // changes to the option itself have to cross the JS / C++ boundary again.
    Q_INVOKABLE QVariant prepare(const QVariantMap& fields) const;
    Q_INVOKABLE QVariant matchPrepared(int revision, const QVariant& prepared) const;

    // A row is on show with `score`, or no longer (-1).
    Q_INVOKABLE void report(QObject* row, QObject* section, int page, int score);
    Q_INVOKABLE int sectionCount(QObject* section) const;
    // The rows on show and their scores, [{row, score}], in no order; those of the pages made.
    Q_INVOKABLE QVariantList results() const;

    // Reads the options of page `page` from `made`, its item (null: it has
    // none): every SettingRow under it, by its words(). `more`: others not
    // made with it, the same way.
    Q_INVOKABLE void learn(int page, QQuickItem* made, const QVariantList& more);
    Q_INVOKABLE bool knows(int page) const { return m_learned.contains(page); }
    Q_INVOKABLE void forget(int page);
    Q_INVOKABLE void forgetAll();
    // A setting changed: rows of pages not made may have come or gone since
    // they were read. Until read again, such a page is made to see (toMake).
    Q_INVOKABLE void doubt();
    // The page's rows are all there (or no longer): they answer for themselves.
    Q_INVOKABLE void setMade(int page, bool made);
    // The page to make before the results of `query` are shown, -1 for none:
    // those that bring up the first `rows` results, and the best one's, which
    // Enter goes to.
    Q_INVOKABLE int toMake(const QString& query, int rows);
    // Whether `page` holds some of the first `rows` results of `query`, as far as is known.
    Q_INVOKABLE bool wanted(int page, const QString& query, int rows);

signals:
    void queryChanged();
    // After every change a new query makes: the rows matched again, the
    // counts, `active`. `wasActive`: whether a word was typed before.
    void queryApplied(bool wasActive);
    void activeChanged();
    void highlightColorChanged();
    void revisionChanged();
    void countsChanged();
    void knownChanged();
    void currentChanged();

private:
    struct Shown {
        QPointer<QObject> section;
        int page = 0;
        int score = 0;
    };
    // An option as it was read.
    struct Option {
        settingsmatch::Fields fields;
        bool shown = true;
        int maxScore = -1; // > 0: cap score (GuidePage rows stay below real settings)
        QList<qsizetype> unlocks; // the page's options that show only while this one is on
    };
    struct Page {
        QList<Option> options;
        bool doubted = false; // which are shown may have changed since
    };
    // What a query brings up on a page, as SettingRow works it out for itself.
    struct Hits {
        int count = 0;
        int best = -1; // the best score
        bool perhaps = false; // an option that fits was not shown when it was read, and may be now
    };
    struct Lookup {
        QString text;
        settingsmatch::Query parsed;
        QHash<int, Hits> hits; // by page, those asked for so far
    };

    const Hits& hitsOn(int page, Lookup& lookup) const;
    Lookup& lookupOf(const QString& query);
    void lookAgain(int page); // its options were read anew, or gone
    // The page's rows answer for themselves: it is made, or was never read.
    bool answers(int page) const { return m_made.contains(page) || !m_learned.contains(page); }
    void recount();
    void scheduleRecount();

    Lookup m_now; // the query
    Lookup m_next; // the one the window is making pages for (toMake)
    QMap<int, Page> m_learned; // by page, in their order
    QSet<int> m_made;
    QColor m_color;
    QString m_colorName;
    int m_revision = 0;
    bool m_batching = false;
    bool m_recountQueued = false;
    QHash<QObject*, Shown> m_shown;
    QSet<QObject*> m_watched; // rows whose going away is watched
    QList<int> m_counts;
    QHash<QObject*, int> m_sectionCounts;
    int m_total = 0;
    int m_waiting = -1;
    QPointer<QObject> m_current;
};

} // namespace ws
