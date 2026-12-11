#include "FbxLoader.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMatrix4x4>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

#include "ufbx.h"

namespace ws::models {

QVector3D ModelScene::center() const
{
    return (boundsMin + boundsMax) * 0.5f;
}

float ModelScene::radius() const
{
    return (boundsMax - boundsMin).length() * 0.5f;
}

namespace {

QVector3D toVector(const ufbx_vec3& v)
{
    return QVector3D(float(v.x), float(v.y), float(v.z));
}

QVector3D clampUnit(const QVector3D& v)
{
    return QVector3D(std::clamp(v.x(), 0.0f, 1.0f), std::clamp(v.y(), 0.0f, 1.0f), std::clamp(v.z(), 0.0f, 1.0f));
}

QVector3D minVector(const QVector3D& a, const QVector3D& b)
{
    return QVector3D(std::min(a.x(), b.x()), std::min(a.y(), b.y()), std::min(a.z(), b.z()));
}

QVector3D maxVector(const QVector3D& a, const QVector3D& b)
{
    return QVector3D(std::max(a.x(), b.x()), std::max(a.y(), b.y()), std::max(a.z(), b.z()));
}

QMatrix4x4 toMatrix(const ufbx_matrix& m)
{
    QMatrix4x4 out;
    out.setRow(0, QVector4D(float(m.m00), float(m.m01), float(m.m02), float(m.m03)));
    out.setRow(1, QVector4D(float(m.m10), float(m.m11), float(m.m12), float(m.m13)));
    out.setRow(2, QVector4D(float(m.m20), float(m.m21), float(m.m22), float(m.m23)));
    return out;
}

QString text(const ufbx_string& s)
{
    return s.data && s.length > 0 ? QString::fromUtf8(s.data, int(s.length)) : QString();
}

// Index `index` (a mesh index) into a vertex attribute, whichever way the
// file stores it (unique per vertex, or shared values with indices).
size_t valueIndex(const ufbx_mesh* mesh, const ufbx_uint32_list& indices, size_t index)
{
    if (indices.data && index < indices.count)
        return indices.data[index];
    if (index < mesh->vertex_indices.count) {
        const size_t vertex = mesh->vertex_indices.data[index];
        if (vertex < mesh->vertex_first_index.count) {
            const size_t first = mesh->vertex_first_index.data[vertex];
            if (indices.data && first < indices.count)
                return indices.data[first];
        }
        return vertex;
    }
    return index;
}

ufbx_vec3 positionOf(const ufbx_mesh* mesh, size_t index)
{
    if (mesh->vertex_position.exists) {
        const size_t value = valueIndex(mesh, mesh->vertex_position.indices, index);
        return value < mesh->vertex_position.values.count ? mesh->vertex_position.values.data[value] : ufbx_vec3 {};
    }
    const size_t value = valueIndex(mesh, mesh->vertex_indices, index);
    return value < mesh->vertices.count ? mesh->vertices.data[value] : ufbx_vec3 {};
}

ufbx_vec3 normalOf(const ufbx_mesh* mesh, size_t index)
{
    if (!mesh->vertex_normal.exists)
        return {};
    const size_t value = valueIndex(mesh, mesh->vertex_normal.indices, index);
    return value < mesh->vertex_normal.values.count ? mesh->vertex_normal.values.data[value] : ufbx_vec3 {};
}

ufbx_vec2 uvOf(const ufbx_mesh* mesh, size_t index)
{
    if (!mesh->vertex_uv.exists)
        return {};
    const size_t value = valueIndex(mesh, mesh->vertex_uv.indices, index);
    return value < mesh->vertex_uv.values.count ? mesh->vertex_uv.values.data[value] : ufbx_vec2 {};
}

QImage decodeTexture(const ufbx_texture* texture, const QDir& baseDir)
{
    if (!texture)
        return {};
    if (texture->content.data && texture->content.size > 0) {
        const QImage image = QImage::fromData(QByteArray::fromRawData(
            static_cast<const char*>(texture->content.data), int(texture->content.size)));
        if (!image.isNull())
            return image;
    }
    for (const ufbx_string* name : {&texture->relative_filename, &texture->filename, &texture->absolute_filename}) {
        const QString candidate = text(*name);
        if (candidate.isEmpty())
            continue;
        const QFileInfo info(candidate);
        const QString path = info.isAbsolute() ? candidate : baseDir.filePath(candidate);
        if (!QFileInfo::exists(path))
            continue;
        const QImage image = QImageReader(path).read();
        if (!image.isNull())
            return image;
    }
    return {};
}

// The materials and textures the scene shows, each ufbx one decoded and
// added once however many meshes use it.
class Catalog {
public:
    Catalog(ModelScene& scene, const QDir& baseDir)
        : m_scene(scene)
        , m_baseDir(baseDir)
    {
    }

    int material(const ufbx_material* source)
    {
        if (!source)
            return -1;
        if (const auto found = m_materials.find(source); found != m_materials.end())
            return found->second;
        Material out;
        out.name = text(source->name);
        if (source->fbx.diffuse_color.has_value)
            out.baseColor = toVector(source->fbx.diffuse_color.value_vec3);
        else if (source->pbr.base_color.has_value)
            out.baseColor = toVector(source->pbr.base_color.value_vec3);
        out.baseColor = clampUnit(out.baseColor);
        if (source->fbx.transparency_factor.has_value)
            out.opacity = std::clamp(1.0f - float(source->fbx.transparency_factor.value_real), 0.0f, 1.0f);
        out.doubleSided = source->features.double_sided.enabled;
        if (const ufbx_texture* texture = materialTexture(source); texture && texture->type == UFBX_TEXTURE_FILE)
            out.texture = addTexture(texture);
        const int index = int(m_scene.materials.size());
        m_scene.materials.push_back(std::move(out));
        m_materials.emplace(source, index);
        return index;
    }

private:
    static const ufbx_texture* materialTexture(const ufbx_material* material)
    {
        if (material->fbx.diffuse_color.texture_enabled && material->fbx.diffuse_color.texture)
            return material->fbx.diffuse_color.texture;
        if (material->pbr.base_color.texture_enabled && material->pbr.base_color.texture)
            return material->pbr.base_color.texture;
        return nullptr;
    }

    int addTexture(const ufbx_texture* source)
    {
        if (const auto found = m_textures.find(source); found != m_textures.end())
            return found->second;
        QImage image = decodeTexture(source, m_baseDir);
        int index = -1;
        if (!image.isNull()) {
            index = int(m_scene.textures.size());
            m_scene.textures.push_back(std::move(image));
        }
        m_textures.emplace(source, index);
        return index;
    }

    ModelScene& m_scene;
    const QDir m_baseDir;
    std::unordered_map<const ufbx_material*, int> m_materials;
    std::unordered_map<const ufbx_texture*, int> m_textures;
};

void addNode(const ufbx_node* node, ModelScene& scene, Catalog& catalog)
{
    const ufbx_mesh* mesh = node->mesh;
    if (!mesh || !node->visible || mesh->num_indices == 0 || mesh->num_faces == 0)
        return;
    MeshPart part;
    part.vertices.resize(mesh->num_indices);
    const QMatrix4x4 world = toMatrix(node->geometry_to_world);
    const QMatrix4x4 normalMatrix = toMatrix(ufbx_matrix_for_normals(&node->geometry_to_world));
    bool missingNormals = !mesh->vertex_normal.exists;
    for (size_t i = 0; i < mesh->num_indices; ++i) {
        Vertex& vertex = part.vertices[i];
        vertex.position = world.map(toVector(positionOf(mesh, i)));
        vertex.normal = normalMatrix.mapVector(toVector(normalOf(mesh, i)));
        if (vertex.normal.lengthSquared() < 1e-12f)
            missingNormals = true;
        vertex.uv = QVector2D(float(uvOf(mesh, i).x), float(uvOf(mesh, i).y));
    }

    std::vector<quint32> tri;
    tri.resize(size_t(mesh->max_face_triangles) * 3);
    // A face of the same material can come after one of another (A, B, A):
    // its triangles are gathered into the A run as well, so that every submesh
    // is one unbroken run of indices and nothing is drawn twice or left out.
    std::vector<std::vector<size_t>> facesOf;
    std::unordered_map<int, size_t> submeshOf;
    for (size_t fi = 0; fi < mesh->num_faces; ++fi) {
        const ufbx_face& face = mesh->faces.data[fi];
        if (face.num_indices < 3)
            continue;
        const uint32_t faceMaterial
            = mesh->face_material.data && fi < mesh->face_material.count ? mesh->face_material.data[fi] : UFBX_NO_INDEX;
        const ufbx_material* source = nullptr;
        if (faceMaterial != UFBX_NO_INDEX) {
            if (faceMaterial < node->materials.count)
                source = node->materials.data[faceMaterial];
            else if (faceMaterial < mesh->materials.count)
                source = mesh->materials.data[faceMaterial];
        }
        const int material = catalog.material(source);
        size_t submesh = 0;
        if (const auto found = submeshOf.find(material); found != submeshOf.end()) {
            submesh = found->second;
        } else {
            submesh = part.submeshes.size();
            part.submeshes.push_back(Submesh {material, 0, 0});
            facesOf.emplace_back();
            submeshOf.emplace(material, submesh);
        }
        facesOf[submesh].push_back(fi);
    }
    for (size_t s = 0; s < part.submeshes.size(); ++s) {
        Submesh& submesh = part.submeshes[s];
        submesh.firstIndex = quint32(part.indices.size());
        for (const size_t fi : facesOf[s]) {
            const uint32_t triangles = ufbx_triangulate_face(tri.data(), tri.size(), mesh, mesh->faces.data[fi]);
            if (triangles == 0)
                continue;
            const size_t written = size_t(triangles) * 3;
            part.indices.insert(part.indices.end(), tri.begin(), tri.begin() + written);
            submesh.indexCount += quint32(written);
        }
    }
    if (part.indices.empty())
        return;

    if (missingNormals) {
        // Area-weighted normals for what the file left without them.
        std::vector<QVector3D> accumulated(part.vertices.size());
        for (size_t i = 0; i + 2 < part.indices.size(); i += 3) {
            const quint32 a = part.indices[i], b = part.indices[i + 1], c = part.indices[i + 2];
            const QVector3D normal = QVector3D::crossProduct(
                part.vertices[b].position - part.vertices[a].position,
                part.vertices[c].position - part.vertices[a].position);
            accumulated[a] += normal;
            accumulated[b] += normal;
            accumulated[c] += normal;
        }
        for (size_t i = 0; i < part.vertices.size(); ++i) {
            if (part.vertices[i].normal.lengthSquared() < 1e-12f)
                part.vertices[i].normal = accumulated[i].lengthSquared() > 0 ? accumulated[i].normalized() : QVector3D(0, 0, 1);
        }
    }
    for (Vertex& vertex : part.vertices)
        vertex.normal.normalize();

    for (const Vertex& vertex : part.vertices) {
        scene.boundsMin = minVector(scene.boundsMin, vertex.position);
        scene.boundsMax = maxVector(scene.boundsMax, vertex.position);
    }
    scene.stats.vertices += int(part.vertices.size());
    scene.stats.triangles += int(part.indices.size() / 3);
    scene.stats.meshes += 1;
    scene.parts.push_back(std::move(part));
}

} // namespace

LoadResult loadFbx(const QString& path)
{
    LoadResult result;
    QElapsedTimer timer;
    timer.start();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = QCoreApplication::translate("FbxLoader", "无法读取文件：%1").arg(file.errorString());
        return result;
    }
    const QByteArray bytes = file.readAll();
    file.close();
    if (bytes.isEmpty()) {
        result.error = QCoreApplication::translate("FbxLoader", "文件是空的");
        return result;
    }

    const QByteArray name = path.toUtf8();
    ufbx_load_opts opts {};
    opts.filename = ufbx_string {name.constData(), size_t(name.size())};
    opts.load_external_files = false;
    opts.generate_missing_normals = true;
    opts.evaluate_skinning = false;
    ufbx_error error {};
    ufbx_scene* scene = ufbx_load_memory(bytes.constData(), size_t(bytes.size()), &opts, &error);
    if (!scene) {
        // ufbx explains failures in English; the window speaks the UI language.
        result.error = QCoreApplication::translate("FbxLoader", "不是有效的 FBX 文件");
        result.milliseconds = timer.elapsed();
        return result;
    }
    const std::unique_ptr<ufbx_scene, void (*)(ufbx_scene*)> guard(scene, &ufbx_free_scene);

    auto built = std::make_shared<ModelScene>();
    built->boundsMin = QVector3D(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
    built->boundsMax = QVector3D(-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max());
    Catalog catalog(*built, QFileInfo(path).dir());
    for (size_t i = 0; i < scene->nodes.count; ++i)
        addNode(scene->nodes.data[i], *built, catalog);
    built->stats.materials = int(built->materials.size());
    built->stats.textures = int(built->textures.size());
    built->stats.animations = int(scene->anim_stacks.count);
    if (built->empty()) {
        result.error = QCoreApplication::translate("FbxLoader", "文件里没有可显示的模型");
        result.milliseconds = timer.elapsed();
        return result;
    }
    result.scene = built;
    result.milliseconds = timer.elapsed();
    return result;
}

} // namespace ws::models
