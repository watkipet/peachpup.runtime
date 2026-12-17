// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>
#include <peachpup/embedded.hpp>
#include "../core/scheduler.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <set>
#include <utility>

namespace peachpup::runtime {
namespace {
using Address = std::pair<std::string_view, std::string_view>;
using Ports = std::map<std::string_view, const Port*, std::less<>>;

Ports index_ports(const std::vector<Port>& ports) {
    Ports index;
    for (const auto& port : ports) {
        index.emplace(port.name, &port);
    }
    return index;
}

const Port& port_at(const Ports& ports, std::string_view name) {
    auto it = ports.find(name);
    if (it == ports.end()) {
        throw std::invalid_argument("unknown port: " + std::string(name));
    }
    return *it->second;
}

const Child& child_at(const Graph& graph, std::string_view name) {
    auto it = std::ranges::find(graph.children, name, &Child::name);
    if (it == graph.children.end()) {
        throw std::invalid_argument("unknown child: " + std::string(name));
    }
    return *it;
}

void validate_ports(const std::vector<Port>& ports) {
    std::set<std::string> names;
    for (const auto& port : ports) {
        if (port.name.empty() || !names.insert(port.name).second) {
            throw std::invalid_argument("empty or duplicate port name: " + port.name);
        }
        if (port.type != Type::block && !port.block_type.empty()) {
            throw std::invalid_argument("nominal type requires a block port: " + port.name);
        }
        switch (port.type) {
        case Type::boolean:
        case Type::integer:
        case Type::text:
        case Type::block:
        case Type::graph_description:
            break;
        default:
            throw std::invalid_argument("unknown port type");
        }
    }
}

using Dependencies = std::map<std::string_view, std::vector<std::string_view>, std::less<>>;

void visit(const Dependencies& dependencies, std::string_view child,
           std::set<std::string_view>& active, std::set<std::string_view>& checked) {
    if (checked.contains(child)) {
        return;
    }
    if (!active.insert(child).second) {
        throw std::invalid_argument("connection cycle at " + std::string(child));
    }
    if (auto edges = dependencies.find(child); edges != dependencies.end()) {
        for (const auto upstream : edges->second) {
            visit(dependencies, upstream, active, checked);
        }
    }
    active.erase(child);
    checked.insert(child);
}

void validate_graph(const Contract& contract, const Graph& graph) {
    std::map<std::string_view, const Block*, std::less<>> children;
    const auto root_inputs = index_ports(contract.inputs);
    const auto root_outputs = index_ports(contract.outputs);
    std::map<const Block*, std::pair<Ports, Ports>> child_ports;
    std::set<Address> required;
    for (const auto& output : contract.outputs) {
        required.emplace("", output.name);
    }
    for (const auto& child : graph.children) {
        if (!child.block || child.name.empty() || !children.emplace(child.name, child.block.get()).second) {
            throw std::invalid_argument("invalid or duplicate child: " + child.name);
        }
        if (!child_ports.contains(child.block.get())) {
            child_ports.emplace(child.block.get(),
                                std::pair(index_ports(child.block->contract.inputs),
                                          index_ports(child.block->contract.outputs)));
        }
        for (const auto& input : child.block->contract.inputs) {
            required.emplace(child.name, input.name);
        }
    }
    auto lookup_child = [&](const std::string& name) -> const Block* {
        if (name.empty()) {
            return nullptr;
        }
        auto it = children.find(name);
        if (it == children.end()) {
            throw std::invalid_argument("unknown child: " + name);
        }
        return it->second;
    };
    Dependencies dependencies;
    for (const auto& connection : graph.connections) {
        const auto& from = connection.from;
        const auto& to = connection.to;
        const auto* upstream = lookup_child(from.child);
        const auto* downstream = lookup_child(to.child);
        const auto& sources = upstream ? child_ports.at(upstream).second : root_inputs;
        const auto& targets = downstream ? child_ports.at(downstream).first : root_outputs;
        const auto& source = port_at(sources, from.port);
        const auto& target = port_at(targets, to.port);
        if (source.type != target.type ||
            (!target.block_type.empty() && source.block_type != target.block_type)) {
            throw std::invalid_argument("port type mismatch at " + to.child + ":" + to.port);
        }
        if (!required.erase({to.child, to.port})) {
            throw std::invalid_argument("multiple sources at " + to.child + ":" + to.port);
        }
        // A clocked output exposes the previous sample and breaks combinational cycles.
        if (upstream && downstream && downstream->contract.evaluation == Evaluation::functional) {
            dependencies[to.child].push_back(from.child);
        }
    }
    if (!required.empty()) {
        const auto& [child, port] = *required.begin();
        throw std::invalid_argument("missing source at " + std::string(child) + ":" + std::string(port));
    }
    std::set<std::string_view> active, checked;
    for (const auto& child : graph.children) {
        visit(dependencies, child.name, active, checked);
    }
}

bool matches(const Value& value, const Port& port) {
    switch (port.type) {
    case Type::boolean: return std::holds_alternative<bool>(value);
    case Type::integer: return std::holds_alternative<std::int64_t>(value);
    case Type::text: return std::holds_alternative<std::string>(value);
    case Type::block:
        if (auto block = std::get_if<BlockPtr>(&value)) {
            return *block && (port.block_type.empty() || (*block)->type_id == port.block_type);
        }
        return false;
    case Type::graph_description:
        if (auto graph = std::get_if<GraphDescriptionPtr>(&value)) {
            return static_cast<bool>(*graph);
        }
        return false;
    }
    return false;
}

Signal checked_signal(const Signals& signals, const Port& port, const std::string& block) {
    auto it = signals.find(port.name);
    if (it == signals.end()) {
        return Failure{block, "missing value at port " + port.name, {}};
    }
    if (const auto* value = std::get_if<Value>(&it->second); value && !matches(*value, port)) {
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
             Kernel kernel, bool handles_invalid, std::optional<NativeBinding> binding,
             std::shared_ptr<const std::vector<Element>> stored, std::string type)
    : name(std::move(name)), contract(std::move(contract)), graph(std::move(graph)),
      kernel(std::move(kernel)), handles_invalid(handles_invalid), native_binding(std::move(binding)),
      type_id(std::move(type)), stored_(std::move(stored)) {
    if (this->name.empty()) {
        throw std::invalid_argument("a block requires a name");
    }
    if (this->contract.outputs.empty() &&
        (!this->graph || !this->graph->children.empty() || !this->contract.inputs.empty() ||
         !is_functional())) {
        throw std::invalid_argument("only an empty functional composite may have no outputs");
    }
    if (this->contract.evaluation != Evaluation::functional &&
        this->contract.evaluation != Evaluation::clocked) {
        throw std::invalid_argument("unknown evaluation mode");
    }
    validate_ports(this->contract.inputs);
    validate_ports(this->contract.outputs);
}

BlockPtr Block::constant(std::string name, Port output, Signal signal) {
    if (const auto* value = std::get_if<Value>(&signal); value && !matches(*value, output)) {
        throw std::invalid_argument("wrong constant value type at " + output.name);
    }
    auto stored = std::make_shared<const std::vector<Element>>(
        std::vector<Element>{{output.name, std::move(signal)}});
    return BlockPtr(new Block(std::move(name), {{}, {std::move(output)}}, {}, {}, false, {}, std::move(stored)));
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

BlockPtr Block::map(std::string name, BlockPtr item, const std::vector<std::string>& instances) {
    if (instances.empty() || !item || !item->is_functional() ||
        item->contract.inputs.size() != 1 || item->contract.outputs.size() != 1) {
        throw std::invalid_argument("a map requires instances of a functional block with one input and one output");
    }
    const auto& input = item->contract.inputs.front();
    const auto& output = item->contract.outputs.front();
    Contract contract;
    Graph graph;
    for (const auto& instance : instances) {
        contract.inputs.push_back({instance, input.type, input.block_type});
        contract.outputs.push_back({instance, output.type, output.block_type});
        graph.children.push_back({instance, item});
        graph.connections.push_back({{"", instance}, {instance, input.name}});
        graph.connections.push_back({{instance, output.name}, {"", instance}});
    }
    return composite(std::move(name), std::move(contract), std::move(graph));
}

BlockPtr Block::conditional(std::string name, Contract branch) {
    if (branch.evaluation != Evaluation::functional || branch.outputs.empty()) {
        throw std::invalid_argument("a conditional needs a functional branch contract with outputs");
    }
    Contract contract{{{"condition", Type::boolean}, {"when-true", Type::block}, {"when-false", Type::block}},
                      branch.outputs};
    contract.inputs.insert(contract.inputs.end(), branch.inputs.begin(), branch.inputs.end());
    return primitive(std::move(name), std::move(contract),
        [branch = std::move(branch)](const Signals& signals, const ExecutionContext& execution) {
            const bool condition = std::get<bool>(std::get<Value>(signals.at("condition")));
            const auto& selected = std::get<BlockPtr>(std::get<Value>(signals.at(condition ? "when-true" : "when-false")));
            if (!selected || selected->contract != branch) {
                throw std::invalid_argument("selected branch differs from the conditional's contract");
            }
            Signals inputs;
            for (const auto& port : branch.inputs) {
                inputs.emplace(port.name, signals.at(port.name));
            }
            return execution.evaluate(selected, inputs);
        })->with_binding({"peachpup.conditional"});
}

BlockPtr Block::with_kernel(Kernel replacement, bool handles_invalid) const {
    if (!graph || !replacement || !is_functional()) {
        throw std::invalid_argument("native substitution requires a fully functional graph and a kernel");
    }
    return BlockPtr(new Block(name, contract, graph, std::move(replacement), handles_invalid, {}, {}, type_id));
}

BlockPtr Block::with_type(std::string type) const {
    return BlockPtr(new Block(name, contract, graph, kernel, handles_invalid, native_binding, stored_,
                              std::move(type)));
}

BlockPtr Block::without_kernel() const {
    if (!graph) {
        throw std::invalid_argument("only a composite has a logical fallback");
    }
    return BlockPtr(new Block(name, contract, graph, {}, false, {}, stored_, type_id));
}

BlockPtr Block::with_child(std::string_view instance, BlockPtr replacement) const {
    return with_children({{std::string(instance), std::move(replacement)}});
}

BlockPtr Block::with_children(std::vector<Child> replacements) const {
    if (!graph || stored_ || kernel) {
        throw std::invalid_argument("child replacement requires an ordinary composite and a block");
    }
    Graph edited = *graph;
    std::set<std::string_view> changed;
    for (auto& [instance, replacement] : replacements) {
        const auto child = std::ranges::find(edited.children, instance, &Child::name);
        if (!replacement || !changed.insert(instance).second || child == edited.children.end() ||
            child->block->contract != replacement->contract || child->block->type_id != replacement->type_id) {
            throw std::invalid_argument("incompatible or duplicate replacement for child " + instance);
        }
        child->block = std::move(replacement);
    }
    return BlockPtr(new Block(name, contract, std::make_shared<const Graph>(std::move(edited)),
                              kernel, handles_invalid, native_binding, {}, type_id));
}

bool Block::is_functional() const {
    return contract.evaluation == Evaluation::functional &&
        (!graph || std::ranges::all_of(graph->children, [](const Child& child) {
            return child.block->is_functional();
        }));
}

BlockPtr Block::with_binding(NativeBinding binding) const {
    if (!kernel || binding.key.empty() || binding.version == 0) {
        throw std::invalid_argument("a native binding requires a kernel, key and nonzero version");
    }
    return BlockPtr(new Block(name, contract, graph, kernel, handles_invalid, std::move(binding), {}, type_id));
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

namespace detail {

struct Runner::EvaluationFrame {
    struct ResultPort {
        std::size_t job;
        std::string port;
    };
    using Source = std::variant<Signal, ResultPort>;
    using Outputs = std::map<std::string, Source, std::less<>>;

    struct Invocation {
        const Block& block;
        std::string location;
        std::vector<Source> inputs;
    };

    struct Lookup {
        Ports inputs;
        Ports outputs;
        std::map<std::string_view, const Block*, std::less<>> children;
        std::map<Address, const Endpoint*> sources;
    };

    const Block& root;
    const Signals& inputs;
    const Samples& samples;
    std::map<Path, std::size_t> planned;
    std::vector<Invocation> jobs;
    std::map<const Block*, Lookup> indices;

    const Lookup& lookup(const Block& block) {
        auto [it, inserted] = indices.try_emplace(&block);
        auto& index = it->second;
        if (inserted) {
            index.inputs = index_ports(block.contract.inputs);
            index.outputs = index_ports(block.contract.outputs);
            if (block.graph && !block.kernel) {
                for (const auto& child : block.graph->children) {
                    index.children.emplace(child.name, child.block.get());
                }
                for (const auto& connection : block.graph->connections) {
                    index.sources.emplace(Address{connection.to.child, connection.to.port},
                                          &connection.from);
                }
            }
        }
        return index;
    }

    const Block& block_at(const Path& path) {
        const Block* block = &root;
        for (const auto& name : path) {
            const auto& children = lookup(*block).children;
            const auto child = children.find(name);
            if (child == children.end()) {
                throw std::invalid_argument("no executing child named " + name + " in " + block->name);
            }
            block = child->second;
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

    Source input(const Path& path, const Port& port) {
        if (path.empty()) {
            return checked_signal(inputs, port, root.name);
        }
        Path parent = path;
        parent.pop_back();
        const auto& sources = lookup(block_at(parent)).sources;
        return source(parent, *sources.at({path.back(), port.name}));
    }

    Source source(const Path& parent, const Endpoint& endpoint) {
        if (endpoint.child.empty()) {
            return input(parent, port_at(lookup(block_at(parent)).inputs, endpoint.port));
        }
        Path path = parent;
        path.push_back(endpoint.child);
        return output(path, endpoint.port);
    }

    Source output(const Path& path, const std::string& port) {
        const Block& block = block_at(path);
        const Port& spec = port_at(lookup(block).outputs, port);
        if (block.contract.evaluation == Evaluation::clocked) {
            auto it = samples.find(path);
            if (it == samples.end()) {
                return Signal{Failure{location(block, path), "no sample before first trigger", {}}};
            }
            return it->second.at(port);
        }
        return compute(path, block, spec);
    }

    Source compute(const Path& path, const Block& block, const Port& port) {
        if (!block.graph && block.stored_values()) {
            return block.stored_values()->front().signal;
        }
        if (!block.kernel) {
            return source(path, *lookup(block).sources.at({"", port.name}));
        }
        if (auto existing = planned.find(path); existing != planned.end()) {
            return ResultPort{existing->second, port.name};
        }
        Invocation job{block, location(block, path), {}};
        job.inputs.reserve(block.contract.inputs.size());
        for (const auto& spec : block.contract.inputs) {
            job.inputs.push_back(input(path, spec));
        }
        auto id = jobs.size();
        jobs.push_back(std::move(job));
        planned.emplace(path, id);
        return ResultPort{id, port.name};
    }

    static const Signal& resolve(const Source& source, const std::vector<Signals>& results) {
        if (const auto* signal = std::get_if<Signal>(&source)) {
            return *signal;
        }
        const auto& slot = std::get<ResultPort>(source);
        return results[slot.job].at(slot.port);
    }

    Signals invoke(const Invocation& job, const std::vector<Signals>& results) const {
        const auto& block = job.block;
        Signals arguments;
        std::vector<Failure> causes;
        for (std::size_t i = 0; i < job.inputs.size(); ++i) {
            const auto& signal = resolve(job.inputs[i], results);
            if (const auto* error = std::get_if<Failure>(&signal)) {
                causes.push_back(*error);
            }
            arguments.emplace(block.contract.inputs[i].name, signal);
        }
        if (!block.handles_invalid && !causes.empty()) {
            return failed_outputs(block, {job.location, "invalid inputs", std::move(causes)});
        }
        try {
            Signals raw = block.kernel(arguments, ExecutionContext(&Runner::evaluate));
            Signals checked;
            for (const auto& port : block.contract.outputs) {
                checked.emplace(port.name, checked_signal(raw, port, job.location));
            }
            return checked;
        } catch (const std::exception& error) {
            return failed_outputs(block, {job.location, error.what(), {}});
        } catch (...) {
            return failed_outputs(block, {job.location, "unknown kernel exception", {}});
        }
    }

    void execute_parallel(std::size_t count, std::vector<Signals>& results) const {
        std::vector<std::size_t> waiting(jobs.size());
        std::vector<std::vector<std::size_t>> dependents(jobs.size());
        std::vector<std::size_t> ready;
        ready.reserve(jobs.size());
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            for (const auto& input : jobs[i].inputs) {
                if (const auto* upstream = std::get_if<ResultPort>(&input)) {
                    dependents[upstream->job].push_back(i);
                    ++waiting[i];
                }
            }
            if (waiting[i] == 0) {
                ready.push_back(i);
            }
        }

        std::mutex mutex;
        std::condition_variable changed;
        auto remaining = jobs.size();
        std::exception_ptr error;
        auto worker = [&] {
            try {
                std::array<std::size_t, 16> chunk;
                while (true) {
                    std::size_t size;
                    {
                        std::unique_lock lock(mutex);
                        changed.wait(lock, [&] { return error || !ready.empty() || remaining == 0; });
                        if (error || remaining == 0) {
                            return;
                        }
                        size = std::clamp(ready.size() / count, std::size_t{1}, chunk.size());
                        for (std::size_t i = 0; i < size; ++i) {
                            chunk[i] = ready.back();
                            ready.pop_back();
                        }
                    }
                    for (std::size_t i = 0; i < size; ++i) {
                        const auto job = chunk[i];
                        results[job] = invoke(jobs[job], results);
                    }
                    {
                        std::lock_guard lock(mutex);
                        remaining -= size;
                        for (std::size_t i = 0; i < size; ++i) {
                            for (auto dependent : dependents[chunk[i]]) {
                                if (--waiting[dependent] == 0) {
                                    ready.push_back(dependent);
                                }
                            }
                        }
                    }
                    changed.notify_all();
                }
            } catch (...) {
                {
                    std::lock_guard lock(mutex);
                    if (!error) {
                        error = std::current_exception();
                    }
                }
                changed.notify_all();
            }
        };

        dispatch_workers(count, worker);
        if (error) {
            std::rethrow_exception(error);
        }
    }

    Signals execute(const Outputs& ports, std::size_t workers) const {
        std::vector<Signals> results(jobs.size());
        workers = worker_count(jobs.size(), workers);
        if (workers > 1) {
            execute_parallel(workers, results);
        } else {
            for (std::size_t i = 0; i < jobs.size(); ++i) {
                results[i] = invoke(jobs[i], results);
            }
        }
        Signals outputs;
        for (const auto& [name, source] : ports) {
            outputs.emplace(name, resolve(source, results));
        }
        return outputs;
    }
};

Runner::Runner(BlockPtr root) : root_(std::move(root)) {
    if (!root_) {
        throw std::invalid_argument("a runner requires a root block");
    }
}

Signals Runner::read(const Signals& inputs, const std::vector<std::string>& ports) const {
    return read_parallel(inputs, 1, ports);
}

Signals Runner::read_parallel(const Signals& inputs, std::size_t workers,
                              const std::vector<std::string>& ports) const {
    if (workers == 0) {
        throw std::invalid_argument("a read requires at least one worker");
    }
    return read_with_policy(inputs, ports, workers);
}

Signals Runner::evaluate(BlockPtr root, const Signals& inputs, const std::vector<std::string>& ports) {
    return Runner(std::move(root)).read_with_policy(inputs, ports, 0);
}

Signals Runner::read_with_policy(const Signals& inputs, const std::vector<std::string>& ports,
                                 std::size_t workers) const {
    EvaluationFrame frame{*root_, inputs, samples_, {}, {}, {}};
    EvaluationFrame::Outputs outputs;
    for (const auto& port : ports) {
        (void)port_at(frame.lookup(*root_).outputs, port);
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
    return frame.execute(outputs, workers);
}

Signals Runner::trigger(const Signals& inputs, const std::vector<std::string>& path) {
    EvaluationFrame frame{*root_, inputs, samples_, {}, {}, {}};
    const Block& block = frame.block_at(path);
    if (block.contract.evaluation != Evaluation::clocked) {
        throw std::invalid_argument("only clocked blocks accept triggers");
    }
    EvaluationFrame::Outputs requested;
    for (const auto& port : block.contract.outputs) {
        requested.emplace(port.name, frame.compute(path, block, port));
    }
    auto outputs = frame.execute(requested, 1);
    samples_.insert_or_assign(path, outputs);
    return outputs;
}

} // namespace detail

Signals EmbeddedRuntime::evaluate(BlockPtr root, const Signals& inputs,
                                  const std::vector<std::string>& ports) const {
    return detail::Runner::evaluate(std::move(root), inputs, ports);
}
} // namespace peachpup::runtime
