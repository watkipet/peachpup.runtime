// SPDX-License-Identifier: Apache-2.0
#include <peachpup/persistence.hpp>

#include <algorithm>
#include <map>
#include <utility>

namespace peachpup::runtime {
namespace {

std::vector<DefinitionId> construction_order(const GraphDescription& description) {
    const auto size = description.definitions.size();
    if ((description.version != 1 && description.version != GraphDescription::current_version) ||
        description.root >= size) {
        throw std::invalid_argument("unsupported graph schema version or invalid root definition");
    }

    std::vector<std::size_t> pending(size);
    std::vector<std::vector<DefinitionId>> parents(size);
    std::vector<DefinitionId> order;
    order.reserve(size);
    for (DefinitionId id = 0; id < size; ++id) {
        const auto& definition = description.definitions[id];
        if ((!definition.native &&
             ((!definition.layout && !definition.literal) || definition.binding || definition.handles_invalid)) ||
            (definition.binding && (definition.binding->key.empty() || definition.binding->version == 0)) ||
            (definition.literal && (definition.native || definition.layout)) ||
            (definition.values && (!definition.layout || definition.native))) {
            throw std::invalid_argument("invalid implementation metadata for " + definition.name);
        }
        auto dependency = [&](DefinitionId child) {
            if (child >= size) {
                throw std::invalid_argument("unknown child definition in " + definition.name);
            }
            parents[child].push_back(id);
            ++pending[id];
        };
        if (definition.layout) {
            for (const auto& child : definition.layout->children) {
                dependency(child.definition);
            }
        }
        if (definition.literal) {
            if (const auto* block = std::get_if<DefinitionId>(&*definition.literal)) {
                dependency(*block);
            }
        }
        if (pending[id] == 0) {
            order.push_back(id);
        }
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        for (auto parent : parents[order[i]]) {
            if (--pending[parent] == 0) {
                order.push_back(parent);
            }
        }
    }
    if (order.size() != size) {
        throw std::invalid_argument("cyclic block definition containment");
    }
    // Starting with the root, walk in reverse construction order to see every reachable definition.
    std::vector<bool> reachable(size);
    reachable[description.root] = true;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const auto& definition = description.definitions[*it];
        if (!reachable[*it]) {
            continue;
        }
        if (definition.layout) {
            for (const auto& child : definition.layout->children) {
                reachable[child.definition] = true;
            }
        }
        if (definition.literal) {
            if (const auto* block = std::get_if<DefinitionId>(&*definition.literal)) {
                reachable[*block] = true;
            }
        }
    }
    if (!std::ranges::all_of(reachable, [](bool value) { return value; })) {
        throw std::invalid_argument("unreachable block definition");
    }
    return order;
}

BlockPtr restore_literal(const BlockDescription& definition, const std::vector<BlockPtr>& built) {
    if (definition.contract.outputs.size() != 1 || !definition.contract.inputs.empty() ||
        definition.contract.evaluation != Evaluation::functional) {
        throw std::invalid_argument("invalid constant block contract");
    }
    const auto signal = std::visit([&]<class T>(const T& value) -> Signal {
        if constexpr (std::same_as<T, DefinitionId>) return Value{built.at(value)};
        else if constexpr (std::same_as<T, Failure>) return value;
        else return Value{value};
    }, *definition.literal);
    return Block::constant(definition.name, definition.contract.outputs.front(), signal);
}

BlockPtr restore_modifier(const BlockDescription& definition) {
    const auto& contract = definition.contract;
    if (definition.binding->version != 1 || definition.layout || definition.handles_invalid ||
        contract.inputs.empty()) {
        throw std::invalid_argument("invalid built-in modifier binding");
    }
    auto block = Block::modify(contract.inputs.front().block_type,
        {contract.inputs.begin() + 1, contract.inputs.end()}, definition.binding->configuration);
    if (block->contract != contract) {
        throw std::invalid_argument("invalid built-in modifier contract");
    }
    return block;
}

BlockPtr restore_conditional(const BlockDescription& definition) {
    const auto& contract = definition.contract;
    if (definition.binding->version != 1 || !definition.binding->configuration.empty() ||
        definition.layout || definition.handles_invalid || contract.inputs.size() < 3) {
        throw std::invalid_argument("invalid built-in conditional binding");
    }
    auto block = Block::conditional(definition.name,
        {{contract.inputs.begin() + 3, contract.inputs.end()}, contract.outputs, contract.evaluation});
    if (block->contract != contract) {
        throw std::invalid_argument("invalid built-in conditional contract");
    }
    return block;
}

BlockPtr restore_enumeration(const BlockDescription& definition) {
    const auto& binding = *definition.binding;
    auto block = binding.key == "peachpup.enumerable" ? Block::enumerable(definition.name)
        : binding.key == "peachpup.yield" ? Block::yield(definition.name) : Block::enumerate_next(definition.name);
    if (binding.version != 1 || !binding.configuration.empty() || definition.layout ||
        definition.handles_invalid || block->contract != definition.contract) {
        throw std::invalid_argument("invalid built-in enumeration binding");
    }
    return block;
}

BlockPtr build(const GraphDescription& description, const std::vector<DefinitionId>& order,
               const KernelResolver* resolve) {
    std::vector<BlockPtr> built(description.definitions.size());
    for (auto id : order) {
        const auto& definition = description.definitions[id];
        Kernel kernel;
        if (definition.native) {
            if (definition.binding && definition.binding->key == "peachpup.modify") {
                kernel = restore_modifier(definition)->kernel;
            } else if (definition.binding && definition.binding->key == "peachpup.conditional") {
                kernel = restore_conditional(definition)->kernel;
            } else if (definition.binding && (definition.binding->key == "peachpup.enumerable" ||
                       definition.binding->key == "peachpup.yield" || definition.binding->key == "peachpup.enumerate-next")) {
                kernel = restore_enumeration(definition)->kernel;
            } else if (definition.binding && definition.binding->key == "peachpup.agent") {
                auto agent = Block::agent(definition.name, definition.binding->configuration);
                if (definition.binding->version != 1 || definition.layout || definition.handles_invalid ||
                    agent->contract != definition.contract) {
                    throw std::invalid_argument("invalid built-in agent binding");
                }
                kernel = agent->kernel;
            } else if (!resolve) {
                kernel = [](const Signals&) -> Signals {
                    throw std::logic_error("inspection-only native implementation");
                };
            } else {
                if (!definition.binding || !*resolve) {
                    throw std::invalid_argument("no native implementation binding for " + definition.name);
                }
                kernel = (*resolve)(*definition.binding, definition.contract);
                if (!kernel) {
                    throw std::invalid_argument("unresolved native implementation " + definition.binding->key);
                }
            }
        }

        BlockPtr block;
        if (definition.literal) {
            block = restore_literal(definition, built);
        } else if (definition.layout) {
            Graph graph;
            graph.connections = definition.layout->connections;
            for (const auto& child : definition.layout->children) {
                graph.children.push_back({child.name, built[child.definition]});
            }
            if (definition.values) {
                block = Block::values_from_children(definition.name, std::move(graph.children));
                if (block->contract != definition.contract || block->graph->connections != graph.connections) {
                    throw std::invalid_argument("invalid stored values layout");
                }
            } else {
                block = Block::composite(definition.name, definition.contract, std::move(graph));
            }
            if (kernel) {
                block = block->with_kernel(std::move(kernel), definition.handles_invalid);
            }
        } else {
            block = Block::primitive(definition.name, definition.contract, std::move(kernel),
                                     definition.handles_invalid);
        }
        if (definition.binding) {
            block = block->with_binding(*definition.binding);
        }
        if (!definition.type_id.empty()) {
            block = block->with_type(definition.type_id);
        }
        built[id] = std::move(block);
    }
    return built[description.root];
}

} // namespace

GraphDescriptionPtr describe_graph(const Block& root) {
    auto description = std::make_shared<GraphDescription>();
    std::vector<const Block*> blocks{&root};
    std::map<const Block*, DefinitionId> ids{{&root, 0}};
    auto intern = [&](const Block* block) {
        const auto [entry, inserted] = ids.emplace(block, blocks.size());
        if (inserted) {
            blocks.push_back(block);
        }
        return entry->second;
    };
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const auto& block = *blocks[i];
        BlockDescription definition{block.name, block.contract, {}, static_cast<bool>(block.kernel),
                                    block.handles_invalid, block.native_binding, {}, false, block.type_id};
        if (block.graph) {
            GraphLayout layout;
            layout.connections = block.graph->connections;
            definition.values = block.stored_values() && std::ranges::none_of(block.contract.outputs,
                [](const Port& port) { return port.type == Type::graph_description; });
            for (const auto& child : block.graph->children) {
                layout.children.push_back({child.name, intern(child.block.get())});
            }
            definition.layout = std::move(layout);
        } else if (const auto* stored = block.stored_values()) {
            const auto& signal = stored->front().signal;
            if (const auto* failure = std::get_if<Failure>(&signal)) {
                definition.literal = *failure;
            } else {
                std::visit([&]<class T>(const T& value) {
                    if constexpr (std::same_as<T, BlockPtr>) {
                        definition.literal = intern(value.get());
                    } else if constexpr (std::same_as<T, GraphDescriptionPtr>) {
                        definition.native = true;
                    } else {
                        definition.literal = value;
                    }
                }, std::get<Value>(signal));
            }
        }
        description->definitions.push_back(std::move(definition));
    }
    return description;
}

BlockPtr inspect_graph(const GraphDescription& description) {
    return build(description, construction_order(description), nullptr);
}

BlockPtr restore_graph(const GraphDescription& description, const KernelResolver& resolve) {
    auto order = construction_order(description);
    // Validate all wiring before invoking any external resolver.
    (void)build(description, order, nullptr);
    return build(description, order, &resolve);
}

BlockPtr describe_graph_block() {
    return Block::primitive("Describe PeachPup graph",
        {{{"graph", Type::block}}, {{"description", Type::graph_description}}},
        [](const Signals& inputs) {
            const auto& graph = std::get<BlockPtr>(std::get<Value>(inputs.at("graph")));
            return Signals{{"description", Value{describe_graph(*graph)}}};
        });
}

BlockPtr restore_graph_block(KernelResolver resolve) {
    return Block::primitive("Restore PeachPup graph",
        {{{"description", Type::graph_description}}, {{"graph", Type::block}}},
        [resolve = std::move(resolve)](const Signals& inputs) {
            const auto& graph = std::get<GraphDescriptionPtr>(std::get<Value>(inputs.at("description")));
            return Signals{{"graph", Value{restore_graph(*graph, resolve)}}};
        });
}

} // namespace peachpup::runtime
