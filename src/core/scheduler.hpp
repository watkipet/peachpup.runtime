// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <functional>

namespace peachpup::runtime::detail {

[[nodiscard]] std::size_t worker_count(std::size_t jobs, std::size_t requested);
void dispatch_workers(std::size_t count, const std::function<void()>& work);

} // namespace peachpup::runtime::detail
