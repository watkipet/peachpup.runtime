// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <string_view>
namespace peachpup::runtime {
[[nodiscard]] std::string_view version() noexcept;
}
