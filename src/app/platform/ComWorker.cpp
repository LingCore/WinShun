#include "ComWorker.h"

#include <objbase.h>

#include <utility>

namespace ws {

ComWorker::ComWorker(Apartment apartment, std::function<void()> last)
    : m_apartment(apartment)
    , m_last(std::move(last))
{
}

ComWorker::~ComWorker()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop.request_stop();
    }
    m_wake.notify_all();
    if (m_thread.joinable())
        m_thread.join();
}

void ComWorker::post(std::function<void()> task)
{
    {
        std::lock_guard lock(m_mutex);
        if (m_stop.stop_requested())
            return;
        m_tasks.push_back(std::move(task));
        if (!m_thread.joinable())
            m_thread = std::jthread([this] { run(); });
    }
    m_wake.notify_one();
}

void ComWorker::run()
{
    const std::stop_token stop = m_stop.get_token();
    const DWORD model = m_apartment == Apartment::MultiThreaded ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED;
    const HRESULT com = ::CoInitializeEx(nullptr, model | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, stop, [this] { return !m_tasks.empty(); });
            if (stop.stop_requested())
                break;
            task = std::move(m_tasks.front());
            m_tasks.pop_front();
        }
        try {
            task();
        } catch (...) {
        }
    }
    if (m_last) {
        try {
            m_last();
        } catch (...) {
        }
    }
    if (SUCCEEDED(com))
        ::CoUninitialize();
}

} // namespace ws
