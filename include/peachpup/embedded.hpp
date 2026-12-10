// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <peachpup/persistence.hpp>

namespace peachpup::runtime {

class NativeModule {
public:
    [[nodiscard]] BlockPtr create(const NativeBinding& binding) const;
private:
    friend class EmbeddedRuntime;
    struct Impl;
    explicit NativeModule(std::shared_ptr<const Impl> impl);
    std::shared_ptr<const Impl> impl_;
};

class EmbeddedRuntime {
public:
    [[nodiscard]] Signals evaluate(BlockPtr root, const Signals& inputs = {},
                                   const std::vector<std::string>& ports = {}) const;
    [[nodiscard]] NativeModule load_native(const std::filesystem::path& library) const;
    [[nodiscard]] GraphCodec load_codec(const std::filesystem::path& library) const;
};

[[nodiscard]] std::filesystem::path executable_path();

} // namespace peachpup::runtime
