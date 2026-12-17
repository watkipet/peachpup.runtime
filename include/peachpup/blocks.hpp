// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace peachpup::runtime {

enum class Type { boolean, integer, text, block, graph_description };
enum class Evaluation { functional, clocked };

class Block;
class Simulator;
struct GraphDescription;
using BlockPtr = std::shared_ptr<const Block>;
using GraphDescriptionPtr = std::shared_ptr<const GraphDescription>;
using Value = std::variant<bool, std::int64_t, std::string, BlockPtr, GraphDescriptionPtr>;

struct Failure {
    std::string block;
    std::string message;
    std::vector<Failure> causes;
    bool operator==(const Failure&) const = default;
};

using Signal = std::variant<Value, Failure>;
using Signals = std::map<std::string, Signal, std::less<>>;
using BlockFactory = std::function<BlockPtr(const Value&)>;

namespace detail {
class Runner;
}

class ExecutionContext {
public:
    // Evaluate dynamically generated work in the current runtime scope.
    [[nodiscard]] Signals evaluate(BlockPtr root, const Signals& inputs = {},
                                   const std::vector<std::string>& ports = {}) const {
        return dispatch_(std::move(root), inputs, ports);
    }

private:
    friend class detail::Runner;
    using Dispatch = Signals (*)(BlockPtr, const Signals&, const std::vector<std::string>&);
    explicit ExecutionContext(Dispatch dispatch) : dispatch_(dispatch) {}
    Dispatch dispatch_;
};

class Kernel {
public:
    Kernel() = default;

    template<class Function>
        requires (!std::same_as<std::remove_cvref_t<Function>, Kernel> &&
                  (std::invocable<Function&, const Signals&, const ExecutionContext&> ||
                   std::invocable<Function&, const Signals&>))
    Kernel(Function&& function) {
        if constexpr (std::invocable<Function&, const Signals&, const ExecutionContext&>) {
            function_ = std::forward<Function>(function);
        } else {
            function_ = [function = std::forward<Function>(function)](
                const Signals& inputs, const ExecutionContext&) mutable { return function(inputs); };
        }
    }

    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(function_); }
    Signals operator()(const Signals& inputs, const ExecutionContext& context) const {
        return function_(inputs, context);
    }

private:
    std::function<Signals(const Signals&, const ExecutionContext&)> function_;
};

struct Element {
    std::string name;
    Signal signal;
};

struct Port {
    std::string name;
    Type type;
    std::string block_type{};
    bool operator==(const Port&) const = default;
};

struct Contract {
    std::vector<Port> inputs;
    std::vector<Port> outputs;
    Evaluation evaluation = Evaluation::functional;
    bool operator==(const Contract&) const = default;
};

struct Child {
    std::string name;
    BlockPtr block;
};

struct Endpoint {
    // An empty child name refers to the enclosing block's boundary.
    std::string child;
    std::string port;
    bool operator==(const Endpoint&) const = default;
};

struct Connection {
    Endpoint from;
    Endpoint to;
    bool operator==(const Connection&) const = default;
};

struct Graph {
    std::vector<Child> children;
    std::vector<Connection> connections;
};

struct NativeBinding {
    std::string key;
    std::uint32_t version = 1;
    std::string configuration;
    bool operator==(const NativeBinding&) const = default;
};

class Block final {
public:
    static BlockPtr primitive(std::string name, Contract contract, Kernel kernel,
                              bool handles_invalid = false);
    static BlockPtr composite(std::string name, Contract contract, Graph graph);
    static BlockPtr constant(std::string name, Port output, Signal signal);
    // Wire one instance of a functional, single-input, single-output block per name.
    // Both boundary ports for an instance use its name. The batch must be nonempty.
    static BlockPtr map(std::string name, BlockPtr item, const std::vector<std::string>& instances);
    // Take Boolean condition and branch blocks on when-true and when-false.
    // Forward data inputs to the selected functional branch and return its outputs.
    static BlockPtr conditional(std::string name, Contract branch);
    // A pull enumerable holds a producer and its current block-valued state.
    static BlockPtr enumerable(std::string name);
    static BlockPtr enumerate_next(std::string name);
    // Finish a producer step with an item and the state for the next request, or with EOF.
    static BlockPtr yield(std::string name);
    static BlockPtr yield_item(BlockPtr item, BlockPtr state);
    static BlockPtr enumeration_end();
    // Expose each named signal through a child block and a boundary port.
    static BlockPtr values(std::string name, std::vector<Element> elements, std::string type_id = {});
    static BlockPtr values_from_children(std::string name, std::vector<Child> children,
                                         std::string type_id = {});
    // A modifier takes a nominally typed "template" and one input per selected field.
    static BlockPtr modify(std::string type_id, std::vector<Port> fields, std::string member = {});
    static BlockPtr factory(std::string name, BlockPtr prototype, std::vector<Port> fields,
                            std::string member = {});
    static BlockPtr factory(std::string name, std::string type_id, std::vector<Port> fields,
                            std::string member = {});
    // Create a work block per item and emit their enclosing collection block on "graph".
    static BlockPtr agent(std::string name, std::string collection_name, BlockFactory factory);
    static BlockPtr agent(std::string name, std::string collection_name, BlockPtr factory);
    // Accept the factory on a block-valued input so the generating graph can wire it explicitly.
    static BlockPtr agent(std::string name, std::string collection_name);
    // Contain named work blocks in an executable composite with an ordered "results" output.
    static BlockPtr collection(std::string name, std::vector<Child> children);
    // Read an executable collection on "graph" and emit its ordered "results".
    static BlockPtr execute_collection(std::string name);

    // Select a native kernel for a functional graph while retaining its drill-down.
    [[nodiscard]] BlockPtr with_kernel(Kernel kernel, bool handles_invalid = false) const;
    [[nodiscard]] BlockPtr with_binding(NativeBinding binding) const;
    [[nodiscard]] BlockPtr with_type(std::string type) const;
    [[nodiscard]] BlockPtr with_values(const Signals& changes) const;
    [[nodiscard]] BlockPtr with_child(std::string_view instance, BlockPtr replacement) const;
    [[nodiscard]] BlockPtr with_children(std::vector<Child> replacements) const;
    [[nodiscard]] BlockPtr without_kernel() const;
    [[nodiscard]] bool is_functional() const;
    // Borrow immutable elements of a block built by values() while retaining the block.
    [[nodiscard]] const std::vector<Element>* stored_values() const noexcept {
        return stored_.get();
    }

    const std::string name;
    const Contract contract;
    const std::shared_ptr<const Graph> graph;
    const Kernel kernel;
    const bool handles_invalid;
    const std::optional<NativeBinding> native_binding;
    const std::string type_id;

private:
    Block(std::string, Contract, std::shared_ptr<const Graph>, Kernel, bool,
          std::optional<NativeBinding> = {}, std::shared_ptr<const std::vector<Element>> = {},
          std::string type_id = {});
    const std::shared_ptr<const std::vector<Element>> stored_;
};

[[nodiscard]] std::string describe(const Block& block);
[[nodiscard]] std::string mermaid(const Block& block);
[[nodiscard]] const Block& inspect(const Block& block, const std::vector<std::string>& path);
// Read a functional block with no inputs in the order of its declared output ports.
[[nodiscard]] std::vector<Element> read_values(BlockPtr block);

namespace detail {
class Runner {
public:
    explicit Runner(BlockPtr root);

    // A batch shares evaluation of upstream blocks. An empty port list reads all outputs.
    [[nodiscard]] Signals read(const Signals& inputs,
                               const std::vector<std::string>& ports = {}) const;
    // Kernels reached by this read must permit concurrent execution. Reads and
    // triggers on the same runner require caller synchronization around mutation.
    [[nodiscard]] Signals read_parallel(const Signals& inputs, std::size_t workers,
                                        const std::vector<std::string>& ports = {}) const;
    [[nodiscard]] static Signals evaluate(BlockPtr root, const Signals& inputs,
                                          const std::vector<std::string>& ports);
    // A clocked root publishes its last triggered outputs. Clocked children can be
    // triggered by their path of instance names, relative to the root.
    [[nodiscard]] Signals trigger(const Signals& inputs,
                                  const std::vector<std::string>& path = {});

private:
    friend class peachpup::runtime::Simulator;
    using Path = std::vector<std::string>;
    using Samples = std::map<Path, Signals>;
    struct EvaluationFrame;
    [[nodiscard]] Signals read_with_policy(const Signals&, const std::vector<std::string>&,
                                           std::size_t workers) const;

    BlockPtr root_;
    Samples samples_;
};
} // namespace detail

// A single-node virtual clock. Equal-time triggers run in insertion order.
class Simulator {
public:
    using Tick = std::uint64_t;
    struct Sample {
        Tick time;
        std::vector<std::string> path;
        Signals outputs;
    };

    explicit Simulator(BlockPtr root);
    [[nodiscard]] const Block& graph() const { return *runner_.root_; }
    [[nodiscard]] Tick now() const noexcept;
    void schedule(Tick time, Signals inputs, std::vector<std::string> path = {});
    [[nodiscard]] std::vector<Sample> run_until(Tick time);
    [[nodiscard]] Signals read(const Signals& inputs,
                               const std::vector<std::string>& ports = {}) const;

private:
    struct Trigger {
        Signals inputs;
        std::vector<std::string> path;
    };
    detail::Runner runner_;
    Tick now_ = 0;
    std::multimap<Tick, Trigger> pending_;
};

} // namespace peachpup::runtime
