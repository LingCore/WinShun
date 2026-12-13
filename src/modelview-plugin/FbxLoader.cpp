#include "FbxLoader.h"

#include "ObjLoader.h"
#include "Tga.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMatrix4x4>

#include <algorithm>
#include <limits>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ufbx.h"

using namespace Qt::StringLiterals;

namespace ws::models {

namespace {

// Bigger ones are made smaller: a preview does not need an 8K skin, and each
// costs its pixels twice (here and on the graphics card).
constexpr int kLargestTexture = 4096;

QVector3D toVector(const ufbx_vec3& v)
{
    return QVector3D(float(v.x), float(v.y), float(v.z));
}

QMatrix4x4 toMatrix(const ufbx_matrix& m)
{
    return QMatrix4x4(float(m.m00), float(m.m01), float(m.m02), float(m.m03), //
        float(m.m10), float(m.m11), float(m.m12), float(m.m13), //
        float(m.m20), float(m.m21), float(m.m22), float(m.m23), //
        0, 0, 0, 1);
}

QString text(const ufbx_string& s)
{
    return QString::fromUtf8(s.data, qsizetype(s.length));
}

QImage decode(const QByteArray& bytes)
{
    const QImage image = QImage::fromData(bytes);
    return image.isNull() ? readTga(bytes) : image;
}

// Where a picture may be: as the file names it beside the model; by its name
// alone in the usual places beside the model (most files were exported on
// another PC); and only then the full path written in it, which may be a
// network share that takes long to say no.
QStringList textureCandidates(const ufbx_texture* texture, const QString& modelPath)
{
    const QFileInfo model(modelPath);
    const QDir folder = model.dir();
    const QStringList places {QString(), u"textures/"_s, model.completeBaseName() + u".fbm/"_s, u"../textures/"_s};
    QStringList relative;
    QStringList byName;
    QStringList recorded;
    for (const ufbx_string* name : {&texture->relative_filename, &texture->filename, &texture->absolute_filename}) {
        const QString given = QDir::fromNativeSeparators(text(*name));
        if (given.isEmpty())
            continue;
        if (QFileInfo(given).isRelative())
            relative << folder.filePath(given);
        else
            recorded << given;
        const QString file = given.section(u'/', -1);
        for (const QString& place : places)
            byName << folder.filePath(place + file);
    }
    QStringList all = relative + byName + recorded;
    all.removeDuplicates();
    return all;
}

QImage loadTexture(const ufbx_texture* texture, const QString& modelPath)
{
    QImage image;
    if (texture->content.size > 0) // packed into the FBX itself
        image = decode(QByteArray::fromRawData(
            static_cast<const char*>(texture->content.data), qsizetype(texture->content.size)));
    if (image.isNull()) {
        for (const QString& path : textureCandidates(texture, modelPath)) {
            QFile file(path);
            if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
                continue;
            image = decode(file.readAll());
            if (!image.isNull())
                break;
        }
    }
    if (image.width() > kLargestTexture || image.height() > kLargestTexture)
        image = image.scaled(kLargestTexture, kLargestTexture, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}

// How solid a material is. Exporters disagree: some write a
// "TransparencyFactor" of 1 for a solid material and say so with a black
// TransparentColor, or with an "Opacity" of their own.
float opacityOf(const ufbx_material* material)
{
    float opacity = 1.0f;
    if (const ufbx_prop* given = ufbx_find_prop(&material->props, "Opacity")) {
        opacity = float(given->value_real);
    } else if (material->fbx.transparency_factor.has_value) {
        float transparency = float(material->fbx.transparency_factor.value_real);
        if (material->fbx.transparency_color.has_value) {
            const ufbx_vec3 color = material->fbx.transparency_color.value_vec3;
            transparency *= float(color.x + color.y + color.z) / 3.0f;
        }
        opacity = 1.0f - transparency;
    }
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    // Nothing at all to see is a slip of the export, not what to preview.
    return opacity < 0.05f ? 1.0f : opacity;
}

const ufbx_texture* textureOf(const ufbx_material_map& map)
{
    if (!map.texture_enabled || !map.texture || map.texture->file_textures.count == 0)
        return nullptr;
    return map.texture->file_textures[0];
}

// The materials and textures the scene shows, each one read and added once
// however many meshes use it.
class Catalog {
public:
    Catalog(ModelScene& scene, QString modelPath)
        : m_scene(scene)
        , m_modelPath(std::move(modelPath))
    {
    }

    int material(const ufbx_material* source)
    {
        if (!source)
            return -1;
        if (const auto found = m_materials.find(source); found != m_materials.end())
            return found->second;
        Material out;
        const ufbx_material_map& color
            = source->fbx.diffuse_color.has_value ? source->fbx.diffuse_color : source->pbr.base_color;
        if (color.has_value) {
            const ufbx_vec3 v = color.value_vec3;
            out.baseColor = QVector3D(std::clamp(float(v.x), 0.0f, 1.0f), std::clamp(float(v.y), 0.0f, 1.0f),
                std::clamp(float(v.z), 0.0f, 1.0f));
        }
        out.opacity = opacityOf(source);
        const ufbx_texture* picture = textureOf(source->fbx.diffuse_color);
        if (!picture)
            picture = textureOf(source->pbr.base_color);
        if (picture)
            out.texture = texture(picture);
        const int index = int(m_scene.materials.size());
        m_scene.materials.push_back(out);
        m_materials.emplace(source, index);
        return index;
    }

private:
    int texture(const ufbx_texture* source)
    {
        if (const auto found = m_textures.find(source); found != m_textures.end())
            return found->second;
        QImage image = loadTexture(source, m_modelPath);
        int index = -1;
        if (image.isNull()) {
            ++m_scene.stats.missingTextures;
        } else {
            index = int(m_scene.textures.size());
            m_scene.textures.push_back(std::move(image));
        }
        m_textures.emplace(source, index);
        return index;
    }

    ModelScene& m_scene;
    const QString m_modelPath;
    std::unordered_map<const ufbx_material*, int> m_materials;
    std::unordered_map<const ufbx_texture*, int> m_textures;
};

void addMesh(const ufbx_node* node, ModelScene& scene, Catalog& catalog)
{
    const ufbx_mesh* mesh = node->mesh;
    if (!mesh || !node->visible || mesh->num_triangles == 0)
        return;
    const QMatrix4x4 world = toMatrix(node->geometry_to_world);
    const QMatrix4x4 normals = toMatrix(ufbx_matrix_for_normals(&node->geometry_to_world));
    // Scaled by a negative number: every triangle now turns the other way.
    const bool mirrored = ufbx_matrix_determinant(&node->geometry_to_world) < 0;

    MeshPart part;
    std::vector<Vertex> corners;
    corners.reserve(mesh->num_triangles * 3);
    std::vector<uint32_t> triangles(mesh->max_face_triangles * 3);
    // ufbx groups the faces by material: each group becomes one run.
    for (const ufbx_mesh_part& group : mesh->material_parts) {
        if (group.num_triangles == 0)
            continue;
        const auto first = quint32(corners.size());
        for (const uint32_t face : group.face_indices) {
            const uint32_t count
                = ufbx_triangulate_face(triangles.data(), triangles.size(), mesh, mesh->faces[face]);
            for (uint32_t t = 0; t < count; ++t) {
                Vertex triangle[3];
                for (int c = 0; c < 3; ++c) {
                    const uint32_t index = triangles[t * 3 + c];
                    Vertex& vertex = triangle[c];
                    vertex.position = world.map(toVector(ufbx_get_vertex_vec3(&mesh->vertex_position, index)));
                    if (mesh->vertex_normal.exists)
                        vertex.normal
                            = normals.mapVector(toVector(ufbx_get_vertex_vec3(&mesh->vertex_normal, index)))
                                  .normalized();
                    if (mesh->vertex_uv.exists) {
                        const ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, index);
                        vertex.uv = QVector2D(float(uv.x), float(uv.y));
                    }
                }
                if (mirrored)
                    std::swap(triangle[1], triangle[2]);
                for (Vertex& vertex : triangle) {
                    if (vertex.normal.isNull()) // left empty by the file: the face's own
                        vertex.normal = QVector3D::normal(
                            triangle[0].position, triangle[1].position, triangle[2].position);
                    scene.boundsMin = QVector3D(std::min(scene.boundsMin.x(), vertex.position.x()),
                        std::min(scene.boundsMin.y(), vertex.position.y()),
                        std::min(scene.boundsMin.z(), vertex.position.z()));
                    scene.boundsMax = QVector3D(std::max(scene.boundsMax.x(), vertex.position.x()),
                        std::max(scene.boundsMax.y(), vertex.position.y()),
                        std::max(scene.boundsMax.z(), vertex.position.z()));
                    corners.push_back(vertex);
                }
            }
        }
        if (corners.size() == first)
            continue;
        const ufbx_material* source = nullptr;
        if (group.index < node->materials.count)
            source = node->materials[group.index];
        else if (group.index < mesh->materials.count)
            source = mesh->materials[group.index];
        part.submeshes.push_back({catalog.material(source), first, quint32(corners.size()) - first});
    }
    if (corners.empty())
        return;

    // Corners that agree become one vertex: a smooth mesh needs a sixth of
    // the memory.
    part.indices.resize(corners.size());
    const ufbx_vertex_stream stream {corners.data(), corners.size(), sizeof(Vertex)};
    const size_t unique
        = ufbx_generate_indices(&stream, 1, part.indices.data(), part.indices.size(), nullptr, nullptr);
    if (unique == 0)
        throw std::bad_alloc();
    part.vertices.assign(corners.begin(), corners.begin() + std::ptrdiff_t(unique));

    scene.stats.vertices += int(mesh->num_vertices);
    scene.stats.triangles += int(part.indices.size() / 3);
    scene.stats.meshes += 1;
    scene.parts.push_back(std::move(part));
}

QString tooBig()
{
    return QCoreApplication::translate("FbxLoader", "模型太大，内存放不下");
}

} // namespace

LoadResult loadFbx(const QString& path)
{
    LoadResult result;
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            result.error = QCoreApplication::translate("FbxLoader", "无法读取文件：%1").arg(file.errorString());
            return result;
        }
        if (file.size() == 0) {
            result.error = QCoreApplication::translate("FbxLoader", "文件是空的");
            return result;
        }
    }
    try {
        const QByteArray name = path.toUtf8();
        ufbx_load_opts opts {};
        opts.target_axes = ufbx_axes_right_handed_y_up;
        opts.space_conversion = UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
        opts.generate_missing_normals = true;
        opts.ignore_animation = true; // a still picture of the bind pose
        opts.skip_skin_vertices = true;
        ufbx_error error {};
        const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> source(
            ufbx_load_file_len(name.constData(), size_t(name.size()), &opts, &error), &ufbx_free_scene);
        if (!source) {
            // ufbx explains failures in English; the window speaks the UI language.
            result.error = error.type == UFBX_ERROR_OUT_OF_MEMORY || error.type == UFBX_ERROR_MEMORY_LIMIT
                ? tooBig()
                : QCoreApplication::translate("FbxLoader", "不是有效的 FBX 文件");
            return result;
        }

        auto scene = std::make_shared<ModelScene>();
        constexpr float far = std::numeric_limits<float>::max();
        scene->boundsMin = QVector3D(far, far, far);
        scene->boundsMax = QVector3D(-far, -far, -far);
        Catalog catalog(*scene, path);
        for (const ufbx_node* node : source->nodes)
            addMesh(node, *scene, catalog);
        scene->stats.materials = int(scene->materials.size());
        scene->stats.textures = int(scene->textures.size());
        if (scene->empty())
            result.error = QCoreApplication::translate("FbxLoader", "文件里没有可显示的模型");
        else
            result.scene = std::move(scene);
    } catch (const std::bad_alloc&) {
        result.error = tooBig();
    }
    return result;
}

LoadResult loadModel(const QString& path)
{
    return QFileInfo(path).suffix().compare(u"obj"_s, Qt::CaseInsensitive) == 0 ? loadObj(path) : loadFbx(path);
}

} // namespace ws::models
