// SPDX-License-Identifier: Apache-2.0
#include <peachpup/embedded.hpp>
#include <peachpup/extensions.hpp>
#include "../platform/library.hpp"

#include <atomic>
#include <exception>
#include <mutex>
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

using WrapKernel = std::function<Kernel(const Kernel&)>;

BlockPtr retain(const BlockPtr& source, const LibraryPtr& library, Definitions& definitions,
                const WrapKernel& wrap = {});

void retain_values(Signal& signal, const LibraryPtr& library, Definitions& definitions,
                   const WrapKernel& wrap = {}) {
    const auto* value = std::get_if<Value>(&signal);
    if (!value) {
        return;
    }
    if (const auto* block = std::get_if<BlockPtr>(value); block && *block) {
        auto owned = retain(*block, library, definitions, wrap);
        signal = Value{std::move(owned)};
    } else if (const auto* graph = std::get_if<GraphDescriptionPtr>(value); graph && *graph) {
        signal = Value{std::make_shared<const GraphDescription>(**graph)};
    }
}

BlockPtr retain(const BlockPtr& source, const LibraryPtr& library, Definitions& definitions,
                const WrapKernel& wrap) {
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
                children.push_back({child.name, retain(child.block, library, definitions, wrap)});
            }
            block = Block::values_from_children(source->name, std::move(children), source->type_id);
        } else {
            auto signal = stored->front().signal;
            retain_values(signal, library, definitions, wrap);
            block = Block::constant(source->name, source->contract.outputs.front(), std::move(signal));
            if (!source->type_id.empty()) {
                block = block->with_type(source->type_id);
            }
        }
        definitions.emplace(source.get(), block);
        return block;
    }

    Kernel kernel;
    if (source->kernel && wrap) {
        kernel = wrap(source->kernel);
    } else if (source->kernel) {
        // Destroy the module-owned callable before releasing the library.
        struct Residence { LibraryPtr library; BlockPtr implementation; };
        kernel = [resident = Residence{library, source}](const Signals& inputs, const ExecutionContext& context) {
            Signals outputs;
            call_factory([&] { outputs = resident.implementation->kernel(inputs, context); });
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
            graph.children.push_back({child.name, retain(child.block, library, definitions, wrap)});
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

struct NativeImage {
    std::filesystem::path path;
    LibraryPtr library;
    CppModuleEntry cpp;
    pp_library_v1 scalar;

    std::string manifest() const {
        const auto* data = static_cast<const char*>(library->symbol("peachpup_sources_v1"));
        return data ? data : "";
    }

    BlockPtr create(const NativeBinding& binding) const {
        if (cpp) {
            BlockPtr source;
            call_factory([&] { cpp(&binding, &source); });
            if (source) {
                Definitions definitions;
                auto block = retain(source, library, definitions);
                return block->kernel ? block->with_binding(binding) : block;
            }
        }
        if (scalar) {
            if (const auto* block = scalar(bytes(binding.key), binding.version)) {
                return make_scalar_block(*block, binding, library);
            }
        }
        throw std::invalid_argument("native module does not provide " + binding.key);
    }
};

NativeImage load_image(const std::filesystem::path& path, std::shared_ptr<const void> build_owner = {}) {
    struct Residence {
        std::shared_ptr<const void> build;
        Library library;
        Residence(std::shared_ptr<const void> owner, const std::filesystem::path& file)
            : build(std::move(owner)), library(file) {}
    };
    const auto resolved = std::filesystem::canonical(path);
    auto residence = std::make_shared<Residence>(std::move(build_owner), resolved);
    LibraryPtr library(residence, &residence->library);
    auto cpp = reinterpret_cast<CppModuleEntry>(library->symbol("peachpup_native_cpp_v4"));
    auto scalar = reinterpret_cast<pp_library_v1>(library->symbol("peachpup_native_c_v1"));
    if (!cpp && !scalar) {
        throw std::invalid_argument("library has no supported native block entry point: " + resolved.string());
    }
    return {resolved, std::move(library), cpp, scalar};
}

// Match shared definitions in both directions, including those in stored block values.
using MatchedBlocks = std::pair<std::map<const Block*, const Block*>, std::map<const Block*, const Block*>>;
bool same_layout(const Block& old, const Block& next, MatchedBlocks& matched) {
    if (const auto existing = matched.first.find(&old); existing != matched.first.end()) {
        return existing->second == &next;
    }
    if (!matched.second.emplace(&next, &old).second) {
        return false;
    }
    matched.first.emplace(&old, &next);
    if (old.name != next.name || old.contract != next.contract || old.type_id != next.type_id ||
        old.native_binding != next.native_binding || old.handles_invalid != next.handles_invalid ||
        bool(old.kernel) != bool(next.kernel) || bool(old.graph) != bool(next.graph) ||
        bool(old.stored_values()) != bool(next.stored_values())) {
        return false;
    }
    if (old.graph) {
        const auto& children = old.graph->children;
        const auto& replacements = next.graph->children;
        if (old.graph->connections != next.graph->connections || children.size() != replacements.size()) {
            return false;
        }
        for (std::size_t i = 0; i < children.size(); ++i) {
            if (children[i].name != replacements[i].name ||
                !same_layout(*children[i].block, *replacements[i].block, matched)) {
                return false;
            }
        }
    } else if (const auto* stored = old.stored_values()) {
        const auto& left = stored->front().signal;
        const auto& right = next.stored_values()->front().signal;
        if (const auto* value = std::get_if<Value>(&left)) {
            const auto* replacement = std::get_if<Value>(&right);
            if (!replacement) {
                return false;
            }
            if (const auto* block = std::get_if<BlockPtr>(value); block && *block) {
                const auto* other = std::get_if<BlockPtr>(replacement);
                return other && *other && same_layout(**block, **other, matched);
            }
            if (const auto* graph = std::get_if<GraphDescriptionPtr>(value); graph && *graph) {
                const auto* other = std::get_if<GraphDescriptionPtr>(replacement);
                return other && *other && **graph == **other;
            }
        }
        return left == right;
    }
    return true;
}

struct Registration {
    NativeBinding binding;
};

struct ActiveBinding {
    std::weak_ptr<const Registration> registration;
    BlockPtr definition;
    std::vector<Kernel> kernels;
};

struct NativeGeneration {
    NativeImage image;
    std::map<const Registration*, ActiveBinding> bindings;
};

} // namespace

struct NativeModule::Impl {
    explicit Impl(NativeImage image)
        : original_path(image.path), recipe(image.manifest()),
          current(std::make_shared<const NativeGeneration>(NativeGeneration{std::move(image), {}})) {}

    const std::filesystem::path original_path;
    const std::string recipe;
    mutable std::mutex update_mutex;
    mutable std::shared_ptr<const NativeGeneration> current;
};

NativeModule::NativeModule(std::shared_ptr<const Impl> impl) : impl_(std::move(impl)) {}

BlockPtr NativeModule::create(const NativeBinding& binding) const {
    if (binding.key.empty() || binding.version == 0) {
        throw std::invalid_argument("a native implementation requires a key and nonzero version");
    }
    std::lock_guard lock(impl_->update_mutex);
    auto active = std::atomic_load(&impl_->current);
    auto definition = active->image.create(binding);
    auto registration = std::make_shared<const Registration>(Registration{binding});
    ActiveBinding entry{registration, definition, {}};
    Definitions definitions;
    auto block = retain(definition, {}, definitions, [&](const Kernel& kernel) -> Kernel {
        const auto index = entry.kernels.size();
        entry.kernels.push_back(kernel);
        return [state = impl_, registration, index](const Signals& inputs, const ExecutionContext& context) {
            auto generation = std::atomic_load(&state->current);
            return generation->bindings.at(registration.get()).kernels.at(index)(inputs, context);
        };
    });
    // Keep even bindings with no kernels active while their root survives.
    const auto* root = block.get();
    auto ownership = std::make_shared<std::pair<BlockPtr, std::shared_ptr<const Registration>>>(
        std::move(block), registration);
    auto next = std::make_shared<NativeGeneration>(*active);
    std::erase_if(next->bindings, [](const auto& item) { return item.second.registration.expired(); });
    next->bindings.emplace(registration.get(), std::move(entry));
    std::atomic_store(&impl_->current, std::shared_ptr<const NativeGeneration>(std::move(next)));
    return BlockPtr(std::move(ownership), root);
}

std::filesystem::path NativeModule::path() const {
    return impl_->original_path;
}

std::string NativeModule::source_manifest() const {
    return impl_->recipe;
}

void NativeModule::reload(const std::filesystem::path& candidate,
                          const std::function<void()>& before_publish,
                          std::shared_ptr<const void> build_owner) const {
    std::lock_guard lock(impl_->update_mutex);
    auto active = std::atomic_load(&impl_->current);
    const auto resolved = std::filesystem::canonical(candidate);
    if (resolved == active->image.path || (std::filesystem::exists(active->image.path) &&
        std::filesystem::equivalent(resolved, active->image.path))) {
        throw std::invalid_argument("replacement native image requires a fresh path");
    }
    auto next = std::make_shared<NativeGeneration>(NativeGeneration{load_image(resolved, std::move(build_owner)), {}});
    if (!impl_->recipe.empty() && next->image.manifest().empty()) {
        throw std::invalid_argument("rebuilt module is missing peachpup_sources_v1");
    }
    for (const auto& [id, binding] : active->bindings) {
        auto registration = binding.registration.lock();
        if (!registration) {
            continue;
        }
        auto replacement = next->image.create(registration->binding);
        MatchedBlocks matched;
        if (!same_layout(*binding.definition, *replacement, matched)) {
            throw std::invalid_argument("replacement changes the layout of " + registration->binding.key);
        }
        ActiveBinding entry{registration, replacement, {}};
        Definitions definitions;
        (void)retain(replacement, {}, definitions, [&](const Kernel& kernel) {
            entry.kernels.push_back(kernel);
            return kernel;
        });
        next->bindings.emplace(id, std::move(entry));
    }
    if (before_publish) {
        before_publish();
    }
    std::atomic_store(&impl_->current, std::shared_ptr<const NativeGeneration>(std::move(next)));
}

NativeModule EmbeddedRuntime::load_native(const std::filesystem::path& path) const {
    return NativeModule(std::make_shared<NativeModule::Impl>(load_image(path)));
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
