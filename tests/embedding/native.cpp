// SPDX-License-Identifier: Apache-2.0
#include <peachpup/extensions.hpp>

using namespace peachpup::runtime;

extern "C" PEACHPUP_EXPORT void peachpup_native_cpp_v1(const NativeBinding* binding, BlockPtr* block) {
    if (binding->key != "fixture.factory" || binding->version != 1) {
        return;
    }
    auto maker = Block::primitive("Maker", {{}, {{"block", Type::block}}},
        [configuration = binding->configuration](const Signals&) {
            auto block = Block::primitive("Produced block", {{}, {{"message", Type::text}}},
                [configuration](const Signals&) {
                    return Signals{{"message", Value{configuration}}};
                });
            return Signals{{"block", Value{std::move(block)}}};
        });
    *block = Block::composite("C++ module graph", {{}, {{"graph", Type::block}}},
        {{{"maker", maker}}, {{{"maker", "block"}, {"", "graph"}}}});
}
