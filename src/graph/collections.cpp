// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

#include <algorithm>
#include <set>
#include <utility>

namespace peachpup::runtime {
namespace {

SequencePtr ordered(std::vector<Element> elements) {
    return std::make_shared<const Sequence>(std::move(elements));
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
    const Contract join_contract{ports, {{"results", Type::sequence}}};
    auto join = Block::primitive("Collect results in input order", join_contract,
        [ports = std::move(ports)](const Signals& inputs) {
            std::vector<Element> elements;
            elements.reserve(ports.size());
            for (const auto& port : ports) {
                elements.push_back({port.name, inputs.at(port.name)});
            }
            return Signals{{"results", Value{ordered(std::move(elements))}}};
        }, true);
    graph.children.push_back({collector, std::move(join)});
    graph.connections.push_back({{collector, "results"}, {"", "results"}});
    return Block::composite(std::move(name), {{}, {{"results", Type::sequence}}}, std::move(graph));
}

Sequence::Sequence(std::vector<Element> elements) : elements(std::move(elements)) {
    std::set<std::string_view> names;
    for (const auto& entry : this->elements) {
        if (entry.name.empty() || !names.insert(entry.name).second) {
            throw std::invalid_argument("empty or duplicate sequence entry: " + entry.name);
        }
    }
}

BlockPtr Block::agent(std::string name, std::string collection_name, BlockFactory factory) {
    if (!factory) {
        throw std::invalid_argument("an agent requires a block factory");
    }
    return primitive(std::move(name),
        {{{"items", Type::sequence}}, {{"graph", Type::block}}},
        [collection_name = std::move(collection_name), factory = std::move(factory)](const Signals& signals) {
            const auto& items = *std::get<SequencePtr>(value_at(signals, "items"));
            std::vector<Child> children;
            children.reserve(items.elements.size());
            for (const auto& entry : items.elements) {
                children.push_back({entry.name, create_work_item(entry, factory)});
            }
            return Signals{{"graph", Value{collection(collection_name, std::move(children))}}};
        });
}

BlockPtr Block::execute_collection(std::string name, std::size_t workers) {
    if (workers == 0) {
        throw std::invalid_argument("collection execution requires at least one worker");
    }
    return primitive(std::move(name),
        {{{"graph", Type::block}}, {{"results", Type::sequence}}},
        [workers](const Signals& inputs) {
            const auto& graph = std::get<BlockPtr>(value_at(inputs, "graph"));
            const Contract expected{{}, {{"results", Type::sequence}}};
            if (!graph->graph || graph->contract != expected) {
                throw std::invalid_argument("expected an executable collection");
            }
            return Runner(graph).read_parallel({}, workers);
        });
}

} // namespace peachpup::runtime
