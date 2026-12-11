#include "handoff_win.h"
#include "ITerminalHandoff.h"
#include <objbase.h>
#include <oleauto.h>
#include <wrl/implements.h>
#include <GLFW/glfw3.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <system_error>
#include <utility>

namespace sci {
// REGCLS_SINGLEUSE gives each activated process one initial tab.
struct HandoffInbox {
    std::mutex mutex;
    std::condition_variable ready;
    bool accepting = true, glfwReady = false;
    std::unique_ptr<HandoffConnection> first;
};

namespace {
using namespace Microsoft::WRL;
using Classic = RuntimeClassFlags<ClassicCom>;

class TerminalHandoff final : public RuntimeClass<Classic, ITerminalHandoff3> {
    std::shared_ptr<HandoffInbox> inbox;
  public:
    explicit TerminalHandoff(std::shared_ptr<HandoffInbox> queue) : inbox(std::move(queue)) {}
    HRESULT STDMETHODCALLTYPE EstablishPtyHandoff(HANDLE *in, HANDLE *out, HANDLE signal, HANDLE reference,
                                                  HANDLE server, HANDLE client,
                                                  const TERMINAL_STARTUP_INFO *info) override {
        if (!in || !out)
            return E_POINTER;
        *in = *out = nullptr;
        if (!info)
            return E_POINTER;
        std::lock_guard guard(inbox->mutex);
        if (!inbox->accepting)
            return HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);
        std::wstring_view title;
        if (info->pszTitle)
            title = {info->pszTitle, SysStringLen(info->pszTitle)};
        auto hr = prepareHandoff(in, out, signal, reference, server, client, title, inbox->first);
        if (SUCCEEDED(hr)) {
            inbox->accepting = false;
            if (inbox->glfwReady)
                glfwPostEmptyEvent();
            else
                inbox->ready.notify_one();
        }
        return hr;
    }
};

class Factory final : public RuntimeClass<Classic, IClassFactory> {
    std::shared_ptr<HandoffInbox> inbox;
  public:
    explicit Factory(std::shared_ptr<HandoffInbox> queue) : inbox(std::move(queue)) {}
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID iid, void **result) override {
        if (!result)
            return E_POINTER;
        *result = nullptr;
        if (outer)
            return CLASS_E_NOAGGREGATION;
        auto object = Make<TerminalHandoff>(inbox);
        return object ? object->QueryInterface(iid, result) : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }
};

void require(HRESULT hr, const char *operation) {
    if (FAILED(hr))
        throw std::system_error(hr, std::system_category(), operation);
}
} // namespace

HandoffServer::HandoffServer() : inbox(std::make_shared<HandoffInbox>()) {
    constexpr CLSID clsid{0x9a1c56fa, 0x5f3f, 0x471c, {0x9d, 0xf6, 0x68, 0x11, 0xf2, 0x6c, 0x19, 0x8b}};
    auto factory = Microsoft::WRL::Make<Factory>(inbox);
    if (!factory)
        throw std::bad_alloc();
    require(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "initialize terminal handoff");
    auto hr = CoRegisterClassObject(clsid, factory.Get(), CLSCTX_LOCAL_SERVER, REGCLS_SINGLEUSE, &cookie);
    if (FAILED(hr)) {
        CoUninitialize();
        require(hr, "register terminal handoff");
    }
}
HandoffServer::~HandoffServer() {
    if (cookie)
        CoRevokeClassObject(cookie);
    CoUninitialize();
}

std::unique_ptr<HandoffConnection> HandoffServer::wait(bool glfwReady) {
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + seconds(30);
    std::unique_lock lock(inbox->mutex);
    inbox->glfwReady = glfwReady;
    if (glfwReady) {
        while (!inbox->first) {
            const auto remaining = duration<double>(deadline - steady_clock::now()).count();
            if (remaining <= 0)
                break;
            lock.unlock();
            glfwWaitEventsTimeout(remaining);
            lock.lock();
        }
    } else {
        // A headless activation also times out quietly.
        inbox->ready.wait_until(lock, deadline, [&] { return bool(inbox->first); });
    }
    inbox->accepting = false;
    auto first = std::move(inbox->first);
    lock.unlock();
    CoRevokeClassObject(std::exchange(cookie, 0));
    return first;
}
} // namespace sci
