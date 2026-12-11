#include "Camera.h"
#include "FbxLoader.h"
#include "Renderer.h"

#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

using namespace ws::models;

namespace {

// The sides of the box a run draws: each triangle's normal, by the axis it is
// most square to, once per side however many triangles that side has.
QStringList sidesOf(const MeshPart& part, const Submesh& submesh)
{
    QSet<QString> sides;
    for (quint32 i = submesh.firstIndex; i + 2 < submesh.firstIndex + submesh.indexCount; i += 3) {
        const QVector3D a = part.vertices[part.indices[i]].position;
        const QVector3D b = part.vertices[part.indices[i + 1]].position;
        const QVector3D c = part.vertices[part.indices[i + 2]].position;
        const QVector3D normal = QVector3D::crossProduct(b - a, c - a);
        const float x = qAbs(normal.x()), y = qAbs(normal.y()), z = qAbs(normal.z());
        const QChar axis = x >= y && x >= z ? u'X' : y >= z ? u'Y' : u'Z';
        const float sign = axis == u'X' ? normal.x() : axis == u'Y' ? normal.y() : normal.z();
        sides.insert((sign > 0 ? QStringLiteral("+") : QStringLiteral("-")) + axis);
    }
    QStringList list(sides.begin(), sides.end());
    list.sort();
    return list;
}

} // namespace

class ModelViewTest : public QObject {
    Q_OBJECT

private slots:
    void loadsCube();
    void reportsBrokenFile();
    void groupsFacesByMaterial();
    void cameraFramesModel();
    void rendersModel();
    void rendersWireframe();
};

void ModelViewTest::loadsCube()
{
    const LoadResult result = loadFbx(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QVERIFY2(result.scene, qPrintable(result.error));
    const ModelScene& scene = *result.scene;
    QCOMPARE(scene.stats.meshes, 1);
    QCOMPARE(scene.stats.triangles, 12);
    QCOMPARE(scene.stats.vertices, 24);
    QVERIFY(scene.stats.materials >= 1);
    QVERIFY(qAbs(scene.boundsMin.x() + 1.0f) < 1e-3f);
    QVERIFY(qAbs(scene.boundsMax.y() - 1.0f) < 1e-3f);
    QVERIFY(qAbs(scene.boundsMax.z() - 1.0f) < 1e-3f);
    QVERIFY(scene.radius() > 1.7f);
    for (const MeshPart& part : scene.parts)
        for (const Vertex& vertex : part.vertices)
            QVERIFY(qAbs(vertex.normal.length() - 1.0f) < 1e-3f);
}

void ModelViewTest::reportsBrokenFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("broken.fbx"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("this is not a model");
    file.close();
    const LoadResult result = loadFbx(path);
    QVERIFY(!result.scene);
    QVERIFY(!result.error.isEmpty());
}

void ModelViewTest::groupsFacesByMaterial()
{
    const LoadResult result = loadFbx(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QVERIFY2(result.scene, qPrintable(result.error));
    const ModelScene& scene = *result.scene;
    QCOMPARE(scene.stats.materials, 2);
    QCOMPARE(int(scene.parts.size()), 1);
    const MeshPart& part = scene.parts.front();
    QCOMPARE(int(part.submeshes.size()), 2);
    // A face of another material between two of this one must not land inside
    // its run: each run is one material's faces, and together they cover every
    // index once.
    quint32 next = 0;
    for (const Submesh& submesh : part.submeshes) {
        QVERIFY(submesh.material >= 0);
        QCOMPARE(submesh.firstIndex, next);
        QCOMPARE(submesh.indexCount % 3u, 0u);
        next += submesh.indexCount;
    }
    QCOMPARE(size_t(next), part.indices.size());
    QCOMPARE(scene.materials[size_t(part.submeshes[0].material)].name, QStringLiteral("Red"));
    QCOMPARE(scene.materials[size_t(part.submeshes[1].material)].name, QStringLiteral("Blue"));
    // cube.fbx's faces in file order: +Z, -Z, -X, +X, +Y, -Y, alternating
    // Red and Blue. The lists are sorted, so '+' comes before '-'.
    QCOMPARE(sidesOf(part, part.submeshes[0]),
        (QStringList { QStringLiteral("+Y"), QStringLiteral("+Z"), QStringLiteral("-X") }));
    QCOMPARE(sidesOf(part, part.submeshes[1]),
        (QStringList { QStringLiteral("+X"), QStringLiteral("-Y"), QStringLiteral("-Z") }));
}

void ModelViewTest::cameraFramesModel()
{
    const LoadResult result = loadFbx(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QVERIFY2(result.scene, qPrintable(result.error));
    Camera camera;
    camera.frame(*result.scene);
    QVERIFY(camera.distance() > result.scene->radius());
    QVERIFY((camera.eye() - camera.center()).length() > 0.0f);
    const QVector3D before = camera.eye();
    camera.orbit(100.0f, 0.0f);
    QVERIFY((camera.eye() - before).length() > 0.0f);
    const float distance = camera.distance();
    camera.zoom(2.0f);
    QVERIFY(camera.distance() < distance);
    const QMatrix4x4 projection = camera.projection(4.0f / 3.0f);
    QVERIFY(!projection.isIdentity());
}

void ModelViewTest::rendersModel()
{
    const LoadResult result = loadFbx(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QVERIFY2(result.scene, qPrintable(result.error));
    Camera camera;
    camera.frame(*result.scene);
    Renderer renderer;
    RenderOptions options;
    options.background = QColor(0, 0, 0);
    options.grid = false;
    options.axes = false;
    const QImage image = renderer.render(result.scene, camera, QSize(240, 180), options);
    QVERIFY2(!image.isNull(), qPrintable(renderer.lastError()));
    QCOMPARE(image.size(), QSize(240, 180));
    int lit = 0, red = 0, blue = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qRed(row[x]) + qGreen(row[x]) + qBlue(row[x]) > 30)
                ++lit;
            if (qRed(row[x]) > qBlue(row[x]) + 20)
                ++red;
            if (qBlue(row[x]) > qRed(row[x]) + 20)
                ++blue;
        }
    }
    QVERIFY2(lit > 200, qPrintable(QStringLiteral("only %1 lit pixels").arg(lit)));
    // Both materials' faces are on screen, so neither run was drawn with the
    // other's.
    QVERIFY2(red > 100 && blue > 100,
        qPrintable(QStringLiteral("%1 red and %2 blue pixels").arg(red).arg(blue)));
    const QRgb center = image.pixel(120, 90);
    QVERIFY(qRed(center) + qGreen(center) + qBlue(center) > 30);
}

void ModelViewTest::rendersWireframe()
{
    const LoadResult result = loadFbx(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QVERIFY2(result.scene, qPrintable(result.error));
    Camera camera;
    camera.frame(*result.scene);
    Renderer renderer;
    RenderOptions options;
    options.background = QColor(255, 255, 255);
    options.grid = true;
    options.axes = true;
    options.wireframe = true;
    const QImage image = renderer.render(result.scene, camera, QSize(240, 180), options);
    QVERIFY2(!image.isNull(), qPrintable(renderer.lastError()));
    int marked = 0;
    for (int y = 0; y < image.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qRed(row[x]) < 200 || qGreen(row[x]) < 200 || qBlue(row[x]) < 200)
                ++marked;
        }
    }
    QVERIFY2(marked > 100, qPrintable(QStringLiteral("only %1 marked pixels").arg(marked)));
}

QTEST_GUILESS_MAIN(ModelViewTest)

#include "tst_modelview.moc"
