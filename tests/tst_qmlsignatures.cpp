// A type that is itself written in QML (RowAction, UiScale, ContextMenu ...)
// is never named where Qt checks an object against it.
//
// Win顺 runs more than one QML engine in the process (the search box's, the
// settings window's). Once a second engine has loaded a .qml type, Qt 6.12 no
// longer takes an object of the first engine for that type:
//  - in a function's or signal's signature: the argument arrives as null, with
//    no warning. 0.78.0: ResultActions.leftOf(button: RowAction) then put every
//    button of a result row at 0, one over the other, from the moment the
//    settings window had been opened;
//  - in `x as T` (and instanceof): null, with no warning;
//  - in an object written straight into a property of the type,
//    `property T p: T {}`: the whole file no longer compiles ("Cannot assign
//    object of type "T" to property of type "T_QMLTYPE_8*""). 0.81.0: with the
//    settings window open as Win顺 started (as after an update from there), no
//    clipboard window for as long as it ran.
// A property of the type that points at an object by its id, or holds what a
// Loader made, is fine (docs/pitfalls/ui-qml-and-windows.md).
// Run on demand like any test: ctest -R ^tst_qmlsignatures$

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QtTest>

using namespace Qt::StringLiterals;

namespace {

const QString kRoot = QStringLiteral(WS_SOURCE_DIR);

QStringList qmlFiles(const QString& under)
{
    QStringList found;
    QDirIterator files(kRoot + under, {u"*.qml"_s}, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext())
        found.append(files.next());
    found.sort();
    return found;
}

QString read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// The types that are .qml files.
QSet<QString> typesWrittenInQml()
{
    QSet<QString> written;
    for (const QString& path : qmlFiles(u"/src"_s))
        written.insert(QFileInfo(path).completeBaseName());
    return written;
}

// `text` with its comments blanked, its lines where they were.
QString withoutComments(QString text)
{
    QChar quote;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (!quote.isNull()) {
            if (c == u'\\')
                ++i;
            else if (c == quote || c == u'\n')
                quote = QChar();
        } else if (c == u'"' || c == u'\'' || c == u'`') {
            quote = c;
        } else if (c == u'/' && i + 1 < text.size() && (text[i + 1] == u'/' || text[i + 1] == u'*')) {
            const bool block = text[i + 1] == u'*';
            qsizetype end = text.indexOf(block ? u"*/"_s : u"\n"_s, i + 2);
            end = end < 0 ? text.size() : end + (block ? 2 : 0);
            for (; i < end; ++i) {
                if (text[i] != u'\n')
                    text[i] = u' ';
            }
            --i;
        }
    }
    return text;
}

int lineOf(const QString& text, qsizetype at)
{
    return int(text.left(at).count(u'\n')) + 1;
}

// The types named in the signatures of `text`: each with the line it is on.
QList<std::pair<QString, int>> signatureTypes(const QString& text)
{
    // function f(a: T, b: U): R   |   (a: T) => ...   |   signal s(a: T)
    static const QRegularExpression signature(
        uR"((?:\b(?:function|signal)\b\s*\w*\s*\(([^()]*)\)\s*(?::\s*([A-Za-z_][\w.]*))?)|(?:\(([^()]*)\)\s*(?::\s*([A-Za-z_][\w.]*)\s*)?=>))"_s);
    static const QRegularExpression parameter(uR"(\w+\s*:\s*([A-Za-z_][\w.]*))"_s);
    QList<std::pair<QString, int>> types;
    for (auto match = signature.globalMatch(text); match.hasNext();) {
        const QRegularExpressionMatch found = match.next();
        const int line = lineOf(text, found.capturedStart());
        for (const int group : {1, 3}) {
            for (auto each = parameter.globalMatch(found.captured(group)); each.hasNext();)
                types.append({each.next().captured(1), line});
        }
        for (const int group : {2, 4}) {
            if (!found.captured(group).isEmpty())
                types.append({found.captured(group), line});
        }
    }
    return types;
}

// The types `text` casts to (`as`, `instanceof`), with their lines. An import's
// `as` names the import, not a type.
QList<std::pair<QString, int>> castTypes(const QString& text)
{
    static const QRegularExpression cast(uR"(\b(?:as|instanceof)[ \t]+([A-Z]\w*)\b)"_s);
    static const QRegularExpression import(uR"(^[ \t]*import\b[^\n]*)"_s, QRegularExpression::MultilineOption);
    QString code = withoutComments(text);
    for (auto match = import.globalMatch(code); match.hasNext();) {
        const QRegularExpressionMatch found = match.next();
        code.replace(found.capturedStart(), found.capturedLength(), QString(found.capturedLength(), u' '));
    }
    QList<std::pair<QString, int>> types;
    for (auto match = cast.globalMatch(code); match.hasNext();) {
        const QRegularExpressionMatch found = match.next();
        types.append({found.captured(1), lineOf(code, found.capturedStart())});
    }
    return types;
}

// The names of the properties `text` declares with one of `written` as type.
QSet<QString> typedProperties(const QString& text, const QSet<QString>& written)
{
    static const QRegularExpression declaration(uR"(\bproperty\s+([A-Z]\w*)\s+(\w+))"_s);
    QSet<QString> names;
    for (auto match = declaration.globalMatch(withoutComments(text)); match.hasNext();) {
        const QRegularExpressionMatch found = match.next();
        if (written.contains(found.captured(1)))
            names.insert(found.captured(2));
    }
    return names;
}

// Where `text` writes an object of one of `written` straight into one of
// `typed`: "name: T {", with the line.
QList<std::pair<QString, int>> objectsIntoTyped(const QString& text, const QSet<QString>& typed, const QSet<QString>& written)
{
    static const QRegularExpression binding(uR"((?<![\w.])(\w+)\s*:\s*([A-Z]\w*)\s*\{)"_s);
    const QString code = withoutComments(text);
    QList<std::pair<QString, int>> found;
    for (auto match = binding.globalMatch(code); match.hasNext();) {
        const QRegularExpressionMatch each = match.next();
        if (typed.contains(each.captured(1)) && written.contains(each.captured(2)))
            found.append({each.captured(1) + u": "_s + each.captured(2), lineOf(code, each.capturedStart())});
    }
    return found;
}

QString joined(const QList<std::pair<QString, int>>& found)
{
    QStringList each;
    for (const auto& [name, line] : found)
        each.append(u"%1@%2"_s.arg(name).arg(line));
    return each.join(u' ');
}

} // namespace

class QmlSignaturesTest : public QObject {
    Q_OBJECT

private slots:
    void theScannerSeesEveryForm()
    {
        QCOMPARE(joined(signatureTypes(u"function a(x: RowAction): real {}\n"
                                       "function b(i: int,\n  y: Item): SettingsPage {}\n"
                                       "signal s(row: ResultRow)\n"
                                       "const f = (z: ClipRow) => 1\n"
                                       "onClicked: (mouse) => { go(mouse.x) }\n"_s)),
            u"RowAction@1 real@1 int@2 Item@2 SettingsPage@2 ResultRow@4 ClipRow@5"_s);
    }

    void theScannerSeesCasts()
    {
        QCOMPARE(joined(castTypes(u"import QtQuick.Controls as Controls\n"
                                  "readonly property Panel page: loader.item as Panel\n"
                                  "// loader.item as Comment\n"
                                  "onLoaded: (item as ContextMenu).open()\n"
                                  "if (x instanceof ClipRow) {} /* y as Block */\n"
                                  "text: \"https://x.y\" + (z as ToggleSwitch)\n"_s)),
            u"Panel@2 ContextMenu@4 ClipRow@5 ToggleSwitch@6"_s);
    }

    void theScannerSeesObjectsWrittenIntoTypedProperties()
    {
        const QSet<QString> written {u"UiScale"_s, u"Panel"_s};
        const QString text = u"readonly property UiScale metrics: UiScale { size: 2 }\n"
                             "property Panel panelPage\n"
                             "// metrics: UiScale {}\n"
                             "Row { metrics: UiScale {} }\n"
                             "UiScale { id: own }\n"
                             "readonly property UiScale other: own\n"
                             "sourceComponent: Panel {}\n"
                             "readonly property QtObject made: UiScale {}\n"_s;
        const QSet<QString> typed = typedProperties(text, written);
        QCOMPARE(typed, (QSet<QString> {u"metrics"_s, u"panelPage"_s, u"other"_s}));
        QCOMPARE(joined(objectsIntoTyped(text, typed, written)), u"metrics: UiScale@1 metrics: UiScale@4"_s);
    }

    void noSignatureNamesATypeWrittenInQml()
    {
        const QStringList files = qmlFiles(u"/src"_s);
        QVERIFY(files.size() > 100);
        const QSet<QString> written = typesWrittenInQml();
        QStringList problems;
        for (const QString& path : files) {
            const QString text = read(path);
            QVERIFY2(!text.isEmpty(), qPrintable(path));
            for (const auto& [name, line] : signatureTypes(text)) {
                if (written.contains(name))
                    problems.append(u"\n  %1:%2: %3"_s.arg(path.mid(kRoot.size() + 1)).arg(line).arg(name));
            }
        }
        QVERIFY2(problems.isEmpty(),
            qPrintable(u"a function's signature names a type written in QML (null with a second engine: use Item or QtObject):"_s
                       + problems.join(QString())));
    }

    // The two below: Win顺 itself only, the one program with a second engine
    // (each plugin's has one).
    void theAppCastsToNoTypeWrittenInQml()
    {
        const QStringList files = qmlFiles(u"/src/app/qml"_s);
        QVERIFY(files.size() > 100);
        const QSet<QString> written = typesWrittenInQml();
        QStringList problems;
        for (const QString& path : files) {
            for (const auto& [name, line] : castTypes(read(path))) {
                if (written.contains(name))
                    problems.append(u"\n  %1:%2: as %3"_s.arg(path.mid(kRoot.size() + 1)).arg(line).arg(name));
            }
        }
        QVERIFY2(problems.isEmpty(),
            qPrintable(u"a cast to a type written in QML (null with a second engine: leave the cast out):"_s
                       + problems.join(QString())));
    }

    void theAppWritesNoObjectIntoAPropertyOfAQmlType()
    {
        const QStringList files = qmlFiles(u"/src/app/qml"_s);
        const QSet<QString> written = typesWrittenInQml();
        QSet<QString> typed; // by name, whichever file declares it
        for (const QString& path : files)
            typed.unite(typedProperties(read(path), written));
        QVERIFY(typed.contains(u"metrics"_s));
        QStringList problems;
        for (const QString& path : files) {
            for (const auto& [what, line] : objectsIntoTyped(read(path), typed, written))
                problems.append(u"\n  %1:%2: %3 {}"_s.arg(path.mid(kRoot.size() + 1)).arg(line).arg(what));
        }
        QVERIFY2(problems.isEmpty(),
            qPrintable(u"an object written into a property of a type written in QML (the file does not compile with a second "
                       "engine: give the object an id of its own and point the property at it):"_s
                       + problems.join(QString())));
    }
};

QTEST_GUILESS_MAIN(QmlSignaturesTest)
#include "tst_qmlsignatures.moc"
