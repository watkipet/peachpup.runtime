// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <peachpup/extensions.h>
#include <peachpup/persistence.hpp>

namespace peachpup::runtime {

// C++ modules use the same compiler, runtime library and PeachPup headers as the host.
using CppModuleEntry = void (*)(const NativeBinding*, BlockPtr*);
using CppCodecEntry = void (*)(GraphCodec*);

} // namespace peachpup::runtime
