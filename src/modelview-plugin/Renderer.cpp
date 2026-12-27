#include "Renderer.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <QCoreApplication>
#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

namespace ws::models {

namespace {

constexpr UINT kSamples = 4; // antialiasing, where the card has it
constexpr DXGI_FORMAT kColorFormat = DXGI_FORMAT_B8G8R8A8_UNORM;

const char* const kMeshShader = R"(
cbuffer Frame : register(b0) {
    float4x4 viewProj;
    float4 lightDir;
    float4 cameraPos;
};
cbuffer Object : register(b1) {
    float4 baseColor;
    float4 params; // x opacity, y 0 plain colour, 1 textured, 2 unlit (wireframe)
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
    if (params.y > 1.5)
        return float4(baseColor.rgb, params.x);
    // Both sides are drawn: the inside of an open mesh is lit as a surface too.
    float3 n = normalize(i.normal) * (front ? 1.0 : -1.0);
    float3 l = normalize(lightDir.xyz);
    float3 v = normalize(cameraPos.xyz - i.world);
    float spec = pow(saturate(dot(n, normalize(l + v))), 48.0) * 0.14;
    float3 albedo = baseColor.rgb;
    if (params.y > 0.5)
        albedo = tex0.Sample(samp0, float2(i.uv.x, 1.0 - i.uv.y)).rgb;
    float3 lit = albedo * (0.30 + 0.60 * saturate(dot(n, l)) + 0.16 * saturate(dot(n, v))) + spec;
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
    std::vector<Submesh> submeshes;
};

QString failed(const QString& what, HRESULT hr)
{
    return u"%1 (0x%2)"_s.arg(what).arg(quint32(hr), 8, 16, QLatin1Char('0'));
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
    UINT samples = 1;

    ComPtr<ID3D11VertexShader> meshVertexShader;
    ComPtr<ID3D11PixelShader> meshPixelShader;
    ComPtr<ID3D11VertexShader> lineVertexShader;
    ComPtr<ID3D11PixelShader> linePixelShader;
    ComPtr<ID3D11InputLayout> meshLayout;
    ComPtr<ID3D11InputLayout> lineLayout;
    ComPtr<ID3D11Buffer> frameBuffer;
    ComPtr<ID3D11Buffer> objectBuffer;
    ComPtr<ID3D11RasterizerState> solid;
    ComPtr<ID3D11RasterizerState> wire;
    ComPtr<ID3D11BlendState> alphaBlend;
    ComPtr<ID3D11DepthStencilState> depthWrite;
    ComPtr<ID3D11DepthStencilState> depthNoWrite;
    ComPtr<ID3D11SamplerState> sampler;

    QSize targetSize;
    ComPtr<ID3D11Texture2D> colorTexture; // multisampled
    ComPtr<ID3D11Texture2D> depthTexture;
    ComPtr<ID3D11Texture2D> resolvedTexture;
    ComPtr<ID3D11Texture2D> stagingTexture;
    ComPtr<ID3D11RenderTargetView> renderTarget;
    ComPtr<ID3D11DepthStencilView> depthView;

    ScenePtr scene;
    std::vector<GpuPart> parts;
    std::vector<ComPtr<ID3D11ShaderResourceView>> textures;
    ComPtr<ID3D11Buffer> lineBuffer;
    UINT gridCount = 0; // the grid's vertices, then three axes of two each

    QString error;

    bool ensureDevice()
    {
        if (device) {
            if (device->GetDeviceRemovedReason() == S_OK)
                return true;
            release(); // the driver restarted: everything anew
        }
        if (createDevice() && createPipeline())
            return true;
        release();
        return false;
    }

    bool createDevice()
    {
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        HRESULT last = E_FAIL;
        for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
            last = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                UINT(std::size(levels)), D3D11_SDK_VERSION, &device, nullptr, &context);
            if (SUCCEEDED(last))
                break;
        }
        if (!device) {
            error = failed(QCoreApplication::translate("Renderer", "无法创建 Direct3D 设备"), last);
            return false;
        }
        UINT quality = 0;
        samples = SUCCEEDED(device->CheckMultisampleQualityLevels(kColorFormat, kSamples, &quality)) && quality > 0
            ? kSamples
            : 1;
        return true;
    }

    bool compile(const char* source, const char* entry, const char* target, ComPtr<ID3DBlob>& blob)
    {
        const HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob.ReleaseAndGetAddressOf(), nullptr);
        if (FAILED(hr)) {
            error = failed(QCoreApplication::translate("Renderer", "着色器编译失败"), hr);
            return false;
        }
        return true;
    }

    bool createPipeline()
    {
        // The feature level 10 shader models run on every card the device
        // above accepts.
        ComPtr<ID3DBlob> vs;
        ComPtr<ID3DBlob> ps;
        if (!compile(kMeshShader, "VSMain", "vs_4_0", vs) || !compile(kMeshShader, "PSMain", "ps_4_0", ps)
            || FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr,
                &meshVertexShader))
            || FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr,
                &meshPixelShader)))
            return false;
        const D3D11_INPUT_ELEMENT_DESC meshElements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, UINT(offsetof(Vertex, position)),
                D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, UINT(offsetof(Vertex, normal)),
                D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, UINT(offsetof(Vertex, uv)), D3D11_INPUT_PER_VERTEX_DATA,
                0},
        };
        if (FAILED(device->CreateInputLayout(meshElements, UINT(std::size(meshElements)), vs->GetBufferPointer(),
                vs->GetBufferSize(), &meshLayout)))
            return false;

        if (!compile(kLineShader, "VSMain", "vs_4_0", vs) || !compile(kLineShader, "PSMain", "ps_4_0", ps)
            || FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr,
                &lineVertexShader))
            || FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr,
                &linePixelShader)))
            return false;
        const D3D11_INPUT_ELEMENT_DESC lineElements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(device->CreateInputLayout(lineElements, UINT(std::size(lineElements)), vs->GetBufferPointer(),
                vs->GetBufferSize(), &lineLayout)))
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
        raster.CullMode = D3D11_CULL_NONE;
        raster.FrontCounterClockwise = TRUE;
        raster.DepthClipEnable = TRUE;
        raster.MultisampleEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&raster, &solid)))
            return false;
        raster.FillMode = D3D11_FILL_WIREFRAME;
        if (FAILED(device->CreateRasterizerState(&raster, &wire)))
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
        sampling.Filter = D3D11_FILTER_ANISOTROPIC;
        sampling.MaxAnisotropy = 8;
        sampling.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        sampling.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        sampling.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sampling.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampling.MaxLOD = D3D11_FLOAT32_MAX;
        return SUCCEEDED(device->CreateSamplerState(&sampling, &sampler));
    }

    bool ensureTarget(const QSize& pixels)
    {
        if (stagingTexture && targetSize == pixels)
            return true;
        releaseTarget();
        D3D11_TEXTURE2D_DESC desc {};
        desc.Width = UINT(pixels.width());
        desc.Height = UINT(pixels.height());
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = kColorFormat;
        desc.SampleDesc.Count = samples;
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

        desc.Format = kColorFormat;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = 0;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &resolvedTexture)))
            return false;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &stagingTexture)))
            return false;

        targetSize = pixels;
        return true;
    }

    void releaseTarget()
    {
        stagingTexture.Reset();
        resolvedTexture.Reset();
        depthView.Reset();
        depthTexture.Reset();
        renderTarget.Reset();
        colorTexture.Reset();
        targetSize = QSize();
    }

    void releaseScene()
    {
        scene.reset();
        parts.clear();
        textures.clear();
        lineBuffer.Reset();
        gridCount = 0;
    }

    void release()
    {
        if (context) {
            context->ClearState(); // lets go of what is still bound
            context->Flush();
        }
        if (ComPtr<IDXGIDevice3> dxgi; device && SUCCEEDED(device.As(&dxgi)))
            dxgi->Trim(); // the driver's own caches too
        releaseTarget();
        releaseScene();
        sampler.Reset();
        depthNoWrite.Reset();
        depthWrite.Reset();
        alphaBlend.Reset();
        wire.Reset();
        solid.Reset();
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
        releaseScene();
        if (!next)
            return true;

        for (const MeshPart& part : next->parts) {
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
            gpu.submeshes = part.submeshes;
            parts.push_back(std::move(gpu));
        }

        textures.resize(next->textures.size());
        for (size_t i = 0; i < next->textures.size(); ++i)
            textures[i] = upload(next->textures[i]);

        buildReferenceLines(*next);
        scene = next;
        return true;
    }

    // With smaller copies of itself (mipmaps), so that a model far away does
    // not shimmer.
    ComPtr<ID3D11ShaderResourceView> upload(const QImage& picture)
    {
        const QImage image = picture.convertToFormat(QImage::Format_ARGB32);
        D3D11_TEXTURE2D_DESC desc {};
        desc.Width = UINT(image.width());
        desc.Height = UINT(image.height());
        desc.ArraySize = 1;
        desc.Format = kColorFormat;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        if (image.isNull() || FAILED(device->CreateTexture2D(&desc, nullptr, &texture))
            || FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)))
            return {};
        context->UpdateSubresource(texture.Get(), 0, nullptr, image.constBits(), UINT(image.bytesPerLine()), 0);
        context->GenerateMips(view.Get());
        return view;
    }

    // Grid at the model's feet plus the three axes at its centre.
    void buildReferenceLines(const ModelScene& model)
    {
        const QVector3D center = model.center();
        const float radius = std::max(model.radius(), 1e-3f);
        const float floorY = model.boundsMin.y() - radius * 0.002f;
        const float step = niceStep(radius * 3.0f / 8.0f);
        const int lines = std::clamp(int(radius * 3.0f / step), 4, 40);
        const float span = float(lines) * step;

        std::vector<LineVertex> vertices;
        const auto push = [&vertices](const QVector3D& a, const QVector3D& b) {
            vertices.push_back({a.x(), a.y(), a.z()});
            vertices.push_back({b.x(), b.y(), b.z()});
        };
        for (int i = -lines; i <= lines; ++i) {
            const float offset = float(i) * step;
            push({center.x() - span, floorY, center.z() + offset}, {center.x() + span, floorY, center.z() + offset});
            push({center.x() + offset, floorY, center.z() - span}, {center.x() + offset, floorY, center.z() + span});
        }
        gridCount = UINT(vertices.size());
        const QVector3D origin(center.x(), floorY, center.z());
        const float length = radius * 1.2f;
        push(origin, origin + QVector3D(length, 0, 0));
        push(origin, origin + QVector3D(0, length, 0));
        push(origin, origin + QVector3D(0, 0, length));

        D3D11_BUFFER_DESC desc {};
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.ByteWidth = UINT(vertices.size() * sizeof(LineVertex));
        const D3D11_SUBRESOURCE_DATA data {vertices.data(), 0, 0};
        if (FAILED(device->CreateBuffer(&desc, &data, &lineBuffer)))
            lineBuffer.Reset();
    }

    void setObject(const QVector4D& color, float opacity, float shading)
    {
        const ObjectConstants object {{color.x(), color.y(), color.z(), color.w()}, {opacity, shading, 0, 0}};
        D3D11_MAPPED_SUBRESOURCE mapped {};
        if (SUCCEEDED(context->Map(objectBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &object, sizeof(object));
            context->Unmap(objectBuffer.Get(), 0);
        }
    }

    void drawMeshes(const RenderOptions& options)
    {
        context->IASetInputLayout(meshLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(meshVertexShader.Get(), nullptr, 0);
        context->PSSetShader(meshPixelShader.Get(), nullptr, 0);
        context->VSSetConstantBuffers(0, 1, frameBuffer.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, frameBuffer.GetAddressOf());
        context->PSSetConstantBuffers(1, 1, objectBuffer.GetAddressOf());
        context->PSSetSamplers(0, 1, sampler.GetAddressOf());
        context->RSSetState(options.wireframe ? wire.Get() : solid.Get());
        const bool dark = luminance(options.background) < 0.5f;
        const QVector4D wireColor = dark ? QVector4D(0.82f, 0.84f, 0.88f, 1) : QVector4D(0.16f, 0.17f, 0.20f, 1);

        // The solid ones first; then the see-through ones over them, which do
        // not hide each other.
        bool hasTransparent = false;
        if (options.wireframe)
            setObject(wireColor, 1.0f, 2.0f);
        for (const bool seeThrough : {false, true}) {
            if (seeThrough && !hasTransparent)
                break;
            context->OMSetDepthStencilState(seeThrough ? depthNoWrite.Get() : depthWrite.Get(), 0);
            for (const GpuPart& part : parts) {
                const UINT stride = sizeof(Vertex);
                const UINT offset = 0;
                context->IASetVertexBuffers(0, 1, part.vertexBuffer.GetAddressOf(), &stride, &offset);
                context->IASetIndexBuffer(part.indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
                for (const Submesh& submesh : part.submeshes) {
                    const Material material
                        = submesh.material >= 0 && size_t(submesh.material) < scene->materials.size()
                        ? scene->materials[size_t(submesh.material)]
                        : Material {};
                    const float opacity = options.wireframe ? 1.0f : material.opacity;
                    if ((opacity < 1.0f) != seeThrough) {
                        if (!seeThrough)
                            hasTransparent = true;
                        continue;
                    }
                    ID3D11ShaderResourceView* view = nullptr;
                    if (!options.wireframe && options.textures && material.texture >= 0
                        && size_t(material.texture) < textures.size())
                        view = textures[size_t(material.texture)].Get();
                    if (!options.wireframe)
                        setObject(QVector4D(material.baseColor, 1.0f), opacity, view ? 1.0f : 0.0f);
                    context->PSSetShaderResources(0, 1, &view);
                    context->DrawIndexed(submesh.indexCount, submesh.firstIndex, 0);
                }
            }
        }
    }

    void drawLines(const RenderOptions& options)
    {
        if (!lineBuffer || (!options.grid && !options.axes))
            return;
        const bool dark = luminance(options.background) < 0.5f;
        context->IASetInputLayout(lineLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        context->VSSetShader(lineVertexShader.Get(), nullptr, 0);
        context->PSSetShader(linePixelShader.Get(), nullptr, 0);
        context->VSSetConstantBuffers(0, 1, frameBuffer.GetAddressOf());
        context->PSSetConstantBuffers(1, 1, objectBuffer.GetAddressOf());
        context->RSSetState(solid.Get());
        context->OMSetDepthStencilState(depthNoWrite.Get(), 0);
        const UINT stride = sizeof(LineVertex);
        const UINT offset = 0;
        context->IASetVertexBuffers(0, 1, lineBuffer.GetAddressOf(), &stride, &offset);
        if (options.grid) {
            setObject(dark ? QVector4D(1, 1, 1, 0.14f) : QVector4D(0, 0, 0, 0.16f), 1.0f, 0.0f);
            context->Draw(gridCount, 0);
        }
        if (options.axes) {
            const QVector4D axisColors[] = {
                QVector4D(0.93f, 0.35f, 0.33f, 0.85f),
                QVector4D(0.40f, 0.80f, 0.44f, 0.85f),
                QVector4D(0.34f, 0.58f, 0.95f, 0.85f),
            };
            for (UINT axis = 0; axis < 3; ++axis) {
                setObject(axisColors[axis], 1.0f, 0.0f);
                context->Draw(2, gridCount + axis * 2);
            }
        }
    }

    QImage readBack()
    {
        if (samples > 1)
            context->ResolveSubresource(resolvedTexture.Get(), 0, colorTexture.Get(), 0, kColorFormat);
        else
            context->CopyResource(resolvedTexture.Get(), colorTexture.Get());
        context->CopyResource(stagingTexture.Get(), resolvedTexture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped {};
        const HRESULT hr = context->Map(stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            error = failed(QCoreApplication::translate("Renderer", "读回渲染结果失败"), hr);
            return {};
        }
        QImage image(targetSize, QImage::Format_RGB32);
        for (int y = 0; y < targetSize.height(); ++y)
            std::memcpy(image.scanLine(y), static_cast<const uchar*>(mapped.pData) + size_t(y) * mapped.RowPitch,
                size_t(targetSize.width()) * 4);
        context->Unmap(stagingTexture.Get(), 0);
        return image;
    }

    QImage render(const ScenePtr& next, const Camera& camera, const QSize& pixels, const RenderOptions& options)
    {
        error.clear();
        if (!next || pixels.isEmpty())
            return {};
        if (!ensureDevice() || !ensureScene(next) || !ensureTarget(pixels)) {
            if (error.isEmpty())
                error = QCoreApplication::translate("Renderer", "显卡内存不够，画不出这个模型");
            releaseScene();
            return {};
        }

        context->OMSetRenderTargets(1, renderTarget.GetAddressOf(), depthView.Get());
        const D3D11_VIEWPORT viewport {0, 0, float(pixels.width()), float(pixels.height()), 0, 1};
        context->RSSetViewports(1, &viewport);
        const float clear[4] = {float(options.background.redF()), float(options.background.greenF()),
            float(options.background.blueF()), 1.0f};
        context->ClearRenderTargetView(renderTarget.Get(), clear);
        context->ClearDepthStencilView(depthView.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        const float blendFactor[4] = {1, 1, 1, 1};
        context->OMSetBlendState(alphaBlend.Get(), blendFactor, 0xffffffff);

        FrameConstants frame {};
        QMatrix4x4 depthFix; // Qt's projection is OpenGL's: depth -1..1 to 0..1
        depthFix.setRow(2, QVector4D(0, 0, 0.5f, 0.5f));
        const QMatrix4x4 viewProjection
            = depthFix * camera.projection(float(pixels.width()) / float(pixels.height())) * camera.view();
        std::memcpy(frame.viewProj, viewProjection.constData(), sizeof(frame.viewProj));
        // The light comes over the viewer's shoulder, so that whatever side is
        // looked at is lit.
        const QVector3D eye = camera.eye();
        const QVector3D forward = (camera.center() - eye).normalized();
        const QVector3D right = QVector3D::crossProduct(forward, QVector3D(0, 1, 0)).normalized();
        const QVector3D up = QVector3D::crossProduct(right, forward);
        const QVector3D light = (-forward * 0.6f + up * 0.65f + right * 0.45f).normalized();
        frame.lightDir[0] = light.x();
        frame.lightDir[1] = light.y();
        frame.lightDir[2] = light.z();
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
        return readBack();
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
    m_impl->release();
}

QString Renderer::lastError() const
{
    return m_impl->error;
}

} // namespace ws::models
