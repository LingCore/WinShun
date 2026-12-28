#include "FileText.h"
#include "HexRows.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <windows.h>

using namespace Qt::StringLiterals;
using namespace ws;

class TestHexPreview : public QObject {
    Q_OBJECT

private slots:
    void suffixClassification()
    {
        for (const QString& ext : {u"bin"_s, u"BIN"_s, u"rom"_s, u"fw"_s, u"img"_s, u"raw"_s, u"uf2"_s, u"dfu"_s, u"eep"_s, u"bit"_s})
            QVERIFY2(isHexBinarySuffix(ext), qUtf8Printable(ext));
        // Text, archives, images, and executables stay on their own paths by default.
        for (const QString& ext : {u"txt"_s, u"hex"_s, u"srec"_s, u"map"_s, u"ld"_s, u"exe"_s, u"dll"_s, u"iso"_s, u"zip"_s, u"png"_s, u"pdf"_s, u""_s})
            QVERIFY2(!isHexBinarySuffix(ext), qUtf8Printable(ext));
    }

    void formatting16And8BytesPerRow()
    {
        QByteArray data;
        for (int i = 0; i < 16; ++i)
            data.append(static_cast<char>(i));
        data.append("Hi!");
        data.append('\x00');
        data.append('\xFF');

        HexRows rows;
        rows.reset(data, data.size());
        QCOMPARE(rows.bytesPerRow(), 16);
        QCOMPARE(rows.rowCount(), 2);
        QCOMPARE(rows.byteCount(), 21);
        QCOMPARE(rows.totalBytes(), 21);
        QVERIFY(!rows.truncated());
        QCOMPARE(rows.hexHeader(), u"00 01 02 03 04 05 06 07  08 09 0A 0B 0C 0D 0E 0F"_s);

        const QString r0 = rows.rowText(0);
        const QString r1 = rows.rowText(1);
        QCOMPARE(r0, u"00000000  00 01 02 03 04 05 06 07  08 09 0A 0B 0C 0D 0E 0F  ················"_s);
        // Partial final row pads the hex column so ASCII aligns at column 60.
        QCOMPARE(r1.indexOf(u"Hi!"_s), 60);
        QCOMPARE(r1, u"00000010  48 69 21 00 FF                                    Hi!··"_s);

        // Switching to narrow 8 bytes/row mode re-layouts cleanly.
        rows.setBytesPerRow(8);
        QCOMPARE(rows.bytesPerRow(), 8);
        QCOMPARE(rows.rowCount(), 3);
        QCOMPARE(rows.hexHeader(), u"00 01 02 03  04 05 06 07"_s);
        QCOMPARE(rows.rowText(0), u"00000000  00 01 02 03  04 05 06 07  ········"_s);
        QCOMPARE(rows.rowText(1), u"00000008  08 09 0A 0B  0C 0D 0E 0F  ········"_s);
        QCOMPARE(rows.rowText(2), u"00000010  48 69 21 00  FF           Hi!··"_s);
        QCOMPARE(rows.rowText(2).indexOf(u"Hi!"_s), 36);
    }

    void spansHighlightOffsetZerosAndAscii()
    {
        QByteArray data;
        data.append('\x00');
        data.append('\x00');
        data.append('A');
        data.append('B');
        data.append('\xFF');

        HexRows rows;
        rows.reset(data, data.size());
        const QList<int> spans = rows.spansAt(0);
        // Expect strictly ordered triples (start, length, kind):
        //   [0, 8, 0]     offset "00000000"
        //   [10, 5, 1]    coalesced "00 00"
        //   [60, 2, 0]    "··"
        //   [62, 2, 1]    "AB"
        //   [64, 1, 0]    "·"
        QCOMPARE(spans, QList<int>({0, 8, 0, 10, 5, 1, 60, 2, 0, 62, 2, 1, 64, 1, 0}));
    }

    void selectionAndClear()
    {
        QByteArray data("STM32F407_BOOT\x00\x01PAYLOAD!", 24);
        HexRows rows;
        rows.reset(data, 1024);
        QVERIFY(rows.truncated());
        QCOMPARE(rows.rowCount(), 2);

        // Intra-row ASCII selection.
        const QString ascii = rows.textRange(0, 60, 0, 74);
        QCOMPARE(ascii, u"STM32F407_BOOT"_s);

        // Cross-row selection.
        const QString cross = rows.textRange(0, 60, 1, 8);
        QCOMPARE(cross, u"STM32F407_BOOT··\n00000010"_s);

        // All text matches lines joined by '\n'.
        QCOMPARE(rows.allText(), rows.rowText(0) + u'\n' + rows.rowText(1));

        rows.clear();
        QCOMPARE(rows.rowCount(), 0);
        QCOMPARE(rows.byteCount(), 0);
        QCOMPARE(rows.totalBytes(), 0);
        QVERIFY(!rows.truncated());
        QVERIFY(rows.allText().isEmpty());
    }

    void readsHeadWithoutLockingFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"firmware.bin"_s);
        QByteArray content;
        content.resize(static_cast<qsizetype>(kHexPreviewBytes + 4096));
        for (qsizetype i = 0; i < content.size(); ++i)
            content[i] = static_cast<char>((i * 37) & 0xFF);
        {
            QFile out(path);
            QVERIFY(out.open(QIODevice::WriteOnly));
            QCOMPARE(out.write(content), content.size());
        }

        const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        const HexReadResult read = readHexHead(native);
        QVERIFY(read.ok());
        QCOMPARE(read.bytes.size(), static_cast<qsizetype>(kHexPreviewBytes));
        QCOMPARE(read.totalBytes, content.size());
        QVERIFY(read.truncated());
        QCOMPARE(read.bytes, content.left(static_cast<qsizetype>(kHexPreviewBytes)));

        // Handle is closed immediately: another process/build can overwrite/delete freely.
        QFile overwrite(path);
        QVERIFY(overwrite.open(QIODevice::WriteOnly | QIODevice::Truncate));
        overwrite.write("new");
        overwrite.close();

        // Missing file reports Win32 error cleanly.
        const HexReadResult missing = readHexHead(QDir::toNativeSeparators(dir.filePath(u"nope.bin"_s)).toStdWString());
        QVERIFY(!missing.ok());
        QCOMPARE(missing.error, static_cast<unsigned long>(ERROR_FILE_NOT_FOUND));
    }

    void binarySniffingWithoutNul()
    {
        const auto bytes = [](std::initializer_list<int> list) {
            std::string s;
            for (const int b : list)
                s.push_back(static_cast<char>(b));
            return s;
        };
        // >5% non-whitespace control bytes without any NUL are still binary.
        QCOMPARE(filetext::decodeHead(bytes({0x01, 0x02, 0x03, 0x04, 'A', 'B', 'C', 'D', 'E', 'F'}), 10).status,
            filetext::Status::NotText);
        QVERIFY(filetext::looksBinary(bytes({0x7F, 0x05, 0x06, 'x', 'y', 'z'})));
        // ANSI escape logs, form feeds, and a rare stray control byte stay text.
        QCOMPARE(filetext::decodeHead("\x1B[31merror\x1B[0m\f\nline 2\n", 22).status, filetext::Status::Ok);
        QCOMPARE(filetext::decodeHead(std::string(40, 'a') + '\x07' + "end\n", 45).status, filetext::Status::Ok);
        // UTF-16 LE with BOM still decodes as text despite NUL bytes.
        QCOMPARE(filetext::decodeHead(bytes({0xFF, 0xFE, 'o', 0, 'k', 0}), 6).status, filetext::Status::Ok);
        // Binary >64 KB stops after the 64 KB probe and reports its real size.
        QTemporaryDir dir;
        const QString binPath = dir.filePath(u"large_blob.dat"_s);
        {
            QFile out(binPath);
            QVERIFY(out.open(QIODevice::WriteOnly));
            const QByteArray blob(128 * 1024, '\x02');
            QCOMPARE(out.write(blob), blob.size());
        }
        const filetext::Head probed = filetext::readHead(QDir::toNativeSeparators(binPath).toStdWString(), 1u << 20);
        QCOMPARE(probed.status, filetext::Status::NotText);
        QCOMPARE(probed.size, 128u * 1024u);
    }

    void emptyAndAllFFFlashImage()
    {
        QTemporaryDir dir;
        const QString emptyPath = dir.filePath(u"empty.bin"_s);
        {
            QFile out(emptyPath);
            QVERIFY(out.open(QIODevice::WriteOnly));
        }
        const HexReadResult empty = readHexHead(QDir::toNativeSeparators(emptyPath).toStdWString());
        QVERIFY(empty.ok());
        QCOMPARE(empty.totalBytes, 0);
        QVERIFY(empty.bytes.isEmpty());

        const QString ffPath = dir.filePath(u"erased_flash.bin"_s);
        {
            QFile out(ffPath);
            QVERIFY(out.open(QIODevice::WriteOnly));
            out.write(QByteArray(64, '\xFF'));
        }
        const HexReadResult ff = readHexHead(QDir::toNativeSeparators(ffPath).toStdWString());
        QVERIFY(ff.ok());
        QCOMPARE(ff.bytes.size(), 64);
        HexRows rows;
        rows.reset(ff.bytes, ff.totalBytes);
        QCOMPARE(rows.rowCount(), 4);
        QCOMPARE(rows.rowText(0), u"00000000  FF FF FF FF FF FF FF FF  FF FF FF FF FF FF FF FF  ················"_s);
    }
};

QTEST_MAIN(TestHexPreview)
#include "tst_hexpreview.moc"
