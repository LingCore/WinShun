#pragma once

#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSurfaceFormat>
#include <QTimer>

#include <d3d11.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <utility>

namespace ws::win {

// Whether the processor draws the windows (Settings::renderer). Not
// QQuickWindow::graphicsApi(): that names the Direct3D there would be, then too.
inline bool drawnByProcessor()
{
    return QQuickWindow::sceneGraphBackend() == QLatin1StringView("software");
}

// Before create(): an alpha channel, for the Mica behind the window, and kept.
// Its colour turns opaque while it is inactive, QQuickWindow::setColor() then
// takes the alpha out of the format, though the swap chain made with it keeps
// its own, and Qt's D3D11 backend logged a warning on every resize after.
//
// Without Mica too (Windows 10): a swap chain without alpha is not scaled, and
// the frame in which its size and the window's differ (every time the window
// grows or shrinks) had the difference filled black: the box typed open in a
// folder flashed black under its rows (GitHub #234). With alpha it is a
// composition swap chain, stretched for that frame.
//
// Drawn by the processor, alpha makes it a layered window. That lets it fade
// (Placement), but once maximized, with a picture smaller than the window by
// the frame that hangs over the screen's edges, the old picture stays on the
// screen, in its corner: none for a window that `maximizes`.
inline void keepAlpha(QQuickWindow* window, bool maximizes = false)
{
    if (maximizes && drawnByProcessor())
        return;
    const auto keep = [window] {
        QSurfaceFormat format = window->requestedFormat();
        if (format.alphaBufferSize() < 8) {
            format.setAlphaBufferSize(8);
            window->setFormat(format);
        }
    };
    keep();
    QObject::connect(window, &QQuickWindow::colorChanged, window, keep);
}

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
