// PooledImageResponse: the picture a pool thread makes for an Image
// (FileIconProvider, ThumbnailProvider, ClipThumbnailProvider) reaches it
// whenever the thread is done, also before Qt has begun to listen.

#include "PooledImageResponse.h"

#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickAsyncImageProvider>
#include <QQuickItem>
#include <QTest>
#include <QThread>

#include <memory>

using namespace Qt::StringLiterals;
using ws::PooledImageResponse;

namespace {

constexpr int kReady = 1; // Image.Ready
constexpr int kLoading = 2; // Image.Loading

QImage picture(int size)
{
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(qRgb(30, 144, 255));
    return image;
}

// "early": its thread is done before the request returns, as a quick lookup
// is when the thread that asked is held up for a moment (a page read back
// after Win顺 gave its memory away, a busy PC). "late": done a while after.
// "gone": done after Qt dropped the response.
class Pictures final : public QQuickAsyncImageProvider {
public:
    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override
    {
        auto* response = new PooledImageResponse;
        const int size = requestedSize.width() > 0 ? requestedSize.width() : 32;
        QThread* thread = QThread::create([response = response->handle(), late = id == u"late", size] {
            if (late)
                QThread::msleep(50);
            response.finish(picture(size));
        });
        QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
        thread->start();
        if (id == u"early")
            thread->wait();
        return response;
    }
};

} // namespace

class TestPooledImageResponse : public QObject {
    Q_OBJECT

    std::unique_ptr<QQuickItem> shown(QQmlEngine& engine, const QString& source)
    {
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nImage { asynchronous: true; sourceSize.width: 32; sourceSize.height: 32 }", QUrl());
        std::unique_ptr<QQuickItem> image(qobject_cast<QQuickItem*>(component.create()));
        if (image)
            image->setProperty("source", source);
        return image;
    }

private slots:
    // A lookup done before Qt listens for it (the thread that asked held up
    // for a moment) is heard all the same: Qt marks the response finished on
    // the thread that says so. Checked when a row's icon never came (0.69.0).
    void doneBeforeQtListens()
    {
        QQmlEngine engine;
        engine.addImageProvider(u"pictures"_s, new Pictures);
        for (int round = 0; round < 20; ++round) {
            auto image = shown(engine, u"image://pictures/early"_s);
            QVERIFY(image);
            QTRY_COMPARE_WITH_TIMEOUT(image->property("status").toInt(), kReady, 3000);
            QCOMPARE(image->implicitWidth(), 32.0);
        }
    }

    void doneLater()
    {
        QQmlEngine engine;
        engine.addImageProvider(u"pictures"_s, new Pictures);
        auto image = shown(engine, u"image://pictures/late"_s);
        QVERIFY(image);
        QCOMPARE(image->property("status").toInt(), kLoading);
        QTRY_COMPARE_WITH_TIMEOUT(image->property("status").toInt(), kReady, 3000);
    }

    // A picture kept from before: given on the thread that asks, inside the
    // request, and there when it returns.
    void keptPictureIsThereAtOnce()
    {
        PooledImageResponse response;
        response.finish(picture(16));
        const std::unique_ptr<QQuickTextureFactory> factory(response.textureFactory());
        QVERIFY(factory);
        QCOMPARE(factory->textureSize(), QSize(16, 16));
    }

    // Qt may drop a response before its thread is done: nothing of it is touched then.
    void responseGoneFirst()
    {
        const PooledImageResponse::Handle late = [] {
            PooledImageResponse response;
            return response.handle();
        }();
        QVERIFY(!late.cancelled());
        late.finish(picture(16)); // no one to give it to
    }
};

QTEST_MAIN(TestPooledImageResponse)
#include "tst_pooledimageresponse.moc"
