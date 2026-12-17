// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <peachpup/persistence.hpp>

namespace peachpup::runtime {

class NativeModule {
public:
    [[nodiscard]] BlockPtr create(const NativeBinding& binding) const;
    [[nodiscard]] std::filesystem::path path() const;
    [[nodiscard]] std::string source_manifest() const;
    // Validate active bindings, run the callback, then publish the replacement image.
    // Keep the optional build directory owner alive until the image unloads.
    void reload(const std::filesystem::path& candidate, const std::function<void()>& before_publish,
                std::shared_ptr<const void> build_owner = {}) const;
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
