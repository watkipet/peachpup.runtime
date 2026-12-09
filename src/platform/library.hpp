// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <filesystem>

namespace peachpup::runtime {

class Library {
public:
    explicit Library(const std::filesystem::path& path);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    [[nodiscard]] void* symbol(const char* name) const noexcept;
private:
    void* handle_;
};

} // namespace peachpup::runtime
