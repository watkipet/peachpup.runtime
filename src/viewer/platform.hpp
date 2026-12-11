// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace peachpup::viewer::platform {

class Socket {
public:
    static constexpr auto invalid = static_cast<std::uintptr_t>(-1);
    explicit Socket(std::uintptr_t handle = invalid) : handle_(handle) {}
    ~Socket();
    Socket(Socket&& socket) noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    [[nodiscard]] explicit operator bool() const { return handle_ != invalid; }
    [[nodiscard]] std::uintptr_t handle() const { return handle_; }

private:
    std::uintptr_t handle_;
};

struct Listener {
    Socket socket;
    std::uint16_t port;
};

[[nodiscard]] Listener listen(std::uint16_t port);
// Wait briefly for a client. A timeout returns an empty socket.
[[nodiscard]] Socket accept(const Socket& listener);
[[nodiscard]] std::size_t receive(const Socket& client, std::span<char> bytes);
[[nodiscard]] std::size_t send(const Socket& client, std::string_view bytes);
void open_browser(const std::string& url);

} // namespace peachpup::viewer::platform
