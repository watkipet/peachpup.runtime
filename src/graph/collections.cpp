// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

#include <algorithm>
#include <set>
#include <type_traits>
#include <utility>

namespace peachpup::runtime {
namespace {

Type signal_type(const Signal& signal) {
    const auto* value = std::get_if<Value>(&signal);
    if (!value) {
        return Type::text;
    }
    return std::visit([]<class T>(const T&) {
        if constexpr (std::is_same_v<T, bool>) {
            return Type::boolean;
        } else if constexpr (std::is_same_v<T, std::int64_t>) {
            return Type::integer;
        } else if constexpr (std::is_same_v<T, std::string>) {
            return Type::text;
        } else if constexpr (std::is_same_v<T, BlockPtr>) {
            return Type::block;
        } else {
            static_assert(std::is_same_v<T, GraphDescriptionPtr>);
            return Type::graph_description;
        }
    }, *value);
}

const Value& value_at(const Signals& signals, const char* name) {
    return std::get<Value>(signals.at(name));
}

BlockPtr failed_item(Failure failure) {
    return Block::primitive("Invalid work item", {{}, {{"result", Type::text}}},
        [failure = std::move(failure)](const Signals&) {
            return Signals{{"result", failure}};
        });
}

void validate_work_item(const BlockPtr& block) {
    if (!block || !block->contract.inputs.empty() ||
        block->contract.outputs.size() != 1 || !block->is_functional()) {
        throw std::invalid_argument("expected a functional work block with no inputs and one output");
    }
}

BlockPtr create_work_item(const Element& entry, const BlockFactory& factory) {
    if (const auto* failure = std::get_if<Failure>(&entry.signal)) {
        return failed_item(*failure);
    }
    try {
        auto block = factory(std::get<Value>(entry.signal));
        if (!block) {
            throw std::invalid_argument("agent produced an empty block");
        }
        validate_work_item(block);
        return block;
    } catch (const std::exception& error) {
        return failed_item({entry.name, error.what(), {}});
    } catch (...) {
        return failed_item({entry.name, "unknown block factory exception", {}});
    }
}

} // namespace

BlockPtr Block::values(std::string name, std::vector<Element> elements) {
    auto stored = std::make_shared<const std::vector<Element>>(std::move(elements));
    Contract contract;
    Graph graph;
    bool valid = true;
    for (std::size_t i = 0; i < stored->size(); ++i) {
        const auto& [key, signal] = (*stored)[i];
        const auto type = signal_type(signal);
        if (const auto* value = std::get_if<Value>(&signal)) {
            if (const auto* block = std::get_if<BlockPtr>(value)) {
                valid &= static_cast<bool>(*block);
            } else if (const auto* description = std::get_if<GraphDescriptionPtr>(value)) {
                valid &= static_cast<bool>(*description);
            }
        }
        auto child = primitive("Stored value", {{}, {{"value", type}}},
            [stored, i](const Signals&) {
                return Signals{{"value", (*stored)[i].signal}};
            });
        contract.outputs.push_back({key, type});
        graph.children.push_back({key, std::move(child)});
        graph.connections.push_back({{key, "value"}, {"", key}});
    }
    // Each child and its boundary port are generated together. The block
    // constructor validates the names and types on that boundary.
    return BlockPtr(new Block(std::move(name), std::move(contract),
        std::make_shared<const Graph>(std::move(graph)), {}, false, {}, valid ? stored : nullptr));
}

std::vector<Element> read_values(BlockPtr block) {
    if (block && block->stored_values()) {
        return *block->stored_values();
    }
    if (!block || !block->contract.inputs.empty() || !block->is_functional()) {
        throw std::invalid_argument("expected a functional values block with no inputs");
    }
    auto signals = detail::Runner(block).read({});
    std::vector<Element> result;
    result.reserve(block->contract.outputs.size());
    for (const auto& port : block->contract.outputs) {
        result.push_back({port.name, std::move(signals.at(port.name))});
    }
    return result;
}

BlockPtr Block::collection(std::string name, std::vector<Child> children) {
    Graph graph{std::move(children), {}};
    std::vector<Port> ports;
    std::string collector = "collect-results";
    for (const auto& child : graph.children) {
        validate_work_item(child.block);
        ports.push_back({child.name, child.block->contract.outputs.front().type});
    }
    const bool has_collector_name = std::ranges::any_of(ports, [&](const Port& port) {
        return port.name == collector;
    });
    if (has_collector_name) {
        std::set<std::string_view> names;
        for (const auto& port : ports) {
            names.insert(port.name);
        }
        while (names.contains(collector)) {
            collector += '-';
        }
    }
    for (const auto& child : graph.children) {
        graph.connections.push_back({{child.name, child.block->contract.outputs.front().name},
                                     {collector, child.name}});
    }
    const Contract join_contract{ports, {{"results", Type::block}}};
    auto join = Block::primitive("Collect results in input order", join_contract,
        [ports = std::move(ports)](const Signals& inputs) {
            std::vector<Element> elements;
            elements.reserve(ports.size());
            for (const auto& port : ports) {
                elements.push_back({port.name, inputs.at(port.name)});
            }
            return Signals{{"results", Value{values("Collected results", std::move(elements))}}};
        }, true);
    graph.children.push_back({collector, std::move(join)});
    graph.connections.push_back({{collector, "results"}, {"", "results"}});
    return Block::composite(std::move(name), {{}, {{"results", Type::block}}}, std::move(graph));
}

BlockPtr Block::agent(std::string name, std::string collection_name, BlockFactory factory) {
    if (!factory) {
        throw std::invalid_argument("an agent requires a block factory");
    }
    return primitive(std::move(name),
        {{{"items", Type::block}}, {{"graph", Type::block}}},
        [collection_name = std::move(collection_name), factory = std::move(factory)](const Signals& signals) {
            const auto items = read_values(std::get<BlockPtr>(value_at(signals, "items")));
            std::vector<Child> children;
            children.reserve(items.size());
            for (const auto& entry : items) {
                children.push_back({entry.name, create_work_item(entry, factory)});
            }
            return Signals{{"graph", Value{collection(collection_name, std::move(children))}}};
        });
}

BlockPtr Block::execute_collection(std::string name) {
    return primitive(std::move(name),
        {{{"graph", Type::block}}, {{"results", Type::block}}},
        [](const Signals& inputs, const ExecutionContext& context) {
            const auto& graph = std::get<BlockPtr>(value_at(inputs, "graph"));
            const Contract expected{{}, {{"results", Type::block}}};
            if (!graph->graph || graph->contract != expected) {
                throw std::invalid_argument("expected an executable collection");
            }
            return context.evaluate(graph);
        });
}

} // namespace peachpup::runtime
