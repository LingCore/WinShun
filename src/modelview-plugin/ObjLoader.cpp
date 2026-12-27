#include "ObjLoader.h"

#include "Tga.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QStringDecoder>
#include <QStringList>
#include <QVector2D>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::models {

namespace {

// As with FBX: a preview does not need an 8K skin.
constexpr int kLargestTexture = 4096;

QString readText(const QByteArray& bytes)
{
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = utf8.decode(bytes);
    if (!utf8.hasError())
        return text;
    // Older exporters wrote file names in the ANSI code page of their PC.
    QStringDecoder local(QStringDecoder::System, QStringDecoder::Flag::Stateless);
    return local.decode(bytes);
}

QImage decodeImage(const QByteArray& bytes)
{
    const QImage image = QImage::fromData(bytes);
    return image.isNull() ? readTga(bytes) : image;
}

bool number(QStringView token, float& out)
{
    bool ok = false;
    const float value = token.toFloat(&ok);
    if (ok && std::isfinite(value)) // "nan" would leave the camera nowhere
        out = value;
    return ok;
}

// OBJ counts from 1; a negative number counts back from the end.
int objIndex(QStringView token, int count)
{
    bool ok = false;
    const int given = token.toInt(&ok);
    if (!ok || given == 0)
        return -1;
    const int index = given > 0 ? given - 1 : count + given;
    return index >= 0 && index < count ? index : -1;
}

void eachToken(QStringView line, const auto& take)
{
    qsizetype i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i].isSpace())
            ++i;
        const qsizetype start = i;
        while (i < line.size() && !line[i].isSpace())
            ++i;
        if (i > start) {
            if (line[start] == u'#')
                return;
            take(line.mid(start, i - start));
        }
    }
}

struct Mtl {
    QVector3D color {0.8f, 0.8f, 0.8f};
    float opacity = 1.0f;
    QString map;
};

// `map_Kd -s 1 1 1 -bm 0.5 skin.png`: the options go, the file stays.
QString mapFile(QStringView args)
{
    static const QSet<QStringView> oneArg {u"-blendu"_sv, u"-blendv"_sv, u"-bm"_sv, u"-boost"_sv, u"-cc"_sv,
        u"-clamp"_sv, u"-imfchan"_sv, u"-texres"_sv, u"-type"_sv};
    static const QSet<QStringView> threeArgs {u"-mm"_sv, u"-o"_sv, u"-s"_sv, u"-t"_sv};
    QStringList words;
    eachToken(args, [&](QStringView token) { words << token.toString(); });
    qsizetype i = 0;
    while (i < words.size() && words[i].startsWith(u'-')) {
        if (threeArgs.contains(QStringView(words[i])))
            i += 4;
        else if (oneArg.contains(QStringView(words[i])))
            i += 2;
        else
            ++i;
    }
    return i < words.size() ? words.mid(i).join(u' ') : QString();
}

void readMtl(const QString& path, QHash<QString, Mtl>& library)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
        return;
    const QString text = readText(file.readAll());
    Mtl* current = nullptr;
    QStringView rest = text;
    while (!rest.isEmpty()) {
        qsizetype end = rest.indexOf(u'\n');
        if (end < 0)
            end = rest.size();
        QStringView line = rest.left(end);
        rest = rest.mid(end + 1);
        if (!line.isEmpty() && line.back() == u'\r')
            line.chop(1);
        qsizetype i = 0;
        while (i < line.size() && line[i].isSpace())
            ++i;
        if (i == line.size() || line[i] == u'#')
            continue;
        const qsizetype start = i;
        while (i < line.size() && !line[i].isSpace())
            ++i;
        const QStringView command = line.mid(start, i - start);
        const QStringView args = line.mid(i);
        if (command == u"newmtl"_sv) {
            current = &library[args.trimmed().toString()]; // "01 - Default", '#' and all
        } else if (!current) {
            continue;
        } else if (command == u"Kd"_sv) {
            float rgb[3] = {0.8f, 0.8f, 0.8f};
            int n = 0;
            eachToken(args, [&](QStringView token) {
                if (n < 3)
                    number(token, rgb[n]);
                ++n;
            });
            current->color = QVector3D(std::clamp(rgb[0], 0.0f, 1.0f), std::clamp(rgb[1], 0.0f, 1.0f),
                std::clamp(rgb[2], 0.0f, 1.0f));
        } else if (command == u"d"_sv) {
            float value = 1.0f;
            eachToken(args, [&](QStringView token) { number(token, value); });
            current->opacity = std::clamp(value, 0.0f, 1.0f);
        } else if (command == u"Tr"_sv) {
            float value = 0.0f;
            eachToken(args, [&](QStringView token) { number(token, value); });
            current->opacity = std::clamp(1.0f - value, 0.0f, 1.0f);
        } else if (command == u"map_Kd"_sv) {
            current->map = mapFile(args);
        }
    }
}

// The materials and textures used, each one read and added once.
class Catalog {
public:
    Catalog(ModelScene& scene, QString modelPath, const QHash<QString, Mtl>& library)
        : m_scene(scene)
        , m_modelPath(std::move(modelPath))
        , m_library(library)
    {
    }

    int material(const QString& name)
    {
        const auto found = m_materials.constFind(name);
        if (found != m_materials.cend())
            return *found;
        const Mtl source = m_library.value(name);
        Material out;
        out.baseColor = source.color;
        // Nothing at all to see is a slip of the export, not what to preview.
        out.opacity = source.opacity < 0.05f ? 1.0f : source.opacity;
        if (!source.map.isEmpty())
            out.texture = texture(source.map);
        const int index = int(m_scene.materials.size());
        m_scene.materials.push_back(out);
        m_materials.insert(name, index);
        return index;
    }

private:
    int texture(const QString& given)
    {
        const auto found = m_textures.constFind(given);
        if (found != m_textures.cend())
            return *found;
        QImage image;
        for (const QString& path : candidates(given)) {
            QFile file(path);
            if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
                continue;
            image = decodeImage(file.readAll());
            if (!image.isNull())
                break;
        }
        int index = -1;
        if (image.isNull()) {
            ++m_scene.stats.missingTextures;
        } else {
            if (image.width() > kLargestTexture || image.height() > kLargestTexture)
                image = image.scaled(kLargestTexture, kLargestTexture, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            index = int(m_scene.textures.size());
            m_scene.textures.push_back(std::move(image));
        }
        m_textures.insert(given, index);
        return index;
    }

    QStringList candidates(const QString& given) const
    {
        const QFileInfo model(m_modelPath);
        const QDir folder = model.dir();
        const QString normal = QDir::fromNativeSeparators(given);
        const bool absolute = QFileInfo(normal).isAbsolute();
        QStringList all;
        if (!absolute)
            all << folder.filePath(normal);
        const QString file = normal.section(u'/', -1);
        for (const QString& place : {QString(), u"textures/"_s, model.completeBaseName() + u".fbm/"_s})
            all << folder.filePath(place + file);
        // As for FBX, a full path from another PC comes last: it may be a
        // network share that takes long to say no.
        if (absolute)
            all << normal;
        all.removeDuplicates();
        return all;
    }

    ModelScene& m_scene;
    const QString m_modelPath;
    const QHash<QString, Mtl>& m_library;
    QHash<QString, int> m_materials;
    QHash<QString, int> m_textures;
};

struct Corner {
    int position = -1;
    int uv = -1;
    int normal = -1;
    bool operator==(const Corner&) const = default;
};

struct CornerHash {
    size_t operator()(const Corner& c) const noexcept
    {
        return size_t(c.position) * 7u + size_t(c.uv) * 31u + size_t(c.normal) * 127u;
    }
};

QString tooBig()
{
    return QCoreApplication::translate("ObjLoader", "模型太大，内存放不下");
}

} // namespace

LoadResult loadObj(const QString& path)
{
    LoadResult result;
    QByteArray bytes;
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            result.error = QCoreApplication::translate("ObjLoader", "无法读取文件：%1").arg(file.errorString());
            return result;
        }
        bytes = file.readAll();
        if (bytes.isEmpty()) {
            result.error = QCoreApplication::translate("ObjLoader", "文件是空的");
            return result;
        }
    }
    try {
        const QString text = readText(bytes);
        std::vector<QVector3D> positions;
        std::vector<QVector2D> uvs;
        std::vector<QVector3D> normals;
        QHash<QString, Mtl> library;
        QString currentMaterial;
        int objects = 0;

        auto scene = std::make_shared<ModelScene>();
        constexpr float far = std::numeric_limits<float>::max();
        scene->boundsMin = QVector3D(far, far, far);
        scene->boundsMax = QVector3D(-far, -far, -far);
        Catalog catalog(*scene, path, library);
        MeshPart part;
        std::unordered_map<Corner, quint32, CornerHash> seen;
        std::vector<Corner> corners; // reuse the polygon buffer across faces

        const auto vertexOf = [&](const Corner& c, const QVector3D& faceNormal) {
            // Without normals in the file each face has its own: such corners
            // are not the same point for the card, and are left unshared.
            const quint32 index = quint32(part.vertices.size());
            if (c.normal >= 0) {
                const auto [it, inserted] = seen.try_emplace(c, index);
                if (!inserted)
                    return it->second;
            }
            Vertex vertex;
            vertex.position = positions[size_t(c.position)];
            vertex.normal = c.normal >= 0 ? normals[size_t(c.normal)] : faceNormal;
            if (vertex.normal.isNull()) // left empty by the file: the face's own
                vertex.normal = faceNormal;
            if (c.uv >= 0)
                vertex.uv = uvs[size_t(c.uv)];
            part.vertices.push_back(vertex);
            scene->boundsMin = QVector3D(std::min(scene->boundsMin.x(), vertex.position.x()),
                std::min(scene->boundsMin.y(), vertex.position.y()),
                std::min(scene->boundsMin.z(), vertex.position.z()));
            scene->boundsMax = QVector3D(std::max(scene->boundsMax.x(), vertex.position.x()),
                std::max(scene->boundsMax.y(), vertex.position.y()),
                std::max(scene->boundsMax.z(), vertex.position.z()));
            return index;
        };

        QStringView rest = text;
        while (!rest.isEmpty()) {
            qsizetype end = rest.indexOf(u'\n');
            if (end < 0)
                end = rest.size();
            QStringView line = rest.left(end);
            rest = rest.mid(end + 1);
            if (!line.isEmpty() && line.back() == u'\r')
                line.chop(1);
            qsizetype i = 0;
            while (i < line.size() && line[i].isSpace())
                ++i;
            if (i == line.size() || line[i] == u'#')
                continue;
            const qsizetype start = i;
            while (i < line.size() && !line[i].isSpace())
                ++i;
            const QStringView command = line.mid(start, i - start);
            const QStringView args = line.mid(i);
            if (command == u"v"_sv) {
                float xyz[3] = {};
                int n = 0;
                eachToken(args, [&](QStringView token) {
                    if (n < 3)
                        number(token, xyz[n]);
                    ++n;
                });
                if (n >= 3)
                    positions.emplace_back(xyz[0], xyz[1], xyz[2]);
            } else if (command == u"vt"_sv) {
                float uv[2] = {};
                int n = 0;
                eachToken(args, [&](QStringView token) {
                    if (n < 2)
                        number(token, uv[n]);
                    ++n;
                });
                if (n >= 1)
                    uvs.emplace_back(uv[0], uv[1]);
            } else if (command == u"vn"_sv) {
                float xyz[3] = {};
                int n = 0;
                eachToken(args, [&](QStringView token) {
                    if (n < 3)
                        number(token, xyz[n]);
                    ++n;
                });
                if (n >= 3)
                    normals.emplace_back(QVector3D(xyz[0], xyz[1], xyz[2]).normalized());
            } else if (command == u"mtllib"_sv) {
                const QDir folder = QFileInfo(path).dir();
                const auto at = [&](QStringView name) {
                    const QString given = QDir::fromNativeSeparators(name.toString());
                    return QFileInfo(given).isAbsolute() ? given : folder.filePath(given);
                };
                // One file whose name has spaces, else several files.
                if (const QString whole = at(args.trimmed()); QFileInfo(whole).isFile())
                    readMtl(whole, library);
                else
                    eachToken(args, [&](QStringView token) { readMtl(at(token), library); });
            } else if (command == u"usemtl"_sv) {
                currentMaterial = args.trimmed().toString();
            } else if (command == u"o"_sv) {
                ++objects;
            } else if (command == u"f"_sv) {
                corners.clear();
                bool usable = true;
                eachToken(args, [&](QStringView token) {
                    if (!usable)
                        return;
                    const qsizetype first = token.indexOf(u'/');
                    const QStringView position = first < 0 ? token : token.left(first);
                    Corner corner;
                    corner.position = objIndex(position, int(positions.size()));
                    if (corner.position < 0) {
                        usable = false;
                        return;
                    }
                    if (first >= 0) {
                        const QStringView afterPosition = token.mid(first + 1);
                        const qsizetype second = afterPosition.indexOf(u'/');
                        const QStringView uv = second < 0 ? afterPosition : afterPosition.left(second);
                        if (!uv.isEmpty())
                            corner.uv = objIndex(uv, int(uvs.size()));
                        if (second >= 0) {
                            const QStringView normal = afterPosition.mid(second + 1);
                            if (!normal.isEmpty())
                                corner.normal = objIndex(normal, int(normals.size()));
                        }
                    }
                    corners.push_back(corner);
                });
                if (!usable || corners.size() < 3)
                    continue;
                const int material = catalog.material(currentMaterial);
                if (part.submeshes.empty() || part.submeshes.back().material != material)
                    part.submeshes.push_back({material, quint32(part.indices.size()), 0});
                for (size_t t = 1; t + 1 < corners.size(); ++t) {
                    const QVector3D& a = positions[size_t(corners[0].position)];
                    const QVector3D& b = positions[size_t(corners[t].position)];
                    const QVector3D& c = positions[size_t(corners[t + 1].position)];
                    const QVector3D faceNormal = QVector3D::normal(a, b, c);
                    for (const Corner& corner : {corners[0], corners[t], corners[t + 1]})
                        part.indices.push_back(vertexOf(corner, faceNormal));
                    part.submeshes.back().indexCount += 3;
                }
            }
        }

        if (positions.empty()) {
            result.error = QCoreApplication::translate("ObjLoader", "不是有效的 OBJ 文件");
            return result;
        }
        if (part.indices.empty()) {
            result.error = QCoreApplication::translate("ObjLoader", "文件里没有可显示的模型");
            return result;
        }
        scene->stats.vertices = int(positions.size());
        scene->stats.triangles = int(part.indices.size() / 3);
        scene->stats.meshes = std::max(1, objects);
        scene->stats.materials = int(scene->materials.size());
        scene->stats.textures = int(scene->textures.size());
        scene->parts.push_back(std::move(part));
        result.scene = std::move(scene);
    } catch (const std::bad_alloc&) {
        result.error = tooBig();
    }
    return result;
}

} // namespace ws::models
