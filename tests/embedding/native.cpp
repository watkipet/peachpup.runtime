// SPDX-License-Identifier: Apache-2.0
#include <peachpup/extensions.hpp>

using namespace peachpup::runtime;

extern "C" PEACHPUP_EXPORT void peachpup_native_cpp_v4(const NativeBinding* binding, BlockPtr* block) {
    if ((binding->key != "fixture.factory" && binding->key != "fixture.maker") || binding->version != 1) {
        return;
    }
    auto maker = Block::primitive("Maker", {{}, {{"block", Type::block}}},
        [configuration = binding->configuration](const Signals&, const ExecutionContext& execution) {
            auto source = Block::values("Module data", {{"text", Value{configuration}}});
            auto value = execution.evaluate(source).at("text");
            auto block = Block::primitive("Produced block", {{}, {{"message", Type::text}}},
                [value = std::move(value)](const Signals&) {
                    return Signals{{"message", value}};
                });
            return Signals{{"block", Value{std::move(block)}}};
        });
    maker = maker->with_binding({"fixture.maker", 1, binding->configuration});
    if (binding->key == "fixture.maker") {
        *block = maker;
        return;
    }
    *block = Block::composite("C++ module graph", {{}, {{"graph", Type::block}}},
        {{{"maker", maker}}, {{{"maker", "block"}, {"", "graph"}}}});
}
