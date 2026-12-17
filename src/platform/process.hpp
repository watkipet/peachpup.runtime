// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace peachpup::runtime::platform {

int run_process(const std::vector<std::string>& arguments, const std::filesystem::path& log);

} // namespace peachpup::runtime::platform
