#include "ReceivedFolders.h"

#include <QDir>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

class ReceivedFoldersTest : public QObject {
    Q_OBJECT

private slots:
    // Every account of a program under one name, both of 微信's own layouts;
    // folders that are no account's, and programs without one, not offered.
    void accounts()
    {
        QTemporaryDir documents;
        QVERIFY(documents.isValid());
        const QDir root(documents.path());
        for (const QString& folder : {u"xwechat_files/wxid_b/msg/file/2026-12"_s, u"xwechat_files/all_users/login"_s,
                 u"WeChat Files/wxid_a/FileStorage/File"_s, u"WXWork/1688/Cache/File"_s, u"WXWork/1688999/Cache/File"_s,
                 u"WXWork/Global/Config"_s, u"Tencent Files/nt_qq/global"_s})
            QVERIFY(root.mkpath(folder));

        const auto found = ws::receivedfolders::in(documents.path());
        const auto native = [&](const QString& folder) { return QDir::toNativeSeparators(root.filePath(folder)); };
        QCOMPARE(found.size(), std::size_t {2});
        QCOMPARE(found[0].name, u"微信收到的文件"_s);
        QCOMPARE(found[0].paths, (QStringList {native(u"xwechat_files/wxid_b/msg/file"_s), native(u"WeChat Files/wxid_a/FileStorage/File"_s)}));
        QCOMPARE(found[1].name, u"企业微信收到的文件"_s);
        QCOMPARE(found[1].paths, (QStringList {native(u"WXWork/1688/Cache/File"_s), native(u"WXWork/1688999/Cache/File"_s)}));

        QVERIFY(ws::receivedfolders::in({}).empty());
        QVERIFY(ws::receivedfolders::in(root.filePath(u"not there"_s)).empty());
    }
};

QTEST_GUILESS_MAIN(ReceivedFoldersTest)
#include "tst_receivedfolders.moc"
