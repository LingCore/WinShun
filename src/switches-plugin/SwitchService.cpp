#include "SwitchService.h"

#include "SwitchWire.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QPointer>

#include <atomic>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws::switchplugin {

Service::Service(SwitchBackends backends, Protocol& protocol)
    : m_protocol(protocol), m_backends(std::move(backends))
{
    m_worker = std::make_unique<ComWorker>(ComWorker::Apartment::MultiThreaded, [this] {
        for (const auto& backend : m_backends)
            backend->close();
    });
    const QPointer self(this);
    // Audio and radio notifications may arrive on different threads. Queue
    // only one event per burst, retaining all the distinct switch ids.
    static_assert(switchwire::kIds.size() <= 32);
    const auto pending = std::make_shared<std::atomic_uint32_t>(0);
    for (const auto& backend : m_backends) {
        for (const QString& id : backend->ids()) {
            if (switchwire::known(id))
                m_byId.insert(id, backend.get());
        }
        backend->setStopToken(m_worker->stopToken());
        backend->watch([self, pending](const QString& id) {
            const auto& ids = switchwire::kIds;
            const auto at = std::ranges::find(ids, id);
            if (at == ids.end() || pending->fetch_or(1u << (at - ids.begin())) != 0)
                return;
            QMetaObject::invokeMethod(self, [self, pending] {
                const auto changes = pending->exchange(0);
                if (!self)
                    return;
                for (std::size_t i = 0; i < switchwire::kIds.size(); ++i) {
                    if (changes & (1u << i))
                        self->changed(switchwire::kIds[i].toString());
                }
            }, Qt::QueuedConnection);
        });
    }
    m_notify.setSingleShot(true);
    connect(&m_notify, &QTimer::timeout, this, [this] {
        const QStringList ids(m_changed.cbegin(), m_changed.cend());
        m_changed.clear();
        if (!ids.isEmpty() && m_accepting)
            m_protocol.notify(u"systemSwitches/changed"_s, {{u"ids"_s, QJsonArray::fromStringList(ids)}});
    });
    // A real, hidden top-level window receives system broadcasts. Core-only
    // Qt needs no renderer or visible window for the radio/audio service.
    WNDCLASSW cls {};
    cls.lpfnWndProc = &Service::windowProc;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.lpszClassName = L"WinShun.Switches.Events";
    ::RegisterClassW(&cls);
    m_window = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName, L"", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, cls.hInstance, this);
    // Keep awake holding the lid follows another power plan made active
    // (SwitchKeepAwake::read). GUID_ACTIVE_POWERSCHEME, here without INITGUID.
    static constexpr GUID kActiveScheme {0x31f9f286, 0x5084, 0x42fe, {0xb7, 0x20, 0x2b, 0x02, 0x64, 0x99, 0x37, 0x63}};
    if (m_window)
        m_schemeNotify = ::RegisterPowerSettingNotification(m_window, &kActiveScheme, DEVICE_NOTIFY_WINDOW_HANDLE);
}

Service::~Service() { shutdown(); }

LRESULT CALLBACK Service::windowProc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE)
        ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* service = reinterpret_cast<Service*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
    if (service && message == WM_SETTINGCHANGE)
        service->changed(u"theme"_s);
    if (service && message == WM_POWERBROADCAST && wp == PBT_POWERSETTINGCHANGE) {
        service->changed(u"keep-awake"_s); // read again, and the lid held in the new plan
        return TRUE;
    }
    return ::DefWindowProcW(window, message, wp, lp);
}

void Service::changed(const QString& id)
{
    if (!m_accepting || !switchwire::known(id))
        return;
    m_changed.insert(id);
    if (!m_notify.isActive())
        m_notify.start(0);
}

void Service::request(const QJsonValue& id, const QString& method, const QJsonObject& params)
{
    if (method == u"settingsChanged") { // a notification: no id
        configure(params.value(u"settings"_s).toObject());
        return;
    }
    if (method == u"shutdown") {
        shutdown();
        m_protocol.respond(id, QJsonObject {});
        QCoreApplication::quit();
        return;
    }
    if (id.isUndefined() || id.isNull())
        return;
    if (method == u"query") {
        m_protocol.respond(id, QJsonObject {{u"items"_s, QJsonArray {}}});
        return;
    }
    if (method != u"systemSwitches/read" && method != u"systemSwitches/write") {
        m_protocol.fail(id, -32601, u"Unknown method"_s);
        return;
    }
    const QString key = params.value(u"id"_s).toString();
    SwitchBackend* backend = m_byId.value(key);
    if (!m_accepting || !backend || !switchwire::known(key)) {
        m_protocol.fail(id, -32602, u"Unknown switch or provider stopped"_s);
        return;
    }
    const QPointer self(this);
    if (method == u"systemSwitches/read") {
        m_worker->post([self, backend, key, id] {
            const SwitchState state = backend->read(key);
            QMetaObject::invokeMethod(self, [self, id, state] {
                if (self && self->m_accepting)
                    self->m_protocol.respond(id, switchwire::state(state));
            }, Qt::QueuedConnection);
        });
        return;
    }
    const auto intent = switchwire::intent(params.value(u"intent"_s));
    if (!intent || intent->kind == SwitchIntent::Kind::Toggle || intent->kind == SwitchIntent::Kind::OpenSettings) {
        m_protocol.fail(id, -32602, u"An explicit switch intent is required"_s);
        return;
    }
    m_worker->post([self, backend, key, id, intent = *intent] {
        const SwitchWrite result = backend->write(key, intent);
        QMetaObject::invokeMethod(self, [self, backend, key, id, result] {
            if (!self || !self->m_accepting)
                return;
            // The host broadcasts a theme write after updating its own row,
            // so its windows change immediately. Keep-awake timers live here.
            if (result.wrote && key != u"theme")
                backend->written(key);
            self->m_protocol.respond(id, switchwire::write(result));
        }, Qt::QueuedConnection);
    });
}

void Service::configure(const QJsonObject& settings)
{
    if (!m_accepting)
        return;
    std::vector<SwitchBackend*> backends;
    for (const auto& backend : m_backends)
        backends.push_back(backend.get());
    m_worker->post([backends = std::move(backends), settings] {
        for (SwitchBackend* backend : backends)
            backend->configure(settings);
    });
}

void Service::shutdown()
{
    if (!std::exchange(m_accepting, false))
        return;
    if (m_schemeNotify)
        ::UnregisterPowerSettingNotification(std::exchange(m_schemeNotify, nullptr));
    m_notify.stop();
    m_worker.reset(); // stop and close COM on its owner thread
    m_backends.clear(); // release the provider's power request now
    m_byId.clear();
    if (m_window)
        ::DestroyWindow(std::exchange(m_window, nullptr));
}

} // namespace ws::switchplugin
