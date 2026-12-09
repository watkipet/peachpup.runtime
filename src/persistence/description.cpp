// SPDX-License-Identifier: Apache-2.0
#include <peachpup/persistence.hpp>

#include <algorithm>
#include <map>
#include <utility>

namespace peachpup::runtime {
namespace {

std::vector<DefinitionId> construction_order(const GraphDescription& description) {
    const auto size = description.definitions.size();
    if (description.version != GraphDescription::current_version || description.root >= size) {
        throw std::invalid_argument("unsupported graph schema version or invalid root definition");
    }

    std::vector<std::size_t> pending(size);
    std::vector<std::vector<DefinitionId>> parents(size);
    std::vector<DefinitionId> order;
    order.reserve(size);
    for (DefinitionId id = 0; id < size; ++id) {
        const auto& definition = description.definitions[id];
        if ((!definition.native &&
             (!definition.layout || definition.binding || definition.handles_invalid)) ||
            (definition.binding && (definition.binding->key.empty() || definition.binding->version == 0))) {
            throw std::invalid_argument("invalid implementation metadata for " + definition.name);
        }
        if (definition.layout) {
            for (const auto& child : definition.layout->children) {
                if (child.definition >= size) {
                    throw std::invalid_argument("unknown child definition in " + definition.name);
                }
                parents[child.definition].push_back(id);
                ++pending[id];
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
        if (reachable[*it] && definition.layout) {
            for (const auto& child : definition.layout->children) {
                reachable[child.definition] = true;
            }
        }
    }
    if (!std::ranges::all_of(reachable, [](bool value) { return value; })) {
        throw std::invalid_argument("unreachable block definition");
    }
    return order;
}

BlockPtr build(const GraphDescription& description, const std::vector<DefinitionId>& order,
               const KernelResolver* resolve) {
    std::vector<BlockPtr> built(description.definitions.size());
    for (auto id : order) {
        const auto& definition = description.definitions[id];
        Kernel kernel;
        if (definition.native) {
            if (!resolve) {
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
        if (definition.layout) {
            Graph graph;
            graph.connections = definition.layout->connections;
            for (const auto& child : definition.layout->children) {
                graph.children.push_back({child.name, built[child.definition]});
            }
            block = Block::composite(definition.name, definition.contract, std::move(graph));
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
        built[id] = std::move(block);
    }
    return built[description.root];
}

} // namespace

GraphDescriptionPtr describe_graph(const Block& root) {
    auto description = std::make_shared<GraphDescription>();
    std::vector<const Block*> blocks{&root};
    std::map<const Block*, DefinitionId> ids{{&root, 0}};
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const auto& block = *blocks[i];
        BlockDescription definition{block.name, block.contract, {}, static_cast<bool>(block.kernel),
                                    block.handles_invalid, block.native_binding};
        if (block.graph) {
            GraphLayout layout;
            layout.connections = block.graph->connections;
            for (const auto& child : block.graph->children) {
                const auto [entry, inserted] = ids.emplace(child.block.get(), blocks.size());
                if (inserted) {
                    blocks.push_back(child.block.get());
                }
                layout.children.push_back({child.name, entry->second});
            }
            definition.layout = std::move(layout);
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
