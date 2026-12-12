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

void validate_agent_factory(const BlockPtr& factory) {
    if (!factory || !factory->graph || !factory->is_functional() || factory->contract.inputs.size() != 1 ||
        factory->contract.outputs.size() != 1 || factory->contract.outputs.front().type != Type::block) {
        throw std::invalid_argument("an agent needs a functional factory with one input and one block output");
    }
}

Signals generate_work(const Signals& signals, const ExecutionContext& execution,
                      const std::string& collection_name, const BlockPtr& factory) {
    const auto& input = factory->contract.inputs.front().name;
    const auto& output = factory->contract.outputs.front().name;
    BlockFactory create = [&](const Value& item) {
        auto results = execution.evaluate(factory, {{input, item}});
        auto& signal = results.at(output);
        if (const auto* failure = std::get_if<Failure>(&signal)) {
            return failed_item(*failure);
        }
        return std::get<BlockPtr>(std::get<Value>(signal));
    };
    const auto items = read_values(std::get<BlockPtr>(value_at(signals, "items")));
    std::vector<Child> children;
    children.reserve(items.size());
    for (const auto& entry : items) {
        children.push_back({entry.name, create_work_item(entry, create)});
    }
    return {{"graph", Value{Block::collection(collection_name, std::move(children))}}};
}

} // namespace

BlockPtr Block::values(std::string name, std::vector<Element> elements, std::string type) {
    std::vector<Child> children;
    children.reserve(elements.size());
    for (auto& [key, signal] : elements) {
        auto field_type = signal_type(signal);
        std::string block_type;
        if (const auto* value = std::get_if<Value>(&signal)) {
            if (const auto* block = std::get_if<BlockPtr>(value)) {
                if (*block) block_type = (*block)->type_id;
                else signal = Failure{"/" + key, "wrong value type at port value", {}};
            } else if (const auto* description = std::get_if<GraphDescriptionPtr>(value); description && !*description) {
                signal = Failure{"/" + key, "wrong value type at port value", {}};
            }
        }
        auto child = constant("Stored value", {"value", field_type, std::move(block_type)}, std::move(signal));
        children.push_back({std::move(key), std::move(child)});
    }
    return values_from_children(std::move(name), std::move(children), std::move(type));
}

BlockPtr Block::values_from_children(std::string name, std::vector<Child> children, std::string type) {
    Contract contract;
    Graph graph{std::move(children), {}};
    auto stored = std::make_shared<std::vector<Element>>();
    stored->reserve(graph.children.size());
    for (const auto& [key, child] : graph.children) {
        if (!child || child->graph || !child->stored_values()) {
            throw std::invalid_argument("stored field requires a constant block: " + key);
        }
        const auto& output = child->contract.outputs.front();
        contract.outputs.push_back({key, output.type, output.block_type});
        graph.connections.push_back({{key, output.name}, {"", key}});
        stored->push_back({key, child->stored_values()->front().signal});
    }
    return BlockPtr(new Block(std::move(name), std::move(contract),
        std::make_shared<const Graph>(std::move(graph)), {}, false, {}, std::move(stored), std::move(type)));
}

BlockPtr Block::with_values(const Signals& changes) const {
    if (!stored_) {
        throw std::invalid_argument("block has no stored properties");
    }
    if (!graph) {
        if (changes.size() != 1 || !changes.contains(contract.outputs.front().name)) {
            throw std::invalid_argument("constant modification requires its one stored property");
        }
        return constant(name, contract.outputs.front(), changes.begin()->second)->with_type(type_id);
    }
    auto children = graph->children;
    for (const auto& [key, signal] : changes) {
        const auto child = std::ranges::find(children, key, &Child::name);
        if (child == children.end()) {
            throw std::invalid_argument("unknown stored property " + key);
        }
        const auto& original = child->block;
        auto edited = constant(original->name, original->contract.outputs.front(), signal);
        if (!original->type_id.empty()) {
            edited = edited->with_type(original->type_id);
        }
        child->block = std::move(edited);
    }
    return values_from_children(name, std::move(children), type_id);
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
        auto port = child.block->contract.outputs.front();
        port.name = child.name;
        ports.push_back(std::move(port));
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

BlockPtr Block::agent(std::string name, std::string collection_name, BlockPtr factory) {
    validate_agent_factory(factory);
    return primitive(std::move(name), {{{"items", Type::block}}, {{"graph", Type::block}}},
        [collection_name = std::move(collection_name), factory = std::move(factory)](
            const Signals& signals, const ExecutionContext& execution) {
            return generate_work(signals, execution, collection_name, factory);
        });
}

BlockPtr Block::agent(std::string name, std::string collection_name) {
    const NativeBinding binding{"peachpup.agent", 1, collection_name};
    return primitive(std::move(name),
        {{{"items", Type::block}, {"factory", Type::block}}, {{"graph", Type::block}}},
        [collection_name = std::move(collection_name)](const Signals& signals, const ExecutionContext& execution) {
            const auto& factory = std::get<BlockPtr>(value_at(signals, "factory"));
            validate_agent_factory(factory);
            return generate_work(signals, execution, collection_name, factory);
        })->with_binding(binding);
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
