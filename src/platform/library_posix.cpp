// SPDX-License-Identifier: Apache-2.0
#include "library.hpp"
#include <peachpup/embedded.hpp>

#include <dlfcn.h>
#include <stdexcept>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace peachpup::runtime {

Library::Library(const std::filesystem::path& path)
    : handle_(dlopen(std::filesystem::absolute(path).c_str(), RTLD_NOW | RTLD_LOCAL)) {
    if (!handle_) {
        const auto* error = dlerror();
        throw std::runtime_error("cannot load " + path.string() + ": " + (error ? error : "dlopen failed"));
    }
}

Library::~Library() { dlclose(handle_); }

void* Library::symbol(const char* name) const noexcept { return dlsym(handle_, name); }

std::filesystem::path executable_path() {
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) {
        throw std::runtime_error("cannot locate the running executable");
    }
    return std::filesystem::canonical(path.c_str());
#else
    return std::filesystem::canonical("/proc/self/exe");
#endif
}

} // namespace peachpup::runtime
