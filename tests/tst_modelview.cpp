#include "Association.h"
#include "Camera.h"
#include "FbxLoader.h"
#include "Manifest.h"
#include "ModelTool.h"
#include "Renderer.h"
#include "Tga.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <utility>
#include <vector>

#include <windows.h>

using namespace ws::models;
using ws::modelview::Association;
using ws::modelview::ModelTool;

namespace {

using Changes = std::vector<std::pair<QByteArray, QByteArray>>;

const QByteArray kCubeVertices = "a: -1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1";
const QByteArray kDiffuse = "P: \"DiffuseColor\", \"Color\", \"\", \"A\",0.65,0.65,0.65";

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// The cube fixture with parts of its text replaced, one trait per case; empty
// when a part to replace is not there.
QString cubeWith(const QTemporaryDir& dir, const Changes& changes, const QString& name = QStringLiteral("model.fbx"))
{
    QFile fixture(QStringLiteral(WS_MODELVIEW_FIXTURE));
    if (!fixture.open(QIODevice::ReadOnly))
        return {};
    QByteArray text = fixture.readAll();
    for (const auto& [from, to] : changes) {
        if (!text.contains(from))
            return {};
        text.replace(from, to);
    }
    const QString path = dir.filePath(name);
    return writeFile(path, text) ? path : QString();
}

// A cube whose material shows `texture`, a path as some artist's PC had it.
QString texturedCube(const QTemporaryDir& dir, const QByteArray& texture)
{
    return cubeWith(dir,
        {{"\tMaterial: 300000",
             "\tTexture: 400000, \"Texture::skin\", \"\" {\n\t\tType: \"TextureVideoClip\"\n\t\tFileName: \"C:\\artist\\work\\"
                 + texture + "\"\n\t\tRelativeFilename: \"..\\work\\" + texture + "\"\n\t}\n\tMaterial: 300000"},
            {"C: \"OO\",300000,200000", "C: \"OO\",300000,200000\n\tC: \"OP\",400000,300000, \"DiffuseColor\""}});
}

QByteArray tgaHeader(char type, char width, char height, char depth)
{
    QByteArray bytes(18, '\0');
    bytes[2] = type;
    bytes[12] = width;
    bytes[14] = height;
    bytes[16] = depth;
    return bytes;
}

// A 2x2 uncompressed 24-bit TGA of one colour.
QByteArray tga(uchar red, uchar green, uchar blue)
{
    QByteArray bytes = tgaHeader(2, 2, 2, 24);
    for (int i = 0; i < 4; ++i) {
        bytes.append(char(blue));
        bytes.append(char(green));
        bytes.append(char(red));
    }
    return bytes;
}

// Every triangle of a cube, seen from outside, turns the same way: the
// renderer takes that for the front.
int trianglesFacingIn(const ModelScene& scene)
{
    int inward = 0;
    for (const MeshPart& part : scene.parts) {
        for (size_t i = 0; i + 2 < part.indices.size(); i += 3) {
            const Vertex& a = part.vertices[part.indices[i]];
            const Vertex& b = part.vertices[part.indices[i + 1]];
            const Vertex& c = part.vertices[part.indices[i + 2]];
            const QVector3D face = QVector3D::crossProduct(b.position - a.position, c.position - a.position);
            const QVector3D out = (a.position + b.position + c.position) / 3.0f - scene.center();
            if (QVector3D::dotProduct(face, out) <= 0 || QVector3D::dotProduct(a.normal, out) <= 0)
                ++inward;
        }
    }
    return inward;
}

} // namespace

class ModelViewTest : public QObject {
    Q_OBJECT

private slots:
    void loadsCube();
    void reportsBrokenFile();
    void zUpModelStandsUpright();
    void mirroredModelKeepsItsFaces();
    void transparency_data();
    void transparency();
    void findsTextureBesideTheModel();
    void countsMissingTextures();
    void readsPackedTga();
    void materialsTakingTurns();
    void cameraFramesModel();
    void rendersModel();
    void rendersWireframe();
    void eachTabKeepsItsView();
    void aFileMendedIsReadAgain();
    void loadsObj();
    void loadsObjWrittenTheOldWay();
    void objNamesWithSpaces();
    void objSaysWhatIsWrong();
    void opensHereOnlyWhenAsked();
    void windowOpensAndDrawsTheModel();
    void manifestIsTaken();
};

void ModelViewTest::loadsCube()
{
    const LoadResult result = loadFbx(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QVERIFY2(result.scene, qPrintable(result.error));
    const ModelScene& scene = *result.scene;
    QCOMPARE(scene.stats.meshes, 1);
    QCOMPARE(scene.stats.triangles, 12);
    QCOMPARE(scene.stats.vertices, 8); // as the modelling programs count them
    QVERIFY(scene.stats.materials >= 1);
    QVERIFY(qAbs(scene.boundsMin.x() + 1.0f) < 1e-3f);
    QVERIFY(qAbs(scene.boundsMax.y() - 1.0f) < 1e-3f);
    QVERIFY(qAbs(scene.boundsMax.z() - 1.0f) < 1e-3f);
    QVERIFY(scene.radius() > 1.7f);
    for (const MeshPart& part : scene.parts) {
        QCOMPARE(part.vertices.size(), size_t(24)); // four corners a face, each shared by its two triangles
        for (const Vertex& vertex : part.vertices)
            QVERIFY(qAbs(vertex.normal.length() - 1.0f) < 1e-3f);
    }
    QCOMPARE(trianglesFacingIn(scene), 0);
}

void ModelViewTest::reportsBrokenFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("broken.fbx"));
    QVERIFY(writeFile(path, "this is not a model"));
    const LoadResult result = loadFbx(path);
    QVERIFY(!result.scene);
    QVERIFY(!result.error.isEmpty());
}

// 3ds Max and others save Z as up; the model must not lie on its back.
void ModelViewTest::zUpModelStandsUpright()
{
    QTemporaryDir dir;
    const QString path = cubeWith(dir,
        {{"\"UpAxis\", \"int\", \"Integer\", \"\",1", "\"UpAxis\", \"int\", \"Integer\", \"\",2"},
            {"\"FrontAxis\", \"int\", \"Integer\", \"\",2", "\"FrontAxis\", \"int\", \"Integer\", \"\",1"},
            {"\"FrontAxisSign\", \"int\", \"Integer\", \"\",1", "\"FrontAxisSign\", \"int\", \"Integer\", \"\",-1"},
            // 2 wide, 2 deep, 4 tall along Z.
            {kCubeVertices, "a: -1,-1,0,1,-1,0,1,1,0,-1,1,0,-1,-1,4,1,-1,4,1,1,4,-1,1,4"}});
    QVERIFY(!path.isEmpty());
    const LoadResult result = loadFbx(path);
    QVERIFY2(result.scene, qPrintable(result.error));
    const QVector3D size = result.scene->boundsMax - result.scene->boundsMin;
    QVERIFY2(qAbs(size.y() - 4.0f) < 1e-3f, qPrintable(QStringLiteral("height %1").arg(size.y())));
    QVERIFY(qAbs(size.z() - 2.0f) < 1e-3f);
    QCOMPARE(trianglesFacingIn(*result.scene), 0);
}

void ModelViewTest::mirroredModelKeepsItsFaces()
{
    QTemporaryDir dir;
    const QString path = cubeWith(dir,
        {{"\"Lcl Scaling\", \"Lcl Scaling\", \"\", \"A\",1,1,1", "\"Lcl Scaling\", \"Lcl Scaling\", \"\", \"A\",-1,1,1"}});
    QVERIFY(!path.isEmpty());
    const LoadResult result = loadFbx(path);
    QVERIFY2(result.scene, qPrintable(result.error));
    QCOMPARE(trianglesFacingIn(*result.scene), 0);
}

void ModelViewTest::transparency_data()
{
    QTest::addColumn<QByteArray>("properties");
    QTest::addColumn<float>("opacity");
    // Several exporters write a factor of 1 beside a black transparent
    // colour for a solid material: it must not vanish.
    QTest::newRow("factor 1, black colour") << QByteArray(
        "\n\t\t\tP: \"TransparencyFactor\", \"Number\", \"\", \"A\",1"
        "\n\t\t\tP: \"TransparentColor\", \"Color\", \"\", \"A\",0,0,0") << 1.0f;
    QTest::newRow("factor 1 alone") << QByteArray("\n\t\t\tP: \"TransparencyFactor\", \"Number\", \"\", \"A\",1") << 1.0f;
    QTest::newRow("half") << QByteArray(
        "\n\t\t\tP: \"TransparencyFactor\", \"Number\", \"\", \"A\",0.5"
        "\n\t\t\tP: \"TransparentColor\", \"Color\", \"\", \"A\",1,1,1") << 0.5f;
    QTest::newRow("opacity given") << QByteArray(
        "\n\t\t\tP: \"TransparencyFactor\", \"Number\", \"\", \"A\",1"
        "\n\t\t\tP: \"Opacity\", \"double\", \"Number\", \"\",0.25") << 0.25f;
}

void ModelViewTest::transparency()
{
    QFETCH(QByteArray, properties);
    QFETCH(float, opacity);
    QTemporaryDir dir;
    const QString path = cubeWith(dir, {{kDiffuse, kDiffuse + properties}});
    QVERIFY(!path.isEmpty());
    const LoadResult result = loadFbx(path);
    QVERIFY2(result.scene, qPrintable(result.error));
    QCOMPARE(result.scene->materials.size(), size_t(1));
    QCOMPARE(result.scene->materials.front().opacity, opacity);
}

// The file names a texture by a path on the PC that exported it; the picture
// lies beside the model, and is a TGA, as game assets often are.
void ModelViewTest::findsTextureBesideTheModel()
{
    QTemporaryDir dir;
    const QString path = texturedCube(dir, "skin.tga");
    QVERIFY(!path.isEmpty());
    QVERIFY(writeFile(dir.filePath(QStringLiteral("skin.tga")), tga(200, 40, 10)));
    const LoadResult result = loadFbx(path);
    QVERIFY2(result.scene, qPrintable(result.error));
    QCOMPARE(result.scene->textures.size(), size_t(1));
    QCOMPARE(result.scene->textures.front().pixelColor(1, 1), QColor(200, 40, 10));
    QCOMPARE(result.scene->stats.missingTextures, 0);
}

void ModelViewTest::countsMissingTextures()
{
    QTemporaryDir dir;
    const QString path = texturedCube(dir, "gone.png");
    QVERIFY(!path.isEmpty());
    const LoadResult result = loadFbx(path);
    QVERIFY2(result.scene, qPrintable(result.error));
    QVERIFY(result.scene->textures.empty());
    QCOMPARE(result.scene->stats.missingTextures, 1);
}

void ModelViewTest::readsPackedTga()
{
    // 4x1: a run of two red pixels, then two as they are (blue, green).
    QByteArray bytes = tgaHeader(10, 4, 1, 24);
    bytes += QByteArray::fromHex("81" "0000ff" "01" "ff0000" "00ff00");
    const QImage image = readTga(bytes);
    QCOMPARE(image.size(), QSize(4, 1));
    QCOMPARE(image.pixelColor(0, 0), QColor(255, 0, 0));
    QCOMPARE(image.pixelColor(1, 0), QColor(255, 0, 0));
    QCOMPARE(image.pixelColor(2, 0), QColor(0, 0, 255));
    QCOMPARE(image.pixelColor(3, 0), QColor(0, 255, 0));
    QVERIFY(readTga(bytes.chopped(2)).isNull()); // cut short
    QVERIFY(readTga("not a picture at all, only words").isNull());
}

// Two materials, taking turns face by face: each must get its own three faces.
void ModelViewTest::materialsTakingTurns()
{
    QTemporaryDir dir;
    const QString path = cubeWith(dir,
        {{"MappingInformationType: \"AllSame\"", "MappingInformationType: \"ByPolygon\""},
            {"Materials: *1 {", "Materials: *6 {"},
            {"\ta: 0", "\ta: 0,1,0,1,0,1"},
            {"\tMaterial: 300000",
                "\tMaterial: 300001, \"Material::Red\", \"\" {\n\t\tProperties70:  {\n\t\t\tP: \"DiffuseColor\", \"Color\", "
                "\"\", \"A\",1,0,0\n\t\t}\n\t}\n\tMaterial: 300000"},
            {"C: \"OO\",300000,200000", "C: \"OO\",300000,200000\n\tC: \"OO\",300001,200000"}});
    QVERIFY(!path.isEmpty());
    const LoadResult result = loadFbx(path);
    QVERIFY2(result.scene, qPrintable(result.error));
    QCOMPARE(result.scene->parts.size(), size_t(1));
    const MeshPart& part = result.scene->parts.front();
    QCOMPARE(part.submeshes.size(), size_t(2));
    quint32 next = 0;
    for (const Submesh& submesh : part.submeshes) {
        QCOMPARE(submesh.firstIndex, next);
        QCOMPARE(submesh.indexCount, quint32(18));
        next += submesh.indexCount;
    }
    QCOMPARE(size_t(next), part.indices.size());
}

void ModelViewTest::cameraFramesModel()
{
    const LoadResult result = loadFbx(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QVERIFY2(result.scene, qPrintable(result.error));
    Camera camera;
    camera.frame(*result.scene);
    QVERIFY(camera.distance() > result.scene->radius());
    const QVector3D home = camera.eye();
    camera.orbit(100.0f, 0.0f);
    QVERIFY((camera.eye() - home).length() > 0.0f);
    const float distance = camera.distance();
    camera.zoom(2.0f);
    QVERIFY(camera.distance() < distance);
    camera.pan(30.0f, 10.0f, 600.0f);
    camera.reset();
    QCOMPARE(camera.eye(), home);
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
    int lit = 0;
    int softened = 0; // outline pixels partly the background's: antialiasing
    for (int y = 1; y < image.height() - 1; ++y) {
        for (int x = 1; x < image.width() - 1; ++x) {
            const int grey = qGray(image.pixel(x, y));
            if (grey <= 2)
                continue;
            ++lit;
            bool outline = false;
            int brightest = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int around = qGray(image.pixel(x + dx, y + dy));
                    outline = outline || around <= 2;
                    brightest = qMax(brightest, around);
                }
            }
            if (outline && grey < brightest * 3 / 4)
                ++softened;
        }
    }
    QVERIFY2(lit > 200, qPrintable(QStringLiteral("only %1 lit pixels").arg(lit)));
    QVERIFY(qGray(image.pixel(120, 90)) > 10);
    QVERIFY2(softened > 40, qPrintable(QStringLiteral("only %1 softened outline pixels").arg(softened)));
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
    options.wireframe = true;
    const QImage image = renderer.render(result.scene, camera, QSize(240, 180), options);
    QVERIFY2(!image.isNull(), qPrintable(renderer.lastError()));
    int marked = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qGray(image.pixel(x, y)) < 200)
                ++marked;
        }
    }
    QVERIFY2(marked > 100, qPrintable(QStringLiteral("only %1 marked pixels").arg(marked)));
}

void ModelViewTest::eachTabKeepsItsView()
{
    QTemporaryDir dir;
    const QString second = cubeWith(dir, {});
    ModelTool tool;
    tool.openPath(QStringLiteral(WS_MODELVIEW_FIXTURE));
    QTRY_VERIFY(tool.hasModel());
    tool.camera()->orbit(120, 0);
    const QVector3D turned = tool.camera()->eye();
    tool.openPath(second);
    QTRY_VERIFY(tool.hasModel() && !tool.loading());
    QCOMPARE(tool.tabs().size(), 2);
    tool.nextTab(1);
    QCOMPARE(tool.currentIndex(), 0);
    QCOMPARE(tool.camera()->eye(), turned);
    tool.openPath(second); // open already: its tab, not a third
    QCOMPARE(tool.tabs().size(), 2);
    QCOMPARE(tool.currentIndex(), 1);
    tool.closeTab(0);
    QCOMPARE(tool.currentIndex(), 0);
    QCOMPARE(tool.fileName(), QStringLiteral("model.fbx"));
    tool.closeAll();
    QCOMPARE(tool.currentIndex(), -1);
    QVERIFY(!tool.camera());
}

void ModelViewTest::aFileMendedIsReadAgain()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("model.fbx"));
    QVERIFY(writeFile(path, "half exported"));
    ModelTool tool;
    tool.openPath(path);
    QTRY_VERIFY(!tool.loading());
    QVERIFY(!tool.error().isEmpty());
    QVERIFY(!cubeWith(dir, {}).isEmpty());
    tool.openPath(path);
    QTRY_VERIFY(tool.hasModel());
    QVERIFY(tool.error().isEmpty());
    QCOMPARE(tool.tabs().size(), 1);
}

// A cube as OBJ exporters write it: quads, a .mtl beside it, its texture too.
void ModelViewTest::loadsObj()
{
    QTemporaryDir dir;
    const QString obj = dir.filePath(QStringLiteral("cube.obj"));
    QVERIFY(writeFile(obj,
        "mtllib cube.mtl\n"
        "o cube\n"
        "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
        "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
        "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
        "usemtl skin\n"
        "f 5/1 6/2 7/3 8/4 # a comment after the face\n"
        "f 1/1 4/2 3/3 2/4\n"
        "f 2/1 3/2 7/3 6/4\n"
        "f 1/1 5/2 8/3 4/4\n"
        "f 4/1 8/2 7/3 3/4\n"
        "f 1/1 2/2 6/3 5/4\n"));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("cube.mtl")),
        "newmtl skin\nKd 0.65 0.65 0.65\nd 1\nmap_Kd -s 1 1 1 -bm 0.5 skin.tga\n"));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("skin.tga")), tga(200, 40, 10)));
    const LoadResult result = loadModel(obj);
    QVERIFY2(result.scene, qPrintable(result.error));
    const ModelScene& scene = *result.scene;
    QCOMPARE(scene.stats.meshes, 1);
    QCOMPARE(scene.stats.triangles, 12);
    QCOMPARE(scene.stats.vertices, 8); // the v lines, as the file has them
    QCOMPARE(scene.stats.materials, 1);
    QCOMPARE(scene.stats.textures, 1);
    QCOMPARE(scene.stats.missingTextures, 0);
    QCOMPARE(scene.materials.front().opacity, 1.0f);
    QVERIFY(qAbs(scene.materials.front().baseColor.x() - 0.65f) < 1e-3f);
    QCOMPARE(scene.textures.front().pixelColor(1, 1), QColor(200, 40, 10));
    QVERIFY(qAbs(scene.boundsMin.x() + 1.0f) < 1e-3f);
    QVERIFY(qAbs(scene.boundsMax.z() - 1.0f) < 1e-3f);
    // No normals in the file: each face has its own, facing out.
    QCOMPARE(trianglesFacingIn(scene), 0);
}

// Faces counted back from the end, no normals, no uvs, nothing beside it.
void ModelViewTest::loadsObjWrittenTheOldWay()
{
    QTemporaryDir dir;
    const QString obj = dir.filePath(QStringLiteral("quad.obj"));
    QVERIFY(writeFile(obj, "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf -4 -3 -2 -1\n"));
    const LoadResult result = loadModel(obj);
    QVERIFY2(result.scene, qPrintable(result.error));
    const ModelScene& scene = *result.scene;
    QCOMPARE(scene.stats.triangles, 2);
    QCOMPARE(scene.stats.vertices, 4);
    QCOMPARE(scene.stats.meshes, 1);
    QCOMPARE(scene.stats.textures, 0);
    QVERIFY(qAbs(scene.boundsMax.x() - 1.0f) < 1e-3f);
    QVERIFY(qAbs(scene.boundsMax.y() - 1.0f) < 1e-3f);
    for (const MeshPart& part : scene.parts) {
        for (const Vertex& vertex : part.vertices)
            QVERIFY(qAbs(vertex.normal.z() - 1.0f) < 1e-3f);
    }
}

// 3ds Max names materials "01 - Default", and a file may be saved as
// "my model.mtl": the whole of each is the name.
void ModelViewTest::objNamesWithSpaces()
{
    QTemporaryDir dir;
    const QString obj = dir.filePath(QStringLiteral("two.obj"));
    QVERIFY(writeFile(obj,
        "mtllib my model.mtl\n"
        "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
        "usemtl 01 - Default\nf 1 2 3\n"
        "usemtl 02 - Default\nf 1 3 4\n"));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("my model.mtl")),
        "newmtl 01 - Default\nKd 1 0 0\nnewmtl 02 - Default\nKd 0 1 0\n"));
    const LoadResult result = loadModel(obj);
    QVERIFY2(result.scene, qPrintable(result.error));
    QCOMPARE(result.scene->stats.materials, 2);
    QCOMPARE(result.scene->materials.at(0).baseColor, QVector3D(1, 0, 0));
    QCOMPARE(result.scene->materials.at(1).baseColor, QVector3D(0, 1, 0));
}

void ModelViewTest::objSaysWhatIsWrong()
{
    QTemporaryDir dir;
    const QString empty = dir.filePath(QStringLiteral("empty.obj"));
    QVERIFY(writeFile(empty, QByteArray()));
    const LoadResult blank = loadModel(empty);
    QVERIFY(!blank.scene);
    QVERIFY(!blank.error.isEmpty());

    const QString words = dir.filePath(QStringLiteral("words.obj"));
    QVERIFY(writeFile(words, "this is not a model"));
    const LoadResult wrong = loadModel(words);
    QVERIFY(!wrong.scene);
    QVERIFY(!wrong.error.isEmpty());

    const QString noFaces = dir.filePath(QStringLiteral("points.obj"));
    QVERIFY(writeFile(noFaces, "v 0 0 0\nv 1 0 0\nv 1 1 0\n"));
    const LoadResult points = loadModel(noFaces);
    QVERIFY(!points.scene);
    QVERIFY(!points.error.isEmpty());
}

// In a registry key of the test's own, never the user's file types.
void ModelViewTest::opensHereOnlyWhenAsked()
{
    const QString parent = QStringLiteral("Software\\WinShunTests");
    const QString own = parent + QStringLiteral("\\modelview-%1").arg(QCoreApplication::applicationPid());
    const auto cleanup = qScopeGuard([&] {
        ::RegDeleteTreeW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(own.utf16()));
        ::RegDeleteKeyW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(parent.utf16())); // only when empty
    });
    const auto text = [](const QString& key, const QString& name = QString()) {
        wchar_t buffer[4096] = {};
        DWORD bytes = sizeof(buffer);
        if (::RegGetValueW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(key.utf16()),
                name.isEmpty() ? nullptr : reinterpret_cast<LPCWSTR>(name.utf16()), RRF_RT_REG_SZ, nullptr, buffer,
                &bytes)
            != ERROR_SUCCESS)
            return QString();
        return QString::fromWCharArray(buffer);
    };
    const auto missing = [](const QString& key) {
        HKEY found = nullptr;
        const LSTATUS opened = ::RegOpenKeyExW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(key.utf16()), 0,
            KEY_QUERY_VALUE, &found);
        if (found)
            ::RegCloseKey(found);
        return opened == ERROR_FILE_NOT_FOUND;
    };
    const QString classes = own + QStringLiteral("\\Classes");
    const QString fileExts = own + QStringLiteral("\\FileExts");
    const auto extension = [&](const QString& suffix) { return classes + QStringLiteral("\\.") + suffix; };
    const auto verb = [&](const QString& suffix) {
        return classes + QStringLiteral("\\SystemFileAssociations\\.") + suffix
            + QStringLiteral("\\shell\\WinShun.PreviewModel");
    };
    const QStringList suffixes {QStringLiteral("fbx"), QStringLiteral("obj")};
    const QString arguments = QStringLiteral("--app-dir \"C:\\Program Files\\WinShun\"");

    // Starting the plugin writes nothing: the switch in the window does.
    const Association here(QCoreApplication::applicationFilePath(), classes, fileExts);
    here.refresh(arguments);
    QVERIFY(!here.isSet());
    for (const QString& suffix : suffixes) {
        QVERIFY(missing(extension(suffix)));
        QVERIFY(missing(verb(suffix)));
    }
    QVERIFY(here.set(arguments));
    QVERIFY(here.isSet());
    QCOMPARE(text(extension(QStringLiteral("fbx"))), QStringLiteral("WinShun.FbxModel"));
    QCOMPARE(text(extension(QStringLiteral("obj"))), QStringLiteral("WinShun.ObjModel"));
    for (const QString& suffix : suffixes) {
        QVERIFY(!text(verb(suffix), QStringLiteral("MUIVerb")).isEmpty());
        QCOMPARE(text(verb(suffix), QStringLiteral("MultiSelectModel")), QStringLiteral("Document"));
        QVERIFY(text(verb(suffix) + QStringLiteral("\\command")).endsWith(QStringLiteral("\"%1\"")));
    }

    // Switched on before .obj was taken (1.0.4): the next start adds it.
    ::RegDeleteTreeW(HKEY_CURRENT_USER,
        reinterpret_cast<LPCWSTR>((classes + QStringLiteral("\\WinShun.ObjModel")).utf16()));
    QVERIFY(!here.isSet());
    here.refresh(arguments);
    QVERIFY(here.isSet());

    // A default the user picked elsewhere is Windows' to keep: only the menu
    // item comes in for that kind, not the default program.
    here.clear();
    QVERIFY(!here.isSet());
    const QString choice = fileExts + QStringLiteral("\\.fbx\\UserChoice");
    HKEY key = nullptr;
    QCOMPARE(::RegCreateKeyExW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(choice.utf16()), 0, nullptr, 0,
                 KEY_SET_VALUE, nullptr, &key, nullptr),
        LSTATUS(ERROR_SUCCESS));
    ::RegCloseKey(key);
    QVERIFY(here.set(arguments));
    QVERIFY(here.isSet());
    QVERIFY(text(extension(QStringLiteral("fbx"))).isEmpty());
    QCOMPARE(text(extension(QStringLiteral("obj"))), QStringLiteral("WinShun.ObjModel"));
    QVERIFY(!text(verb(QStringLiteral("fbx")), QStringLiteral("MUIVerb")).isEmpty());
    ::RegDeleteTreeW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(choice.utf16()));

    // Another copy that is still there is not taken over by starting.
    const Association other(QStringLiteral("C:\\Windows\\notepad.exe"), classes, fileExts);
    QVERIFY(!other.isSet());
    other.refresh(arguments);
    QVERIFY(here.isSet());

    // One whose program is gone is taken over.
    const Association gone(QStringLiteral("C:\\no\\such\\WinShunModels.exe"), classes, fileExts);
    QVERIFY(gone.set(arguments));
    here.refresh(arguments);
    QVERIFY(here.isSet());

    // The switch takes back everything it wrote, and only that.
    here.clear();
    QVERIFY(!here.isSet());
    for (const QString& suffix : suffixes) {
        QVERIFY(missing(extension(suffix)));
        QVERIFY(missing(verb(suffix)));
    }
    QVERIFY(missing(classes + QStringLiteral("\\WinShun.FbxModel")));
    QVERIFY(missing(classes + QStringLiteral("\\WinShun.ObjModel")));
    QVERIFY(missing(classes + QStringLiteral("\\SystemFileAssociations")));
    QVERIFY(missing(classes + QStringLiteral("\\Applications")));
}

// The built plugin, as Win顺 would start it: a QML type or file missing from
// its module only shows here.
void ModelViewTest::windowOpensAndDrawsTheModel()
{
    QTemporaryDir out;
    QProcess plugin;
    plugin.start(QStringLiteral(WS_MODELS_EXE),
        {QStringLiteral("--preview-models"), QStringLiteral("--app-dir"), QStringLiteral(WS_MODELS_APP_DIR),
            QStringLiteral("--input"), QStringLiteral(WS_MODELVIEW_FIXTURE), QStringLiteral("--output"), out.path(),
            QStringLiteral("--locale"), QStringLiteral("zh"), QStringLiteral("--theme"), QStringLiteral("light")});
    QVERIFY(plugin.waitForFinished(90000));
    const QByteArray said = plugin.readAllStandardError();
    QVERIFY2(plugin.exitStatus() == QProcess::NormalExit && plugin.exitCode() == 0, said.constData());
    QFile file(out.filePath(QStringLiteral("report.json")));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject report = QJsonDocument::fromJson(file.readAll()).object();
    QVERIFY(report.value(QStringLiteral("hasModel")).toBool());
    QCOMPARE(report.value(QStringLiteral("renderFailure")).toString(), QString());
    QVERIFY2(!said.contains("qrc:/"), said.constData()); // no QML warnings either
}

void ModelViewTest::manifestIsTaken()
{
    QFile file(QStringLiteral(WS_MODELS_MANIFEST));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString error;
    const std::optional<ws::plugin::Manifest> manifest = ws::plugin::Manifest::parse(file.readAll(), &error);
    QVERIFY2(manifest, qPrintable(error));
    QCOMPARE(manifest->id, QStringLiteral("winshun.models"));
    QVERIFY(manifest->resident());
}

QTEST_GUILESS_MAIN(ModelViewTest)

#include "tst_modelview.moc"
