// SPDX-License-Identifier: Apache-2.0
#include <peachpup/os.hpp>

namespace peachpup::runtime::os {

BlockPtr inspect_file(const std::filesystem::path& file, const GraphCodec& codec) {
    return inspect_graph(*load_graph(file, codec));
}

Simulator boot(const std::filesystem::path& file, const GraphCodec& codec,
               const KernelResolver& resolve) {
    return Simulator(restore_graph(*load_graph(file, codec), resolve));
}

} // namespace peachpup::runtime::os
