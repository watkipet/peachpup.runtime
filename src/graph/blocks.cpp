// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

#include <algorithm>
#include <set>
#include <utility>

namespace peachpup::runtime {
namespace {
using Address = std::pair<std::string, std::string>;

const Port& port_at(const std::vector<Port>& ports, std::string_view name) {
    auto it = std::ranges::find(ports, name, &Port::name);
    if (it == ports.end()) {
        throw std::invalid_argument("unknown port: " + std::string(name));
    }
    return *it;
}

const Child& child_at(const Graph& graph, std::string_view name) {
    auto it = std::ranges::find(graph.children, name, &Child::name);
    if (it == graph.children.end()) {
        throw std::invalid_argument("unknown child: " + std::string(name));
    }
    return *it;
}

const Endpoint& source_at(const Graph& graph, const Endpoint& dest) {
    auto it = std::ranges::find_if(graph.connections, [&](const Connection& connection) {
        return connection.to.child == dest.child && connection.to.port == dest.port;
    });
    if (it == graph.connections.end()) {
        throw std::logic_error("unwired validated graph");
    }
    return it->from;
}

void validate_ports(const std::vector<Port>& ports) {
    std::set<std::string> names;
    for (const auto& port : ports) {
        if (port.name.empty() || !names.insert(port.name).second) {
            throw std::invalid_argument("empty or duplicate port name: " + port.name);
        }
        switch (port.type) {
        case Type::boolean:
        case Type::integer:
        case Type::text:
            break;
        default:
            throw std::invalid_argument("unknown port type");
        }
    }
}

void visit(const Graph& graph, const std::string& child, std::set<std::string>& active,
           std::set<std::string>& checked) {
    // Clocked outputs read the previous sample, so they break dependency cycles.
    if (checked.contains(child) ||
        child_at(graph, child).block->contract.evaluation == Evaluation::clocked) {
        return;
    }
    if (!active.insert(child).second) {
        throw std::invalid_argument("connection cycle at " + child);
    }
    for (const auto& connection : graph.connections) {
        if (connection.to.child == child && !connection.from.child.empty()) {
            visit(graph, connection.from.child, active, checked);
        }
    }
    active.erase(child);
    checked.insert(child);
}

void validate_graph(const Contract& contract, const Graph& graph) {
    std::set<std::string> names;
    for (const auto& child : graph.children) {
        if (!child.block || child.name.empty() || !names.insert(child.name).second) {
            throw std::invalid_argument("invalid or duplicate child: " + child.name);
        }
    }

    std::set<Address> required;
    for (const auto& output : contract.outputs) {
        required.emplace("", output.name);
    }
    for (const auto& child : graph.children) {
        for (const auto& input : child.block->contract.inputs) {
            required.emplace(child.name, input.name);
        }
    }
    for (const auto& connection : graph.connections) {
        const auto& from = connection.from;
        const auto& to = connection.to;
        const auto& sources = from.child.empty()
            ? contract.inputs : child_at(graph, from.child).block->contract.outputs;
        const auto& targets = to.child.empty()
            ? contract.outputs : child_at(graph, to.child).block->contract.inputs;
        if (port_at(sources, from.port).type != port_at(targets, to.port).type) {
            throw std::invalid_argument("port type mismatch at " + to.child + ":" + to.port);
        }
        if (!required.erase({to.child, to.port})) {
            throw std::invalid_argument("multiple sources at " + to.child + ":" + to.port);
        }
    }
    if (!required.empty()) {
        const auto& [child, port] = *required.begin();
        throw std::invalid_argument("missing source at " + child + ":" + port);
    }
    std::set<std::string> active, checked;
    for (const auto& child : graph.children) {
        visit(graph, child.name, active, checked);
    }
}

bool all_functional(const Block& block) {
    if (block.contract.evaluation != Evaluation::functional) {
        return false;
    }
    return !block.graph || std::ranges::all_of(block.graph->children, [](const Child& child) {
        return all_functional(*child.block);
    });
}

bool matches(const Value& value, Type type) {
    switch (type) {
    case Type::boolean: return std::holds_alternative<bool>(value);
    case Type::integer: return std::holds_alternative<std::int64_t>(value);
    case Type::text: return std::holds_alternative<std::string>(value);
    }
    return false;
}

Signal checked_signal(const Signals& signals, const Port& port, const std::string& block) {
    auto it = signals.find(port.name);
    if (it == signals.end()) {
        return Failure{block, "missing value at port " + port.name, {}};
    }
    if (const auto* value = std::get_if<Value>(&it->second); value && !matches(*value, port.type)) {
        return Failure{block, "wrong value type at port " + port.name, {}};
    }
    return it->second;
}

Signals failed_outputs(const Block& block, const Failure& failure) {
    Signals outputs;
    for (const auto& port : block.contract.outputs) {
        outputs.emplace(port.name, failure);
    }
    return outputs;
}
} // namespace

Block::Block(std::string name, Contract contract, std::shared_ptr<const Graph> graph,
             Kernel kernel, bool handles_invalid)
    : name(std::move(name)), contract(std::move(contract)), graph(std::move(graph)),
      kernel(std::move(kernel)), handles_invalid(handles_invalid) {
    if (this->name.empty() || this->contract.outputs.empty()) {
        throw std::invalid_argument("a block requires a name and at least one output");
    }
    if (this->contract.evaluation != Evaluation::functional &&
        this->contract.evaluation != Evaluation::clocked) {
        throw std::invalid_argument("unknown evaluation mode");
    }
    validate_ports(this->contract.inputs);
    validate_ports(this->contract.outputs);
}

BlockPtr Block::primitive(std::string name, Contract contract, Kernel kernel, bool handles_invalid) {
    if (!kernel) {
        throw std::invalid_argument("a primitive requires a kernel");
    }
    return BlockPtr(new Block(std::move(name), std::move(contract), {}, std::move(kernel),
                              handles_invalid));
}

BlockPtr Block::composite(std::string name, Contract contract, Graph graph) {
    auto result = BlockPtr(new Block(std::move(name), std::move(contract),
                                    std::make_shared<const Graph>(std::move(graph)), {}, false));
    validate_graph(result->contract, *result->graph);
    return result;
}

BlockPtr Block::with_kernel(Kernel replacement, bool handles_invalid) const {
    if (!graph || !replacement || !all_functional(*this)) {
        throw std::invalid_argument("native substitution requires a fully functional graph and a kernel");
    }
    return BlockPtr(new Block(name, contract, graph, std::move(replacement), handles_invalid));
}

const Block& inspect(const Block& block, const std::vector<std::string>& path) {
    const Block* current = &block;
    for (const auto& name : path) {
        if (!current->graph) {
            throw std::invalid_argument("no logical child named " + name + " in " + current->name);
        }
        current = child_at(*current->graph, name).block.get();
    }
    return *current;
}

struct Runner::EvaluationFrame {
    const Block& root;
    const Signals& inputs;
    const Samples& samples;
    std::map<Path, Signals> evaluated;
    std::map<Path, Signals> kernel_results;

    const Block& block_at(const Path& path) const {
        const Block* block = &root;
        for (const auto& name : path) {
            if (!block->graph || block->kernel) {
                throw std::invalid_argument("no executing child named " + name + " in " + block->name);
            }
            block = child_at(*block->graph, name).block.get();
        }
        return *block;
    }

    static std::string location(const Block& block, const Path& path) {
        if (path.empty()) {
            return block.name;
        }
        std::string result;
        for (const auto& component : path) {
            result += "/" + component;
        }
        return result;
    }

    Signal input(const Path& path, const Port& port) {
        if (path.empty()) {
            return checked_signal(inputs, port, root.name);
        }
        Path parent = path;
        parent.pop_back();
        const auto& graph = *block_at(parent).graph;
        return source(parent, source_at(graph, {path.back(), port.name}));
    }

    Signal source(const Path& parent, const Endpoint& endpoint) {
        if (endpoint.child.empty()) {
            return input(parent, port_at(block_at(parent).contract.inputs, endpoint.port));
        }
        Path path = parent;
        path.push_back(endpoint.child);
        return output(path, endpoint.port);
    }

    Signal output(const Path& path, const std::string& port) {
        const Block& block = block_at(path);
        const Port& spec = port_at(block.contract.outputs, port);
        if (block.contract.evaluation == Evaluation::clocked) {
            auto it = samples.find(path);
            if (it == samples.end()) {
                return Failure{location(block, path), "no sample before first trigger", {}};
            }
            return it->second.at(port);
        }

        auto& outputs = evaluated[path];
        if (auto it = outputs.find(port); it != outputs.end()) {
            return it->second;
        }
        auto value = compute(path, block, spec);
        outputs.emplace(port, value);
        return value;
    }

    Signal compute(const Path& path, const Block& block, const Port& port) {
        if (!block.kernel) {
            return source(path, source_at(*block.graph, {"", port.name}));
        }
        auto it = kernel_results.find(path);
        if (it == kernel_results.end()) {
            it = kernel_results.emplace(path, invoke(path, block)).first;
        }
        return it->second.at(port.name);
    }

    Signals invoke(const Path& path, const Block& block) {
        const std::string where = location(block, path);
        Signals arguments;
        std::vector<Failure> causes;
        for (const auto& port : block.contract.inputs) {
            Signal signal = input(path, port);
            if (const auto* error = std::get_if<Failure>(&signal)) {
                causes.push_back(*error);
            }
            arguments.emplace(port.name, std::move(signal));
        }
        if (!block.handles_invalid && !causes.empty()) {
            return failed_outputs(block, {where, "invalid inputs", std::move(causes)});
        }
        try {
            Signals raw = block.kernel(arguments);
            Signals checked;
            for (const auto& port : block.contract.outputs) {
                checked.emplace(port.name, checked_signal(raw, port, where));
            }
            return checked;
        } catch (const std::exception& error) {
            return failed_outputs(block, {where, error.what(), {}});
        } catch (...) {
            return failed_outputs(block, {where, "unknown kernel exception", {}});
        }
    }
};

Runner::Runner(BlockPtr root) : root_(std::move(root)) {
    if (!root_) {
        throw std::invalid_argument("a runner requires a root block");
    }
}

Signals Runner::read(const Signals& inputs, const std::vector<std::string>& ports) const {
    EvaluationFrame frame{*root_, inputs, samples_, {}, {}};
    Signals outputs;
    for (const auto& port : ports) {
        (void)port_at(root_->contract.outputs, port);
    }
    if (ports.empty()) {
        for (const auto& port : root_->contract.outputs) {
            outputs.emplace(port.name, frame.output({}, port.name));
        }
    } else {
        for (const auto& port : ports) {
            outputs.emplace(port, frame.output({}, port));
        }
    }
    return outputs;
}

Signals Runner::trigger(const Signals& inputs, const std::vector<std::string>& path) {
    EvaluationFrame frame{*root_, inputs, samples_, {}, {}};
    const Block& block = frame.block_at(path);
    if (block.contract.evaluation != Evaluation::clocked) {
        throw std::invalid_argument("only clocked blocks accept triggers");
    }
    Signals outputs;
    for (const auto& port : block.contract.outputs) {
        outputs.emplace(port.name, frame.compute(path, block, port));
    }
    samples_.insert_or_assign(path, outputs);
    return outputs;
}
} // namespace peachpup::runtime
