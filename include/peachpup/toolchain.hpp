// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace peachpup::runtime {

class NativeModule;
struct NativeBinding;

class NativeToolchain {
public:
    virtual ~NativeToolchain() = default;
    virtual std::string location(const NativeModule&) const { return {}; }
    virtual std::string read(const NativeModule&, const NativeBinding&) = 0;
    virtual std::string apply(const NativeModule&, const NativeBinding&,
                              const std::string& expected, const std::string& edited) = 0;
};

[[nodiscard]] std::shared_ptr<NativeToolchain> cmake_toolchain(std::filesystem::path checkout_directory = {});

} // namespace peachpup::runtime
