// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <peachpup/persistence.hpp>

namespace peachpup::runtime::os {

[[nodiscard]] BlockPtr inspect_file(const std::filesystem::path& file, const GraphCodec& codec);
[[nodiscard]] Simulator boot(const std::filesystem::path& file, const GraphCodec& codec,
                             const KernelResolver& resolve = {});

} // namespace peachpup::runtime::os
