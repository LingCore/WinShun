// The tray icon's update badge (platform/TrayBadge): red dot in the
// bottom-right corner with a transparent cutout, legible at 100%-200% DPI on
// both dark and light taskbars and both coloured and monochrome logos.

#include "platform/MonoLogo.h"
#include "platform/TrayBadge.h"

#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QTest>

#include <windows.h>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;
using namespace ws;

namespace {

double channelLuminance(int c)
{
    const double s = c / 255.0;
    return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor& c)
{
    return 0.2126 * channelLuminance(c.red()) + 0.7152 * channelLuminance(c.green()) + 0.0722 * channelLuminance(c.blue());
}

double contrastRatio(const QColor& a, const QColor& b)
{
    const double l1 = relativeLuminance(a);
    const double l2 = relativeLuminance(b);
    return (std::max(l1, l2) + 0.05) / (std::min(l1, l2) + 0.05);
}

QImage loadIcoFrame(int px)
{
    const QString path = QString::fromUtf8(WINSHUN_APP_ICO);
    const auto handle = static_cast<HICON>(
        ::LoadImageW(nullptr, reinterpret_cast<LPCWSTR>(path.utf16()), IMAGE_ICON, px, px, LR_LOADFROMFILE | LR_DEFAULTCOLOR));
    if (!handle)
        return {};
    const QImage image = QImage::fromHICON(handle);
    ::DestroyIcon(handle);
    return image;
}

QImage compositeOn(const QImage& icon, const QColor& bg)
{
    QImage out(icon.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(bg);
    QPainter p(&out);
    p.drawImage(0, 0, icon);
    return out;
}

} // namespace

class TestTrayBadge : public QObject {
    Q_OBJECT

private slots:
    void nullImageStaysNull()
    {
        QVERIFY(traybadge::apply(QImage()).isNull());
    }

    void dotContrastMeetsWcag()
    {
        // Windows 11 dark (#202020) and light (#F3F3F3) taskbar surfaces.
        QVERIFY(contrastRatio(traybadge::kDotColor, QColor(0x20, 0x20, 0x20)) >= 3.0);
        QVERIFY(contrastRatio(traybadge::kDotColor, QColor(0xF3, 0xF3, 0xF3)) >= 3.0);
    }

    void cutoutDotAndUntouchedLogoAcrossDpi()
    {
        const QList<int> sizes {16, 20, 24, 28, 32};
        for (const int px : sizes) {
            // 1. Solid opaque square: verifies the transparent cutout moat is actually carved.
            QImage solid(px, px, QImage::Format_ARGB32_Premultiplied);
            solid.fill(QColor(0xFF, 0xBA, 0x26));
            const QImage badgedSolid = traybadge::apply(solid);
            QCOMPARE(badgedSolid.size(), QSize(px, px));
            QCOMPARE(badgedSolid.format(), QImage::Format_ARGB32_Premultiplied);

            const double radius = std::max(2.5, px * 0.19);
            const double gap = std::max(1.0, px * 0.075);
            const double cx = px - radius;
            const double cy = px - radius;

            // Dot center is solid badge red.
            const QColor centerPx = badgedSolid.pixelColor(static_cast<int>(std::floor(cx)), static_cast<int>(std::floor(cy)));
            QCOMPARE(centerPx.alpha(), 255);
            QCOMPARE(centerPx.red(), traybadge::kDotColor.red());
            QCOMPARE(centerPx.green(), traybadge::kDotColor.green());
            QCOMPARE(centerPx.blue(), traybadge::kDotColor.blue());

            // A point in the middle of the cutout moat (along the top-left diagonal) is transparent.
            const double moatDist = radius + gap * 0.5;
            const double invSqrt2 = 0.70710678;
            const int moatX = static_cast<int>(std::floor(cx - moatDist * invSqrt2));
            const int moatY = static_cast<int>(std::floor(cy - moatDist * invSqrt2));
            const int moatAlpha = badgedSolid.pixelColor(moatX, moatY).alpha();
            QVERIFY2(moatAlpha < 128,
                qPrintable(u"px=%1 moat(%2,%3) alpha=%4 should be cleared"_s.arg(px).arg(moatX).arg(moatY).arg(moatAlpha)));

            // Top-left, top-right and bottom-left quadrants stay completely untouched.
            const int half = px / 2;
            for (int y = 0; y < px; ++y) {
                for (int x = 0; x < px; ++x) {
                    if (x >= half && y >= half)
                        continue;
                    QCOMPARE(badgedSolid.pixel(x, y), solid.pixel(x, y));
                }
            }

            // 2. Monochrome logo (light & dark taskbar ink) + real app.ico convert cleanly to HICON.
            for (const QImage& base : {monologo::image(px, QColor(Qt::white)),
                     monologo::image(px, QColor(0x1B, 0x1B, 0x1B)), loadIcoFrame(px)}) {
                QVERIFY(!base.isNull());
                const QImage badged = traybadge::apply(base);
                QCOMPARE(badged.size(), base.size());
                const HICON icon = badged.toHICON();
                QVERIFY(icon != nullptr);
                ::DestroyIcon(icon);
            }
        }
    }

    // Optional visual verification sheet when WINSHUN_TRAYBADGE_PREVIEW=<path.png> is set.
    void writePreviewSheetIfRequested()
    {
        const QString outPath = qEnvironmentVariable("WINSHUN_TRAYBADGE_PREVIEW");
        if (outPath.isEmpty())
            return;

        const QList<int> sizes {16, 20, 24, 28, 32};
        // 4 rows: color on dark, color on light, mono on dark, mono on light.
        // Each size shows 1:1 plain + badged and 4x zoomed plain + badged.
        const int cellW = 190;
        const int cellH = 156;
        const int pad = 16;
        QImage sheet(pad * 2 + cellW * sizes.size(), pad * 2 + cellH * 4, QImage::Format_ARGB32_Premultiplied);
        sheet.fill(QColor(0x30, 0x30, 0x30));
        QPainter p(&sheet);

        struct Row {
            bool mono;
            QColor bg;
            QColor ink;
        };
        const QList<Row> rows {
            {false, QColor(0x20, 0x20, 0x20), {}},
            {false, QColor(0xF3, 0xF3, 0xF3), {}},
            {true, QColor(0x20, 0x20, 0x20), QColor(Qt::white)},
            {true, QColor(0xF3, 0xF3, 0xF3), QColor(0x1B, 0x1B, 0x1B)},
        };

        for (int r = 0; r < rows.size(); ++r) {
            for (int c = 0; c < sizes.size(); ++c) {
                const int px = sizes[c];
                const QImage base = rows[r].mono ? monologo::image(px, rows[r].ink) : loadIcoFrame(px);
                const QImage badged = traybadge::apply(base);
                const int x0 = pad + c * cellW;
                const int y0 = pad + r * cellH;
                p.fillRect(x0 + 4, y0 + 4, cellW - 8, cellH - 8, rows[r].bg);

                // 1:1 pair at top
                const QImage plainComp = compositeOn(base, rows[r].bg);
                const QImage badgeComp = compositeOn(badged, rows[r].bg);
                p.drawImage(x0 + 20, y0 + 14, plainComp);
                p.drawImage(x0 + 20 + px + 14, y0 + 14, badgeComp);

                // 2.5x nearest-neighbor zoomed pair below (inspect individual pixels)
                const int zoom = px <= 20 ? 3 : 2;
                const int zy = y0 + 14 + 32 + 12;
                p.drawImage(x0 + 16, zy, plainComp.scaled(px * zoom, px * zoom, Qt::IgnoreAspectRatio, Qt::FastTransformation));
                p.drawImage(x0 + 16 + px * zoom + 12, zy,
                    badgeComp.scaled(px * zoom, px * zoom, Qt::IgnoreAspectRatio, Qt::FastTransformation));
            }
        }
        p.end();
        QVERIFY(sheet.save(outPath));
    }
};

QTEST_MAIN(TestTrayBadge)
#include "tst_traybadge.moc"
