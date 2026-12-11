// SPDX-License-Identifier: Apache-2.0
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>

#include "platform.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace peachpup::viewer::platform {
namespace {
SOCKET fd(const Socket& socket) { return static_cast<SOCKET>(socket.handle()); }
int transfer_size(std::size_t size) {
    return static_cast<int>(std::min(size, static_cast<std::size_t>(std::numeric_limits<int>::max())));
}
void check(bool success, const char* operation) {
    if (!success) {
        throw std::system_error(WSAGetLastError(), std::system_category(), operation);
    }
}

class Winsock {
public:
    Winsock() {
        WSADATA data{};
        const auto error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error != 0) {
            throw std::system_error(error, std::system_category(), "initialize graph viewer sockets");
        }
    }
    ~Winsock() { WSACleanup(); }
};
} // namespace

Socket::~Socket() {
    if (*this) {
        closesocket(fd(*this));
    }
}
Socket::Socket(Socket&& socket) noexcept : handle_(std::exchange(socket.handle_, invalid)) {}

Listener listen(std::uint16_t port) {
    static const Winsock winsock;
    const auto handle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    check(handle != INVALID_SOCKET, "create viewer socket");
    Socket socket(handle);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(::bind(handle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "bind graph viewer");
    check(::listen(handle, 16) == 0, "listen for viewer requests");
    int size = sizeof(address);
    check(::getsockname(handle, reinterpret_cast<sockaddr*>(&address), &size) == 0, "read viewer port");
    return {std::move(socket), ntohs(address.sin_port)};
}

Socket accept(const Socket& listener) {
    fd_set waiting;
    FD_ZERO(&waiting);
    FD_SET(fd(listener), &waiting);
    const timeval timeout{0, 150000};
    if (::select(0, &waiting, nullptr, nullptr, &timeout) <= 0) {
        return Socket{};
    }
    const auto handle = ::accept(fd(listener), nullptr, nullptr);
    if (handle == INVALID_SOCKET) {
        return Socket{};
    }
    Socket client(handle);
    const DWORD milliseconds = 350;
    const auto bytes = reinterpret_cast<const char*>(&milliseconds);
    check(::setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, bytes, sizeof(milliseconds)) == 0, "set viewer read timeout");
    check(::setsockopt(handle, SOL_SOCKET, SO_SNDTIMEO, bytes, sizeof(milliseconds)) == 0, "set viewer write timeout");
    return client;
}

std::size_t receive(const Socket& client, std::span<char> bytes) {
    const auto size = ::recv(fd(client), bytes.data(), transfer_size(bytes.size()), 0);
    return size > 0 ? static_cast<std::size_t>(size) : 0;
}
std::size_t send(const Socket& client, std::string_view bytes) {
    const auto size = ::send(fd(client), bytes.data(), transfer_size(bytes.size()), 0);
    return size > 0 ? static_cast<std::size_t>(size) : 0;
}

void open_browser(const std::string& url) {
    const std::wstring address(url.begin(), url.end()); // The loopback URL is ASCII.
    const auto result = ShellExecuteW(nullptr, L"open", address.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<std::intptr_t>(result) <= 32) {
        throw std::runtime_error("the default browser launcher failed");
    }
}
} // namespace peachpup::viewer::platform
