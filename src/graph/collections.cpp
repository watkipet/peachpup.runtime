// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

#include <algorithm>
#include <set>
#include <utility>

namespace peachpup::runtime {
namespace {

CollectionPtr ordered(std::vector<Element> elements) {
    return std::make_shared<const Collection>(std::move(elements));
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

BlockPtr work_item(const Element& entry) {
    if (auto failure = std::get_if<Failure>(&entry.signal)) {
        return failed_item(*failure);
    }
    auto block = std::get_if<BlockPtr>(&std::get<Value>(entry.signal));
    if (!block || !*block || !(*block)->contract.inputs.empty() ||
        (*block)->contract.outputs.size() != 1 || !(*block)->is_functional()) {
        return failed_item({entry.name, "expected a functional work block with no inputs and one output", {}});
    }
    return *block;
}

BlockPtr assemble(const Collection& work, const std::string& name) {
    Graph graph;
    std::vector<Port> ports;
    std::string collector = "collect-results";
    for (const auto& entry : work.elements) {
        auto block = work_item(entry);
        ports.push_back({entry.name, block->contract.outputs.front().type});
        graph.children.push_back({entry.name, std::move(block)});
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
    const Contract join_contract{ports, {{"results", Type::collection}}};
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
    return Block::composite(name, {{}, {{"results", Type::collection}}}, std::move(graph));
}

} // namespace

Collection::Collection(std::vector<Element> elements) : elements(std::move(elements)) {
    std::set<std::string_view> names;
    for (const auto& entry : this->elements) {
        if (entry.name.empty() || !names.insert(entry.name).second) {
            throw std::invalid_argument("empty or duplicate collection entry: " + entry.name);
        }
    }
}

BlockPtr Block::agent(std::string name, BlockFactory factory) {
    if (!factory) {
        throw std::invalid_argument("an agent requires a block factory");
    }
    return primitive(std::move(name),
        {{{"items", Type::collection}}, {{"blocks", Type::collection}}},
        [factory = std::move(factory)](const Signals& signals) {
            const auto& items = *std::get<CollectionPtr>(value_at(signals, "items"));
            std::vector<Element> blocks;
            blocks.reserve(items.elements.size());
            for (const auto& entry : items.elements) {
                if (std::holds_alternative<Failure>(entry.signal)) {
                    blocks.push_back(entry);
                    continue;
                }
                try {
                    auto block = factory(std::get<Value>(entry.signal));
                    if (!block) {
                        throw std::invalid_argument("agent produced an empty block");
                    }
                    blocks.push_back({entry.name, Value{std::move(block)}});
                } catch (const std::exception& error) {
                    blocks.push_back({entry.name, Failure{entry.name, error.what(), {}}});
                } catch (...) {
                    blocks.push_back({entry.name, Failure{entry.name, "unknown block factory exception", {}}});
                }
            }
            return Signals{{"blocks", Value{ordered(std::move(blocks))}}};
        });
}

BlockPtr Block::collection(std::string name) {
    auto graph_name = name;
    return primitive(std::move(name),
        {{{"blocks", Type::collection}}, {{"graph", Type::block}}},
        [graph_name = std::move(graph_name)](const Signals& signals) {
            const auto& work = *std::get<CollectionPtr>(value_at(signals, "blocks"));
            return Signals{{"graph", Value{assemble(work, graph_name)}}};
        });
}

BlockPtr Block::execute_collection(std::string name, std::size_t workers) {
    if (workers == 0) {
        throw std::invalid_argument("collection execution requires at least one worker");
    }
    return primitive(std::move(name),
        {{{"graph", Type::block}}, {{"results", Type::collection}}},
        [workers](const Signals& inputs) {
            const auto& graph = std::get<BlockPtr>(value_at(inputs, "graph"));
            const Contract expected{{}, {{"results", Type::collection}}};
            if (graph->contract != expected || !graph->is_functional()) {
                throw std::invalid_argument("expected an executable collection");
            }
            return Runner(graph).read_parallel({}, workers);
        });
}

} // namespace peachpup::runtime
