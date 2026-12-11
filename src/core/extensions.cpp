// SPDX-License-Identifier: Apache-2.0
#include <peachpup/embedded.hpp>
#include <peachpup/extensions.hpp>
#include "../platform/library.hpp"

#include <exception>
#include <utility>

namespace peachpup::runtime {
namespace {

using LibraryPtr = std::shared_ptr<const Library>;
using Definitions = std::map<const Block*, BlockPtr>;

template<class Call>
void call_factory(Call call) {
    try {
        call();
    } catch (const std::exception& error) {
        throw std::runtime_error(error.what());
    } catch (...) {
        throw std::runtime_error("native module factory threw an unknown exception");
    }
}

BlockPtr retain(const BlockPtr& source, const LibraryPtr& library, Definitions& definitions);

void retain_values(Signal& signal, const LibraryPtr& library, Definitions& definitions) {
    const auto* value = std::get_if<Value>(&signal);
    if (!value) {
        return;
    }
    if (const auto* block = std::get_if<BlockPtr>(value); block && *block) {
        auto owned = retain(*block, library, definitions);
        signal = Value{std::move(owned)};
    } else if (const auto* graph = std::get_if<GraphDescriptionPtr>(value); graph && *graph) {
        signal = Value{std::make_shared<const GraphDescription>(**graph)};
    }
}

BlockPtr retain(const BlockPtr& source, const LibraryPtr& library, Definitions& definitions) {
    if (!source) {
        throw std::invalid_argument("module returned an empty block");
    }
    if (auto it = definitions.find(source.get()); it != definitions.end()) {
        return it->second;
    }
    if (const auto* stored = source->stored_values()) {
        BlockPtr block;
        if (source->graph) {
            std::vector<Child> children;
            for (const auto& child : source->graph->children) {
                children.push_back({child.name, retain(child.block, library, definitions)});
            }
            block = Block::values_from_children(source->name, std::move(children), source->type_id);
        } else {
            auto signal = stored->front().signal;
            retain_values(signal, library, definitions);
            block = Block::constant(source->name, source->contract.outputs.front(), std::move(signal));
            if (!source->type_id.empty()) {
                block = block->with_type(source->type_id);
            }
        }
        definitions.emplace(source.get(), block);
        return block;
    }

    Kernel kernel;
    if (source->kernel) {
        // Destroy the module-owned callable before releasing the library.
        struct Residence { LibraryPtr library; BlockPtr implementation; };
        kernel = [resident = Residence{library, source}](const Signals& inputs, const ExecutionContext& context) {
            auto outputs = resident.implementation->kernel(inputs, context);
            Definitions returned;
            for (auto& [port, signal] : outputs) {
                retain_values(signal, resident.library, returned);
            }
            return outputs;
        };
    }

    BlockPtr block;
    if (source->graph) {
        Graph graph;
        graph.connections = source->graph->connections;
        for (const auto& child : source->graph->children) {
            graph.children.push_back({child.name, retain(child.block, library, definitions)});
        }
        block = Block::composite(source->name, source->contract, std::move(graph));
        if (kernel) {
            block = block->with_kernel(std::move(kernel), source->handles_invalid);
        }
    } else {
        block = Block::primitive(source->name, source->contract, std::move(kernel), source->handles_invalid);
    }
    if (source->native_binding) {
        block = block->with_binding(*source->native_binding);
    }
    if (!source->type_id.empty()) {
        block = block->with_type(source->type_id);
    }
    definitions.emplace(source.get(), block);
    return block;
}

Type type_of(pp_scalar_kind type) {
    switch (type) {
    case PP_BOOLEAN: return Type::boolean;
    case PP_INTEGER: return Type::integer;
    case PP_TEXT: return Type::text;
    }
    throw std::invalid_argument("unknown scalar module port type");
}

pp_bytes bytes(std::string_view text) { return {text.data(), text.size()}; }

std::string copied(pp_bytes bytes) {
    if (!bytes.data && bytes.size != 0) {
        throw std::invalid_argument("module returned a null byte buffer");
    }
    return bytes.size == 0 ? std::string{} : std::string(bytes.data, bytes.size);
}

pp_scalar to_scalar(const Value& value, pp_scalar_kind type) {
    pp_scalar result{type, 0, {nullptr, 0}};
    switch (type) {
    case PP_BOOLEAN: result.number = std::get<bool>(value); break;
    case PP_INTEGER: result.number = std::get<std::int64_t>(value); break;
    case PP_TEXT: result.text = bytes(std::get<std::string>(value)); break;
    }
    return result;
}

struct ScalarResponse {
    pp_scalar_kind kind;
    std::optional<Value> value;
    std::string error;
    bool called = false;
    std::exception_ptr exception;
};

void receive_scalar(void* context, const pp_scalar* value, pp_bytes error) noexcept {
    auto& response = *static_cast<ScalarResponse*>(context);
    try {
        if (std::exchange(response.called, true)) {
            throw std::invalid_argument("module returned multiple results");
        }
        if (!value) {
            response.error = copied(error);
            if (response.error.empty()) {
                response.error = "module reported an error";
            }
            return;
        }
        if (value->kind != response.kind) {
            throw std::invalid_argument("module returned the wrong scalar type");
        }
        switch (value->kind) {
        case PP_BOOLEAN:
            if (value->number != 0 && value->number != 1) {
                throw std::invalid_argument("module returned a malformed Boolean");
            }
            response.value = value->number != 0;
            break;
        case PP_INTEGER: response.value = value->number; break;
        case PP_TEXT: response.value = copied(value->text); break;
        }
    } catch (...) {
        response.exception = std::current_exception();
    }
}

BlockPtr make_scalar_block(const pp_scalar_block_v1& definition, NativeBinding binding,
                           LibraryPtr library) {
    if (!definition.name || !definition.input || !definition.output || !definition.evaluate) {
        throw std::invalid_argument("incomplete scalar module descriptor");
    }
    const std::string input = definition.input;
    const std::string output = definition.output;
    auto block = Block::primitive(definition.name,
        {{{input, type_of(definition.input_kind)}}, {{output, type_of(definition.output_kind)}}},
        [library = std::move(library), input, output, evaluate = definition.evaluate,
         input_kind = definition.input_kind, output_kind = definition.output_kind,
         configuration = binding.configuration](const Signals& inputs) {
            auto argument = to_scalar(std::get<Value>(inputs.at(input)), input_kind);
            ScalarResponse result{output_kind, {}, {}, false, {}};
            evaluate(bytes(configuration), &argument, receive_scalar, &result);
            if (result.exception) {
                std::rethrow_exception(result.exception);
            }
            if (!result.value) {
                throw std::runtime_error(result.called ? result.error : "module returned no result");
            }
            return Signals{{output, Value{std::move(*result.value)}}};
        });
    return block->with_binding(std::move(binding));
}

} // namespace

struct NativeModule::Impl {
    LibraryPtr library;
    CppModuleEntry cpp;
    pp_library_v1 scalar;
};

NativeModule::NativeModule(std::shared_ptr<const Impl> impl) : impl_(std::move(impl)) {}

BlockPtr NativeModule::create(const NativeBinding& binding) const {
    if (binding.key.empty() || binding.version == 0) {
        throw std::invalid_argument("a native implementation requires a key and nonzero version");
    }
    if (impl_->cpp) {
        BlockPtr source;
        call_factory([&] { impl_->cpp(&binding, &source); });
        if (source) {
            Definitions definitions;
            auto block = retain(source, impl_->library, definitions);
            return block->kernel ? block->with_binding(binding) : block;
        }
    }
    if (impl_->scalar) {
        if (const auto* block = impl_->scalar(bytes(binding.key), binding.version)) {
            return make_scalar_block(*block, binding, impl_->library);
        }
    }
    throw std::invalid_argument("native module does not provide " + binding.key);
}

NativeModule EmbeddedRuntime::load_native(const std::filesystem::path& path) const {
    auto library = std::make_shared<const Library>(path);
    auto cpp = reinterpret_cast<CppModuleEntry>(library->symbol("peachpup_native_cpp_v4"));
    auto scalar = reinterpret_cast<pp_library_v1>(library->symbol("peachpup_native_c_v1"));
    if (!cpp && !scalar) {
        throw std::invalid_argument("library has no supported native block entry point: " + path.string());
    }
    return NativeModule(std::make_shared<NativeModule::Impl>(NativeModule::Impl{std::move(library), cpp, scalar}));
}

GraphCodec EmbeddedRuntime::load_codec(const std::filesystem::path& path) const {
    auto library = std::make_shared<const Library>(path);
    auto entry = reinterpret_cast<CppCodecEntry>(library->symbol("peachpup_codec_cpp_v4"));
    if (!entry) {
        throw std::invalid_argument("library has no supported graph codec entry point: " + path.string());
    }
    GraphCodec source;
    call_factory([&] { entry(&source); });
    using Ports = std::vector<Port>;
    const Contract encode{Ports{{"description", Type::graph_description}}, Ports{{"document", Type::text}}};
    const Contract decode{Ports{{"document", Type::text}}, Ports{{"description", Type::graph_description}}};
    if (!source.encode || !source.decode || source.encode->contract != encode || source.decode->contract != decode) {
        throw std::invalid_argument("module returned an incompatible graph codec");
    }
    Definitions definitions;
    return {retain(source.encode, library, definitions), retain(source.decode, library, definitions)};
}

} // namespace peachpup::runtime
