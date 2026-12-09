// A QML function's parameters and return value are never typed with a type
// that is itself written in QML (RowAction, SettingsPage ...): Item, QtObject,
// var, a value type or a C++ type instead.
//
// Win顺 runs more than one QML engine in the process (the search box's, the
// settings window's). Once a second engine has loaded the same .qml type, Qt
// 6.12 no longer takes an object of the first engine for that type where a
// function's signature names it: the argument arrives as null, with no
// warning. 0.78.0: ResultActions.leftOf(button: RowAction) then put every
// button of a result row at 0, one over the other, from the moment the
// settings window had been opened (docs/pitfalls/ui-qml-and-windows.md).
// `as`, `instanceof` and typed properties are not affected.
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

QStringList qmlFiles()
{
    QStringList found;
    QDirIterator files(kRoot + u"/src"_s, {u"*.qml"_s}, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext())
        found.append(files.next());
    found.sort();
    return found;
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
        const int line = int(text.left(found.capturedStart()).count(u'\n')) + 1;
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

} // namespace

class QmlSignaturesTest : public QObject {
    Q_OBJECT

private slots:
    void theScannerSeesEveryForm()
    {
        const auto types = signatureTypes(u"function a(x: RowAction): real {}\n"
                                          "function b(i: int,\n  y: Item): SettingsPage {}\n"
                                          "signal s(row: ResultRow)\n"
                                          "const f = (z: ClipRow) => 1\n"
                                          "onClicked: (mouse) => { go(mouse.x) }\n"_s);
        QStringList names;
        for (const auto& [name, line] : types)
            names.append(u"%1@%2"_s.arg(name).arg(line));
        QCOMPARE(names.join(u' '), u"RowAction@1 real@1 int@2 Item@2 SettingsPage@2 ResultRow@4 ClipRow@5"_s);
    }

    void noSignatureNamesATypeWrittenInQml()
    {
        const QStringList files = qmlFiles();
        QVERIFY(files.size() > 100);
        QSet<QString> written; // the types that are .qml files
        for (const QString& path : files)
            written.insert(QFileInfo(path).completeBaseName());
        QStringList problems;
        for (const QString& path : files) {
            QFile file(path);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
            for (const auto& [name, line] : signatureTypes(QString::fromUtf8(file.readAll()))) {
                if (written.contains(name))
                    problems.append(u"\n  %1:%2: %3"_s.arg(path.mid(kRoot.size() + 1)).arg(line).arg(name));
            }
        }
        QVERIFY2(problems.isEmpty(),
            qPrintable(u"a function's signature names a type written in QML (null with a second engine: use Item or QtObject):"_s
                       + problems.join(QString())));
    }
};

QTEST_GUILESS_MAIN(QmlSignaturesTest)
#include "tst_qmlsignatures.moc"
