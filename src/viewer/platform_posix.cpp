// SPDX-License-Identifier: Apache-2.0
#include "platform.hpp"

#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>

extern char** environ;

namespace peachpup::viewer::platform {
namespace {
int fd(const Socket& socket) { return static_cast<int>(socket.handle()); }

void check(int result, const char* operation) {
    if (result < 0) {
        throw std::system_error(errno, std::generic_category(), operation);
    }
}

bool browser_started(pid_t child) {
    int status{};
    pid_t result;
    do {
        result = waitpid(child, &status, 0);
    } while (result == -1 && errno == EINTR);
    return result != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
} // namespace

Socket::~Socket() {
    if (*this) {
        ::close(fd(*this));
    }
}
Socket::Socket(Socket&& socket) noexcept : handle_(std::exchange(socket.handle_, invalid)) {}

Listener listen(std::uint16_t port) {
    const auto handle = ::socket(AF_INET, SOCK_STREAM, 0);
    check(handle, "create viewer socket");
    Socket socket(handle);
    check(::fcntl(handle, F_SETFD, FD_CLOEXEC), "configure listener descriptor");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(::bind(handle, reinterpret_cast<sockaddr*>(&address), sizeof(address)), "bind graph viewer");
    check(::listen(handle, 16), "listen for viewer requests");
    socklen_t size = sizeof(address);
    check(::getsockname(handle, reinterpret_cast<sockaddr*>(&address), &size), "read viewer port");
    return {std::move(socket), ntohs(address.sin_port)};
}

Socket accept(const Socket& listener) {
    pollfd waiting{fd(listener), POLLIN, 0};
    if (::poll(&waiting, 1, 150) <= 0 || !(waiting.revents & POLLIN)) {
        return Socket{};
    }
    const auto handle = ::accept(fd(listener), nullptr, nullptr);
    if (handle < 0) {
        return Socket{};
    }
    Socket client(handle);
    check(::fcntl(handle, F_SETFD, FD_CLOEXEC), "configure client descriptor");
    const timeval timeout{0, 350000};
    check(::setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)), "set viewer read timeout");
    check(::setsockopt(handle, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)), "set viewer write timeout");
#ifdef SO_NOSIGPIPE
    const int enabled = 1;
    check(::setsockopt(handle, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)), "configure viewer socket");
#endif
    return client;
}

std::size_t receive(const Socket& client, std::span<char> bytes) {
    const auto size = ::recv(fd(client), bytes.data(), bytes.size(), 0);
    return size > 0 ? static_cast<std::size_t>(size) : 0;
}
std::size_t send(const Socket& client, std::string_view bytes) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    const auto size = ::send(fd(client), bytes.data(), bytes.size(), flags);
    return size > 0 ? static_cast<std::size_t>(size) : 0;
}

void open_browser(const std::string& url) {
#ifdef __APPLE__
    std::string program = "/usr/bin/open";
#else
    std::string program = "xdg-open";
#endif
    std::string address = url;
    char* arguments[]{program.data(), address.data(), nullptr};
    pid_t child{};
    const auto error = posix_spawnp(&child, program.c_str(), nullptr, nullptr, arguments, environ);
    if (error != 0) {
        throw std::system_error(error, std::generic_category(), "launch the default browser");
    }
#ifdef __APPLE__
    if (!browser_started(child)) {
        throw std::runtime_error("the default browser launcher failed");
    }
#else
    // Some desktop launchers wait for the browser itself to exit.
    std::thread([child] { (void)browser_started(child); }).detach();
#endif
}
} // namespace peachpup::viewer::platform
