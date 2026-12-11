#pragma once
#include <windows.h>
#include <memory>
#include <string>
#include <string_view>

namespace sci {
inline constexpr char handoffClsid[] = "{9A1C56FA-5F3F-471C-9DF6-6811F26C198B}";

struct HandoffConnection {
    HandoffConnection() = default;
    HandoffConnection(const HandoffConnection &) = delete;
    HandoffConnection &operator=(const HandoffConnection &) = delete;
    ~HandoffConnection();
    HPCON console = nullptr;
    HANDLE input = nullptr, output = nullptr, client = nullptr;
    std::string title;
};

HRESULT prepareHandoff(HANDLE *in, HANDLE *out, HANDLE signal, HANDLE reference, HANDLE server, HANDLE client,
                       std::wstring_view title, std::unique_ptr<HandoffConnection> &connection) noexcept;

struct HandoffInbox;
class HandoffServer {
  public:
    HandoffServer();
    HandoffServer(const HandoffServer &) = delete;
    HandoffServer &operator=(const HandoffServer &) = delete;
    ~HandoffServer();
    std::unique_ptr<HandoffConnection> wait(bool glfwReady);
  private:
    std::shared_ptr<HandoffInbox> inbox;
    DWORD cookie = 0;
};
} // namespace sci
