#pragma once

#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>

#include <d3d11.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <utility>

namespace ws::win {

// Returns temporary Direct3D 11 driver command/staging buffers on a hidden
// QQuickWindow back to Windows without destroying the device or scene graph
// (so the next show stays instant). Safe once hidden (Qt's render thread has
// stopped rendering).
inline bool trimD3d11Device(QQuickWindow* window)
{
    if (!window || window->isVisible())
        return false;
    QSGRendererInterface* graphics = window->rendererInterface();
    if (!graphics || graphics->graphicsApi() != QSGRendererInterface::Direct3D11)
        return false;
    auto* device = static_cast<ID3D11Device*>(graphics->getResource(window, QSGRendererInterface::DeviceResource));
    auto* context
        = static_cast<ID3D11DeviceContext*>(graphics->getResource(window, QSGRendererInterface::DeviceContextResource));
    Microsoft::WRL::ComPtr<IDXGIDevice3> dxgi;
    if (!device || !context || FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))))
        return false;
    context->ClearState();
    context->Flush();
    dxgi->Trim();
    return true;
}

// Releases a hidden QQuickWindow's scene graph, swap chain, textures and D3D11
// device while keeping the QML item tree intact; recreated automatically on
// the next show.
inline bool releaseWindowGraphics(QQuickWindow* window)
{
    if (!window || window->isVisible())
        return false;
    const bool graphics = window->isPersistentGraphics();
    const bool sceneGraph = window->isPersistentSceneGraph();
    window->setPersistentGraphics(false);
    window->setPersistentSceneGraph(false);
    window->releaseResources();
    window->setPersistentGraphics(graphics);
    window->setPersistentSceneGraph(sceneGraph);
    return true;
}

// Attaches automatic idle D3D11 trimming (after `trimDelay` hidden) and
// optional full graphics release (after `releaseDelay` hidden, when > 0 ms).
inline void attachIdleGraphics(QQuickWindow* window, std::chrono::milliseconds trimDelay,
    std::chrono::milliseconds releaseDelay = std::chrono::milliseconds(0), std::function<void()> afterRelease = {})
{
    if (!window)
        return;
    QTimer* trimTimer = nullptr;
    if (trimDelay.count() > 0) {
        trimTimer = new QTimer(window);
        trimTimer->setSingleShot(true);
        trimTimer->setInterval(trimDelay);
        QObject::connect(trimTimer, &QTimer::timeout, window, [window] { trimD3d11Device(window); });
    }
    QTimer* releaseTimer = nullptr;
    if (releaseDelay.count() > 0) {
        releaseTimer = new QTimer(window);
        releaseTimer->setSingleShot(true);
        releaseTimer->setInterval(releaseDelay);
        QObject::connect(releaseTimer, &QTimer::timeout, window,
            [window, afterRelease = std::move(afterRelease)] {
                if (releaseWindowGraphics(window) && afterRelease)
                    afterRelease();
            });
    }
    QObject::connect(window, &QWindow::visibleChanged, window, [trimTimer, releaseTimer](bool visible) {
        if (visible) {
            if (trimTimer)
                trimTimer->stop();
            if (releaseTimer)
                releaseTimer->stop();
        } else {
            if (trimTimer)
                trimTimer->start();
            if (releaseTimer)
                releaseTimer->start();
        }
    });
}

} // namespace ws::win
