#include "Renderer.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace ws::models {

namespace {

constexpr float kLightDirection[3] = {0.45f, 0.85f, 0.35f};

const char* const kMeshShader = R"(
cbuffer Frame : register(b0) {
    float4x4 viewProj;
    float4 lightDir;
    float4 cameraPos;
};
cbuffer Object : register(b1) {
    float4 baseColor;
    float4 params; // x opacity, y hasTexture, z doubleSided
};
Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);

struct VSIn {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};

struct VSOut {
    float4 clip : SV_POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    float3 world : TEXCOORD1;
};

VSOut VSMain(VSIn v) {
    VSOut o;
    o.clip = mul(viewProj, float4(v.position, 1.0));
    o.normal = v.normal;
    o.uv = v.uv;
    o.world = v.position;
    return o;
}

float4 PSMain(VSOut i, bool front : SV_IsFrontFace) : SV_Target {
    float3 n = normalize(i.normal);
    if (params.z > 0.5 && !front)
        n = -n;
    float3 l = normalize(lightDir.xyz);
    float3 v = normalize(cameraPos.xyz - i.world);
    float3 h = normalize(l + v);
    float ndl = saturate(dot(n, l));
    float spec = pow(saturate(dot(n, h)), 48.0) * 0.2;
    float3 albedo = baseColor.rgb;
    if (params.y > 0.5)
        albedo *= tex0.Sample(samp0, float2(i.uv.x, 1.0 - i.uv.y)).rgb;
    float3 lit = albedo * (0.34 + 0.78 * ndl) + spec;
    return float4(lit, params.x);
}
)";

const char* const kLineShader = R"(
cbuffer Frame : register(b0) {
    float4x4 viewProj;
};

struct VSIn {
    float3 position : POSITION;
};

float4 VSMain(VSIn v) : SV_POSITION {
    return mul(viewProj, float4(v.position, 1.0));
}

cbuffer Object : register(b1) {
    float4 color;
};

float4 PSMain() : SV_Target {
    return color;
}
)";

struct FrameConstants {
    float viewProj[16];
    float lightDir[4];
    float cameraPos[4];
};

struct ObjectConstants {
    float color[4];
    float params[4];
};

static_assert(sizeof(FrameConstants) == 96, "Frame cbuffer must be 96 bytes");
static_assert(sizeof(ObjectConstants) == 32, "Object cbuffer must be 32 bytes");

struct LineVertex {
    float x, y, z;
};

struct GpuPart {
    ComPtr<ID3D11Buffer> vertexBuffer;
    ComPtr<ID3D11Buffer> indexBuffer;
    UINT indexCount = 0;
    std::vector<Submesh> submeshes;
};

QString hresultText(HRESULT hr, const char* what)
{
    wchar_t* message = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
            | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, DWORD(hr), 0, reinterpret_cast<wchar_t*>(&message), 0, nullptr);
    QString detail = length > 0 && message ? QString::fromWCharArray(message, int(length)).trimmed() : QString();
    if (message)
        LocalFree(message);
    return QStringLiteral("%1 (0x%2)%3")
        .arg(QString::fromLatin1(what))
        .arg(quint32(hr), 8, 16, QLatin1Char('0'))
        .arg(detail.isEmpty() ? QString() : QStringLiteral(": ") + detail);
}

float luminance(const QColor& color)
{
    return 0.2126f * float(color.redF()) + 0.7152f * float(color.greenF()) + 0.0722f * float(color.blueF());
}

float niceStep(float value)
{
    if (!(value > 0.0f))
        return 1.0f;
    const float magnitude = std::pow(10.0f, std::floor(std::log10(value)));
    const float normalized = value / magnitude;
    const float chosen = normalized <= 1.0f ? 1.0f : normalized <= 2.0f ? 2.0f : normalized <= 5.0f ? 5.0f : 10.0f;
    return chosen * magnitude;
}

} // namespace

struct Renderer::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    ComPtr<ID3D11VertexShader> meshVertexShader;
    ComPtr<ID3D11PixelShader> meshPixelShader;
    ComPtr<ID3D11VertexShader> lineVertexShader;
    ComPtr<ID3D11PixelShader> linePixelShader;
    ComPtr<ID3D11InputLayout> meshLayout;
    ComPtr<ID3D11InputLayout> lineLayout;
    ComPtr<ID3D11Buffer> frameBuffer;
    ComPtr<ID3D11Buffer> objectBuffer;
    ComPtr<ID3D11RasterizerState> solidCullBack;
    ComPtr<ID3D11RasterizerState> solidCullNone;
    ComPtr<ID3D11RasterizerState> wireCullNone;
    ComPtr<ID3D11BlendState> alphaBlend;
    ComPtr<ID3D11DepthStencilState> depthWrite;
    ComPtr<ID3D11DepthStencilState> depthNoWrite;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11ShaderResourceView> whiteView;

    QSize targetSize;
    ComPtr<ID3D11Texture2D> colorTexture;
    ComPtr<ID3D11Texture2D> depthTexture;
    ComPtr<ID3D11Texture2D> stagingTexture;
    ComPtr<ID3D11RenderTargetView> renderTarget;
    ComPtr<ID3D11DepthStencilView> depthView;

    ScenePtr scene;
    std::vector<GpuPart> parts;
    std::vector<ComPtr<ID3D11ShaderResourceView>> textures;
    ComPtr<ID3D11Buffer> lineBuffer;
    UINT lineVertexCount = 0;
    UINT gridFirst = 0;
    UINT gridCount = 0;
    UINT axesFirst = 0;
    UINT axesCount = 0; // three axis segments, each 2 vertices

    QString error;

    bool ensureReady()
    {
        if (device) {
            if (device->GetDeviceRemovedReason() == S_OK)
                return true;
            releaseDevice();
            error = QStringLiteral("图形设备已重置");
        }
        return createDevice() && createPipeline();
    }

    bool createDevice()
    {
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        const D3D_DRIVER_TYPE types[] = {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP};
        HRESULT last = E_FAIL;
        for (D3D_DRIVER_TYPE type : types) {
            D3D_FEATURE_LEVEL level {};
            last = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                UINT(std::size(levels)), D3D11_SDK_VERSION, &device, &level, &context);
            if (SUCCEEDED(last))
                break;
        }
        if (!device) {
            error = hresultText(last, "无法创建 Direct3D 设备");
            return false;
        }
        return true;
    }

    bool compile(const char* source, const char* entry, const char* target, ComPtr<ID3DBlob>& blob)
    {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errors);
        if (FAILED(hr)) {
            QString detail;
            if (errors && errors->GetBufferPointer())
                detail = QString::fromUtf8(static_cast<const char*>(errors->GetBufferPointer()),
                    int(errors->GetBufferSize()));
            error = QStringLiteral("着色器编译失败：%1").arg(detail);
            return false;
        }
        return true;
    }

    bool createPipeline()
    {
        ComPtr<ID3DBlob> vsBlob;
        ComPtr<ID3DBlob> psBlob;
        if (!compile(kMeshShader, "VSMain", "vs_5_0", vsBlob)
            || !compile(kMeshShader, "PSMain", "ps_5_0", psBlob)
            || FAILED(device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr,
                &meshVertexShader))
            || FAILED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr,
                &meshPixelShader))) {
            return false;
        }
        const D3D11_INPUT_ELEMENT_DESC meshElements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, UINT(offsetof(Vertex, position)),
                D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, UINT(offsetof(Vertex, normal)),
                D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, UINT(offsetof(Vertex, uv)), D3D11_INPUT_PER_VERTEX_DATA,
                0},
        };
        if (FAILED(device->CreateInputLayout(meshElements, UINT(std::size(meshElements)), vsBlob->GetBufferPointer(),
                vsBlob->GetBufferSize(), &meshLayout)))
            return false;

        if (!compile(kLineShader, "VSMain", "vs_5_0", vsBlob) || !compile(kLineShader, "PSMain", "ps_5_0", psBlob)
            || FAILED(device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr,
                &lineVertexShader))
            || FAILED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr,
                &linePixelShader)))
            return false;
        const D3D11_INPUT_ELEMENT_DESC lineElements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(device->CreateInputLayout(lineElements, UINT(std::size(lineElements)), vsBlob->GetBufferPointer(),
                vsBlob->GetBufferSize(), &lineLayout)))
            return false;

        D3D11_BUFFER_DESC cb {};
        cb.ByteWidth = sizeof(FrameConstants);
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&cb, nullptr, &frameBuffer)))
            return false;
        cb.ByteWidth = sizeof(ObjectConstants);
        if (FAILED(device->CreateBuffer(&cb, nullptr, &objectBuffer)))
            return false;

        D3D11_RASTERIZER_DESC raster {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_BACK;
        raster.FrontCounterClockwise = TRUE;
        raster.DepthClipEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&raster, &solidCullBack)))
            return false;
        raster.CullMode = D3D11_CULL_NONE;
        if (FAILED(device->CreateRasterizerState(&raster, &solidCullNone)))
            return false;
        raster.FillMode = D3D11_FILL_WIREFRAME;
        if (FAILED(device->CreateRasterizerState(&raster, &wireCullNone)))
            return false;

        D3D11_BLEND_DESC blend {};
        blend.RenderTarget[0].BlendEnable = TRUE;
        blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&blend, &alphaBlend)))
            return false;

        D3D11_DEPTH_STENCIL_DESC depth {};
        depth.DepthEnable = TRUE;
        depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        depth.DepthFunc = D3D11_COMPARISON_LESS;
        if (FAILED(device->CreateDepthStencilState(&depth, &depthWrite)))
            return false;
        depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (FAILED(device->CreateDepthStencilState(&depth, &depthNoWrite)))
            return false;

        D3D11_SAMPLER_DESC sampling {};
        sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampling.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        sampling.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        sampling.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sampling.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampling.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&sampling, &sampler)))
            return false;

        const quint32 white = 0xffffffffu;
        D3D11_TEXTURE2D_DESC whiteDesc {};
        whiteDesc.Width = 1;
        whiteDesc.Height = 1;
        whiteDesc.MipLevels = 1;
        whiteDesc.ArraySize = 1;
        whiteDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        whiteDesc.SampleDesc.Count = 1;
        whiteDesc.Usage = D3D11_USAGE_IMMUTABLE;
        whiteDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA whiteData {&white, 4, 0};
        ComPtr<ID3D11Texture2D> whiteTexture;
        if (FAILED(device->CreateTexture2D(&whiteDesc, &whiteData, &whiteTexture))
            || FAILED(device->CreateShaderResourceView(whiteTexture.Get(), nullptr, &whiteView)))
            return false;
        return true;
    }

    bool ensureTarget(const QSize& pixels)
    {
        if (colorTexture && targetSize == pixels)
            return true;
        releaseTarget();
        D3D11_TEXTURE2D_DESC desc {};
        desc.Width = UINT(pixels.width());
        desc.Height = UINT(pixels.height());
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &colorTexture))
            || FAILED(device->CreateRenderTargetView(colorTexture.Get(), nullptr, &renderTarget)))
            return false;

        desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &depthTexture))
            || FAILED(device->CreateDepthStencilView(depthTexture.Get(), nullptr, &depthView)))
            return false;

        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &stagingTexture)))
            return false;

        targetSize = pixels;
        return true;
    }

    void releaseTarget()
    {
        stagingTexture.Reset();
        depthView.Reset();
        depthTexture.Reset();
        renderTarget.Reset();
        colorTexture.Reset();
        targetSize = QSize();
    }

    void releaseDevice()
    {
        releaseTarget();
        scene.reset();
        parts.clear();
        textures.clear();
        lineBuffer.Reset();
        lineVertexCount = 0;
        gridFirst = gridCount = 0;
        axesFirst = axesCount = 0;
        whiteView.Reset();
        sampler.Reset();
        depthNoWrite.Reset();
        depthWrite.Reset();
        alphaBlend.Reset();
        wireCullNone.Reset();
        solidCullNone.Reset();
        solidCullBack.Reset();
        objectBuffer.Reset();
        frameBuffer.Reset();
        lineLayout.Reset();
        meshLayout.Reset();
        linePixelShader.Reset();
        lineVertexShader.Reset();
        meshPixelShader.Reset();
        meshVertexShader.Reset();
        context.Reset();
        device.Reset();
    }

    bool ensureScene(const ScenePtr& next)
    {
        if (scene == next)
            return true;
        scene = next;
        parts.clear();
        textures.clear();
        lineBuffer.Reset();
        lineVertexCount = gridCount = axesCount = 0;
        if (!scene)
            return true;

        for (const MeshPart& part : scene->parts) {
            if (part.vertices.empty() || part.indices.empty())
                continue;
            D3D11_BUFFER_DESC desc {};
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            desc.ByteWidth = UINT(part.vertices.size() * sizeof(Vertex));
            const D3D11_SUBRESOURCE_DATA vertexData {part.vertices.data(), 0, 0};
            GpuPart gpu;
            if (FAILED(device->CreateBuffer(&desc, &vertexData, &gpu.vertexBuffer)))
                return false;
            desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            desc.ByteWidth = UINT(part.indices.size() * sizeof(quint32));
            const D3D11_SUBRESOURCE_DATA indexData {part.indices.data(), 0, 0};
            if (FAILED(device->CreateBuffer(&desc, &indexData, &gpu.indexBuffer)))
                return false;
            gpu.indexCount = UINT(part.indices.size());
            gpu.submeshes = part.submeshes;
            parts.push_back(std::move(gpu));
        }

        textures.resize(scene->textures.size());
        for (size_t i = 0; i < scene->textures.size(); ++i) {
            QImage image = scene->textures[i];
            if (image.isNull())
                continue;
            if (image.width() > 8192 || image.height() > 8192)
                image = image.scaled(8192, 8192, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            image = image.convertToFormat(QImage::Format_ARGB32);
            D3D11_TEXTURE2D_DESC desc {};
            desc.Width = UINT(image.width());
            desc.Height = UINT(image.height());
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA data {image.constBits(), UINT(image.bytesPerLine()), 0};
            ComPtr<ID3D11Texture2D> texture;
            if (FAILED(device->CreateTexture2D(&desc, &data, &texture)))
                continue;
            if (FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &textures[i])))
                textures[i].Reset();
        }

        buildReferenceLines();
        return true;
    }

    // Grid at the model's feet plus the three axes at its centre.
    void buildReferenceLines()
    {
        if (!scene || scene->empty())
            return;
        const QVector3D center = scene->center();
        const float radius = std::max(scene->radius(), 1e-3f);
        const float floorY = scene->boundsMin.y() - radius * 0.002f;
        const float extent = radius * 3.0f;
        const float step = niceStep(extent / 8.0f);
        const int lines = std::clamp(int(extent / step), 4, 40);
        const float span = float(lines) * step;

        std::vector<LineVertex> vertices;
        auto push = [&vertices](const QVector3D& a, const QVector3D& b) {
            vertices.push_back({a.x(), a.y(), a.z()});
            vertices.push_back({b.x(), b.y(), b.z()});
        };
        for (int i = -lines; i <= lines; ++i) {
            const float offset = float(i) * step;
            push({center.x() - span, floorY, center.z() + offset}, {center.x() + span, floorY, center.z() + offset});
            push({center.x() + offset, floorY, center.z() - span}, {center.x() + offset, floorY, center.z() + span});
        }
        gridFirst = 0;
        gridCount = UINT(vertices.size());

        const QVector3D origin(center.x(), floorY, center.z());
        const float length = radius * 1.2f;
        axesFirst = UINT(vertices.size());
        push(origin, origin + QVector3D(length, 0, 0));
        push(origin, origin + QVector3D(0, length, 0));
        push(origin, origin + QVector3D(0, 0, length));
        axesCount = UINT(vertices.size()) - axesFirst;

        D3D11_BUFFER_DESC desc {};
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.ByteWidth = UINT(vertices.size() * sizeof(LineVertex));
        const D3D11_SUBRESOURCE_DATA data {vertices.data(), 0, 0};
        if (FAILED(device->CreateBuffer(&desc, &data, &lineBuffer)))
            lineBuffer.Reset();
        lineVertexCount = lineBuffer ? UINT(vertices.size()) : 0;
    }

    void setObjectColor(const QVector4D& color, float opacity, bool hasTexture, bool doubleSided)
    {
        ObjectConstants object {};
        object.color[0] = color.x();
        object.color[1] = color.y();
        object.color[2] = color.z();
        object.color[3] = color.w();
        object.params[0] = opacity;
        object.params[1] = hasTexture ? 1.0f : 0.0f;
        object.params[2] = doubleSided ? 1.0f : 0.0f;
        D3D11_MAPPED_SUBRESOURCE mapped {};
        if (SUCCEEDED(context->Map(objectBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &object, sizeof(object));
            context->Unmap(objectBuffer.Get(), 0);
        }
    }

    void drawMeshes(const RenderOptions& options)
    {
        if (parts.empty())
            return;
        context->IASetInputLayout(meshLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(meshVertexShader.Get(), nullptr, 0);
        context->PSSetShader(meshPixelShader.Get(), nullptr, 0);
        ID3D11Buffer* frame = frameBuffer.Get();
        context->VSSetConstantBuffers(0, 1, &frame);
        context->PSSetConstantBuffers(0, 1, &frame);
        ID3D11Buffer* object = objectBuffer.Get();
        context->PSSetConstantBuffers(1, 1, &object);
        ID3D11SamplerState* samplerState = sampler.Get();
        context->PSSetSamplers(0, 1, &samplerState);

        const bool dark = luminance(options.background) < 0.5f;
        const QVector3D wireColor = dark ? QVector3D(0.82f, 0.84f, 0.88f) : QVector3D(0.16f, 0.17f, 0.20f);

        for (const GpuPart& part : parts) {
            if (!part.vertexBuffer || !part.indexBuffer)
                continue;
            const UINT stride = sizeof(Vertex);
            const UINT offset = 0;
            ID3D11Buffer* vb = part.vertexBuffer.Get();
            context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
            context->IASetIndexBuffer(part.indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
            for (const Submesh& submesh : part.submeshes) {
                if (submesh.indexCount == 0)
                    continue;
                const Material* material = submesh.material >= 0
                        && size_t(submesh.material) < scene->materials.size()
                    ? &scene->materials[size_t(submesh.material)]
                    : nullptr;
                const QVector3D color = material ? material->baseColor : QVector3D(0.8f, 0.8f, 0.8f);
                const bool doubleSided = material && material->doubleSided;
                ID3D11ShaderResourceView* view = whiteView.Get();
                bool hasTexture = false;
                if (material && options.textures && material->texture >= 0
                    && size_t(material->texture) < textures.size() && textures[size_t(material->texture)]) {
                    view = textures[size_t(material->texture)].Get();
                    hasTexture = true;
                }
                if (options.wireframe) {
                    setObjectColor(QVector4D(wireColor, 1.0f), 0.85f, false, doubleSided);
                    context->RSSetState(wireCullNone.Get());
                    context->OMSetDepthStencilState(depthWrite.Get(), 0);
                } else {
                    const float opacity = material ? material->opacity : 1.0f;
                    setObjectColor(QVector4D(color, 1.0f), opacity, hasTexture, doubleSided);
                    context->RSSetState(doubleSided ? solidCullNone.Get() : solidCullBack.Get());
                    context->OMSetDepthStencilState(opacity < 1.0f ? depthNoWrite.Get() : depthWrite.Get(), 0);
                }
                context->PSSetShaderResources(0, 1, &view);
                context->DrawIndexed(submesh.indexCount, submesh.firstIndex, 0);
            }
        }
    }

    void drawLines(const RenderOptions& options)
    {
        if (!lineBuffer || lineVertexCount == 0)
            return;
        if (!options.grid && !options.axes)
            return;
        const bool dark = luminance(options.background) < 0.5f;
        const QVector4D gridColor = dark ? QVector4D(1, 1, 1, 0.14f) : QVector4D(0, 0, 0, 0.16f);
        context->IASetInputLayout(lineLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        context->VSSetShader(lineVertexShader.Get(), nullptr, 0);
        context->PSSetShader(linePixelShader.Get(), nullptr, 0);
        ID3D11Buffer* frame = frameBuffer.Get();
        context->VSSetConstantBuffers(0, 1, &frame);
        ID3D11Buffer* object = objectBuffer.Get();
        context->PSSetConstantBuffers(1, 1, &object);
        context->RSSetState(solidCullNone.Get());
        context->OMSetDepthStencilState(depthNoWrite.Get(), 0);
        const UINT stride = sizeof(LineVertex);
        const UINT offset = 0;
        ID3D11Buffer* vb = lineBuffer.Get();
        context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        if (options.grid && gridCount > 0) {
            setObjectColor(gridColor, 1.0f, false, false);
            context->Draw(gridCount, gridFirst);
        }
        if (options.axes && axesCount >= 6) {
            static const QVector4D axisColors[] = {
                QVector4D(0.93f, 0.35f, 0.33f, 0.85f),
                QVector4D(0.40f, 0.80f, 0.44f, 0.85f),
                QVector4D(0.34f, 0.58f, 0.95f, 0.85f),
            };
            for (int axis = 0; axis < 3; ++axis) {
                setObjectColor(axisColors[axis], 1.0f, false, false);
                context->Draw(2, axesFirst + UINT(axis) * 2);
            }
        }
    }

    QImage readback()
    {
        context->CopyResource(stagingTexture.Get(), colorTexture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped {};
        const HRESULT hr = context->Map(stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            error = hresultText(hr, "读回渲染结果失败");
            return {};
        }
        QImage image(targetSize, QImage::Format_RGB32);
        const int bytes = targetSize.width() * 4;
        for (int y = 0; y < targetSize.height(); ++y)
            std::memcpy(image.scanLine(y), static_cast<const uchar*>(mapped.pData) + size_t(y) * mapped.RowPitch,
                size_t(bytes));
        context->Unmap(stagingTexture.Get(), 0);
        return image;
    }

    QImage render(const ScenePtr& nextScene, const Camera& camera, const QSize& pixels,
        const RenderOptions& options)
    {
        error.clear();
        if (pixels.isEmpty())
            return {};
        if (!ensureReady())
            return {};
        if (!ensureScene(nextScene) || !ensureTarget(pixels)) {
            if (error.isEmpty())
                error = QStringLiteral("无法创建渲染资源");
            return {};
        }

        ID3D11RenderTargetView* target = renderTarget.Get();
        context->OMSetRenderTargets(1, &target, depthView.Get());
        D3D11_VIEWPORT viewport {};
        viewport.Width = float(pixels.width());
        viewport.Height = float(pixels.height());
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);
        const float clear[4] = {float(options.background.redF()), float(options.background.greenF()),
            float(options.background.blueF()), 1.0f};
        context->ClearRenderTargetView(target, clear);
        context->ClearDepthStencilView(depthView.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        const float blendFactor[4] = {1, 1, 1, 1};
        context->OMSetBlendState(alphaBlend.Get(), blendFactor, 0xffffffff);

        FrameConstants frame {};
        QMatrix4x4 depthFix;
        depthFix.setRow(2, QVector4D(0, 0, 0.5f, 0.5f));
        const QMatrix4x4 viewProjection
            = depthFix * camera.projection(float(pixels.width()) / float(pixels.height())) * camera.view();
        std::memcpy(frame.viewProj, viewProjection.constData(), sizeof(frame.viewProj));
        const QVector3D light = QVector3D(kLightDirection[0], kLightDirection[1], kLightDirection[2]).normalized();
        frame.lightDir[0] = light.x();
        frame.lightDir[1] = light.y();
        frame.lightDir[2] = light.z();
        const QVector3D eye = camera.eye();
        frame.cameraPos[0] = eye.x();
        frame.cameraPos[1] = eye.y();
        frame.cameraPos[2] = eye.z();
        D3D11_MAPPED_SUBRESOURCE mapped {};
        if (SUCCEEDED(context->Map(frameBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &frame, sizeof(frame));
            context->Unmap(frameBuffer.Get(), 0);
        }

        drawMeshes(options);
        drawLines(options);
        return readback();
    }
};

Renderer::Renderer()
    : m_impl(std::make_unique<Impl>())
{
}

Renderer::~Renderer() = default;

QImage Renderer::render(const ScenePtr& scene, const Camera& camera, const QSize& pixels,
    const RenderOptions& options)
{
    return m_impl->render(scene, camera, pixels, options);
}

void Renderer::release()
{
    m_impl->releaseDevice();
}

QString Renderer::lastError() const
{
    return m_impl->error;
}

} // namespace ws::models
