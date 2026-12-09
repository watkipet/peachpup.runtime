// SPDX-License-Identifier: Apache-2.0
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "library.hpp"
#include <peachpup/embedded.hpp>
#include <system_error>

namespace peachpup::runtime {

Library::Library(const std::filesystem::path& path)
    : handle_(LoadLibraryExW(std::filesystem::absolute(path).c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)) {
    if (!handle_) {
        throw std::system_error(GetLastError(), std::system_category(), "cannot load " + path.string());
    }
}

Library::~Library() { FreeLibrary(static_cast<HMODULE>(handle_)); }

void* Library::symbol(const char* name) const noexcept {
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle_), name));
}

std::filesystem::path executable_path() {
    std::wstring path(512, L'\0');
    while (true) {
        const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (size == 0) {
            throw std::system_error(GetLastError(), std::system_category(), "cannot locate the running executable");
        }
        if (size < path.size()) {
            path.resize(size);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

} // namespace peachpup::runtime
