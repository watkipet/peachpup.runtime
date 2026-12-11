// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>
#include <peachpup/embedded.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>

using namespace peachpup::runtime;
using peachpup::runtime::detail::Runner;

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::int64_t integer(const Signal& signal) {
    return std::get<std::int64_t>(std::get<Value>(signal));
}

void check_parallel_reads() {
    const Contract unary{{{"x", Type::integer}}, {{"y", Type::integer}}};
    auto echo = Block::primitive("Echo", unary, [](const Signals& in) {
        return Signals{{"y", in.at("x")}};
    });
    auto batch = Block::map("Map", echo, {"third", "first", "second"});
    const Signals values{{"first", Value{std::int64_t{10}}},
                         {"second", Value{std::int64_t{20}}},
                         {"third", Value{std::int64_t{30}}}};
    Runner batch_runner(batch);
    check(batch_runner.read(values) == values && batch_runner.read_parallel(values, 2) == values,
          "serial and parallel reads must produce the same mapped values");
    check(&inspect(*batch, {"third"}) == echo.get() &&
              batch->contract.outputs.front().name == "third",
          "a map must expose its shared child definitions in the supplied order");

    std::atomic<int> source_calls{0}, unused_calls{0};
    std::mutex mutex;
    std::condition_variable changed;
    int entered = 0;
    auto common = Block::primitive("Common dependency", unary, [&](const Signals& in) {
        ++source_calls;
        return Signals{{"y", in.at("x")}};
    });
    auto branch = Block::primitive("Independent branch", unary, [&](const Signals& in) {
        std::unique_lock lock(mutex);
        ++entered;
        changed.notify_all();
        if (!changed.wait_for(lock, std::chrono::seconds(3), [&] { return entered == 2; })) {
            throw std::runtime_error("independent branches did not overlap");
        }
        return Signals{{"y", in.at("x")}};
    });
    auto unused = Block::primitive("Unused", unary, [&](const Signals& in) {
        ++unused_calls;
        return Signals{{"y", in.at("x")}};
    });
    auto plus = Block::primitive("Join both branches",
        {{{"a", Type::integer}, {"b", Type::integer}}, unary.outputs}, [](const Signals& in) {
            return Signals{{"y", Value{integer(in.at("a")) + integer(in.at("b"))}}};
        });
    auto diamond = Block::composite("Diamond", {unary.inputs,
        {{"sum", Type::integer}, {"unused", Type::integer}}},
        {{{"common", common}, {"left", branch}, {"right", branch}, {"plus", plus}, {"unused", unused}},
         {{{"", "x"}, {"common", "x"}}, {{"common", "y"}, {"left", "x"}},
          {{"common", "y"}, {"right", "x"}}, {{"left", "y"}, {"plus", "a"}},
          {{"right", "y"}, {"plus", "b"}}, {{"plus", "y"}, {"", "sum"}},
          {{"", "x"}, {"unused", "x"}}, {{"unused", "y"}, {"", "unused"}}}});
    const Signals input{{"x", Value{std::int64_t{9}}}};
    auto result = Runner(diamond).read_parallel(input, 2, {"sum"});
    check(integer(result.at("sum")) == 18 && source_calls == 1 && unused_calls == 0,
          "parallel demand must join both branches, share dependencies and skip unrequested work");

    auto failure = std::get<Failure>(Runner(diamond).read_parallel({}, 2, {"sum"}).at("sum"));
    check(failure.causes.size() == 2 && failure.causes[0].block == "/left" &&
              failure.causes[1].block == "/right",
          "parallel failures retain input-port order");
}

void check_agent_collections() {
    std::atomic<int> created{0}, completed{0};
    auto creator = Block::agent("Create increment blocks", "Ordered increments", [&](const Value& value) {
        ++created;
        const auto number = std::get<std::int64_t>(value);
        if (number < 0) {
            throw std::invalid_argument("negative input");
        }
        return Block::primitive("Increment", {{}, {{"y", Type::integer}}},
            [number, &completed](const Signals&) {
                ++completed;
                return Signals{{"y", Value{number + 1}}};
            });
    });
    auto execute = Block::execute_collection("Execute increments");
    auto graph = Block::composite("Agent workflow", {{{"items", Type::block}},
        {{"graph", Type::block}, {"results", Type::block}}},
        {{{"agent", creator}, {"execute", execute}},
         {{{"", "items"}, {"agent", "items"}}, {{"agent", "graph"}, {"", "graph"}},
          {{"agent", "graph"}, {"execute", "graph"}},
          {{"execute", "results"}, {"", "results"}}}});
    const auto original = Block::values("Inputs", {
        {"z", Value{std::int64_t{30}}}, {"a", Value{std::int64_t{-1}}},
        {"collect-results", Value{std::int64_t{10}}}});
    const Signals items{{"items", Value{original}}};
    Runner workflow(graph);
    auto inspection = workflow.read(items, {"graph"});
    const auto& realized = std::get<BlockPtr>(std::get<Value>(inspection.at("graph")));
    check(completed == 0 && realized->name == "Ordered increments" &&
              realized->graph && realized->graph->children.size() == 4 &&
              inspect(*realized, {"z"}).name == "Increment" &&
              mermaid(*realized).find("collect-results-") != std::string::npos,
          "reading the graph must expose generated blocks without running them");
    auto work = Runner(creator).read(items);
    const auto& emitted = std::get<BlockPtr>(std::get<Value>(work.at("graph")));
    const auto copy = work;
    check(std::get<BlockPtr>(std::get<Value>(copy.at("graph"))) == emitted &&
              inspect(*emitted, {"z"}).name == "Increment",
          "the agent must emit a shared, immutable block containing the work");
    auto results = Runner(execute).read({{"graph", Value{realized}}});
    const auto& output = std::get<BlockPtr>(std::get<Value>(results.at("results")));
    const auto entries = read_values(output);
    check(inspect(*output, {"z"}).name == "Stored value",
          "results must be contained in the returned block");
    check(entries.size() == 3 && entries[0].name == "z" && integer(entries[0].signal) == 31 &&
              entries[1].name == "a" && std::get<Failure>(entries[1].signal).message == "negative input" &&
              entries[2].name == "collect-results" && integer(entries[2].signal) == 11 &&
              completed == 2 && integer(read_values(original).front().signal) == 30,
          "the executor must retain input order, individual errors and original data");
    const auto empty = Block::values("No items", {});
    auto empty_results = workflow.read({{"items", Value{empty}}}, {"results"});
    check(read_values(std::get<BlockPtr>(std::get<Value>(empty_results.at("results")))).empty(),
          "empty collections must execute without work");
    auto invalid = workflow.read({{"items", Value{BlockPtr{}}}}, {"results"});
    check(std::holds_alternative<Failure>(invalid.at("results")), "null block values must be rejected");
    auto before = created.load();
    auto both = workflow.read(items);
    check(created == before + 3 && completed == 4 && both.contains("graph") && both.contains("results"),
          "view and results from one read must share the agent's work");
}

void check_managed_execution() {
    const Contract unary{{{"x", Type::integer}}, {{"y", Type::integer}}};
    std::mutex mutex;
    std::set<std::thread::id> threads;
    auto leaf = Block::primitive("Record executor thread", unary, [&](const Signals& in) {
        std::lock_guard lock(mutex);
        threads.insert(std::this_thread::get_id());
        return Signals{{"y", in.at("x")}};
    });
    std::vector<std::string> names;
    Signals input;
    for (std::int64_t i = 0; i < 64; ++i) {
        auto name = std::to_string(i);
        input.emplace(name, Value{i});
        names.push_back(std::move(name));
    }
    auto nested = Block::map("Nested batch", leaf, names);
    auto dispatch = Block::primitive("Submit nested work", unary,
        [nested, input](const Signals& in, const ExecutionContext& execution) {
            const auto result = execution.evaluate(nested, input);
            if (result != input) {
                throw std::logic_error("nested evaluation changed its results");
            }
            return Signals{{"y", in.at("x")}};
        });
    auto outer = Block::map("Outer batch", dispatch, names);
    check(EmbeddedRuntime{}.evaluate(outer, input) == input && !threads.empty() && threads.size() <= 8,
          "nested evaluation must complete within the runtime worker budget");

    auto values = Block::values("Named data", {{"value", Value{std::int64_t{1}}}});
    check(values->stored_values() && integer(values->stored_values()->front().signal) == 1,
          "stored values are available without evaluating a graph");
    auto alternate = values->with_kernel([](const Signals&) {
        return Signals{{"value", Value{std::int64_t{2}}}};
    });
    check(!alternate->stored_values() && integer(read_values(alternate).front().signal) == 2,
          "stored data access must respect a replacement kernel");
}

void check_template_factories() {
    auto prototype = Block::values("String block", {
        {"value", Value{std::string("template")}}, {"priority", Value{std::int64_t{7}}}},
        "example.String");
    auto factory = Block::factory("Make string", prototype, {{"value", Type::text}});
    check(factory->graph && factory->graph->children.size() == 2, "factory is a composite with a template and modifier");
    const EmbeddedRuntime runtime;
    const auto made = runtime.evaluate(factory, {{"value", Value{std::string("result")}}});
    const auto result = std::get<BlockPtr>(std::get<Value>(made.at("block")));
    check(result != prototype && result->type_id == prototype->type_id &&
        &inspect(*result, {"priority"}) == &inspect(*prototype, {"priority"}) &&
        &inspect(*result, {"value"}) != &inspect(*prototype, {"value"}) &&
        std::get<std::string>(std::get<Value>(runtime.evaluate(result).at("value"))) == "result" &&
        std::get<std::string>(std::get<Value>(runtime.evaluate(prototype).at("value"))) == "template",
        "modification replaces only the targeted property and leaves the template unchanged");
    auto external = Block::factory("Use supplied template", "example.String", {{"value", Type::text}});
    auto wrong = runtime.evaluate(external,
        {{"template", Value{prototype->with_type("example.Other")}}, {"value", Value{std::string("wrong")}}});
    check(std::holds_alternative<Failure>(wrong.at("block")),
          "same-shape blocks of another nominal type are rejected");
    auto supplied = runtime.evaluate(external,
        {{"template", Value{prototype}}, {"value", Value{std::string("supplied")}}});
    check(std::holds_alternative<Value>(supplied.at("block")), "accept a nominally typed template on a port");
    try {
        (void)prototype->with_values({{"value", Value{std::string("changed")}},
                                       {"priority", Value{std::string("wrong type")}}});
        throw std::logic_error("invalid replacement was accepted");
    } catch (const std::invalid_argument&) {
        check(integer(runtime.evaluate(prototype).at("priority")) == 7, "invalid edits must be atomic");
    }
}

int main() try {
    check_template_factories();
    check_parallel_reads();
    check_agent_collections();
    check_managed_execution();
    const Contract unary{{{"x", Type::integer}}, {{"y", Type::integer}}};
    int calls = 0;
    auto increment = Block::primitive("Increment", unary, [&](const Signals& in) {
        ++calls;
        return Signals{{"y", Value{integer(in.at("x")) + 1}}};
    });
    auto pair = Block::composite("Pair", {unary.inputs, {{"one", Type::integer},
                                                       {"two", Type::integer}}},
        {{{"first", increment}, {"second", increment}},
         {{{"", "x"}, {"first", "x"}}, {{"first", "y"}, {"second", "x"}},
          {{"first", "y"}, {"", "one"}}, {{"second", "y"}, {"", "two"}}}});
    Signals inputs{{"x", Value{std::int64_t{10}}}};
    Runner runner(pair);
    check(integer(runner.read(inputs, {"one"}).at("one")) == 11 && calls == 1,
          "unused outputs must not execute their blocks");
    calls = 0;
    auto expected = runner.read(inputs);
    check(integer(expected.at("two")) == 12 && calls == 2,
          "a shared dependency should execute once in a read batch");
    auto optimized = pair->with_kernel([](const Signals& in) {
        auto x = integer(in.at("x"));
        return Signals{{"one", Value{x + 1}}, {"two", Value{x + 2}}};
    });
    check(describe(*pair) == describe(*optimized) && mermaid(*pair) == mermaid(*optimized),
          "changing execution must preserve both generated views");
    check(&inspect(*optimized, {"second"}) == increment.get(),
          "inspection must reach the logical child of a native block");
    check(Runner(optimized).read(inputs) == expected && calls == 2,
          "the native kernel must replace graph execution");
    auto inverse = optimized->with_kernel([](const Signals&) -> Signals {
        throw std::runtime_error("kernel failed");
    });
    check(std::get<Failure>(Runner(inverse).read(inputs).at("one")).message == "kernel failed",
          "native exception must produce an invalid signal");

    auto clocked = Block::primitive("Latch", {unary.inputs, unary.outputs, Evaluation::clocked},
        [](const Signals& in) { return Signals{{"y", in.at("x")}}; });
    auto outer = Block::composite("Outer", unary,
        {{{"latch", clocked}}, {{{"", "x"}, {"latch", "x"}}, {{"latch", "y"}, {"", "y"}}}});
    Runner live(outer);
    check(std::holds_alternative<Failure>(live.read(inputs).at("y")),
          "clocked outputs are invalid before the first trigger");
    (void)live.trigger(inputs, {"latch"});
    Runner duplicate = live;
    (void)duplicate.trigger({{"x", Value{std::int64_t{20}}}}, {"latch"});
    check(integer(live.read({}).at("y")) == 10 && integer(duplicate.read({}).at("y")) == 20,
          "copies must retain independent triggered samples");

    auto accumulator = Block::primitive("Add or initialize",
        {{{"previous", Type::integer}, {"step", Type::integer}}, unary.outputs},
        [](const Signals& in) {
            const auto& previous = in.at("previous");
            auto start = std::holds_alternative<Failure>(previous) ? 0 : integer(previous);
            return Signals{{"y", Value{start + integer(in.at("step"))}}};
        }, true);
    auto feedback = Block::composite("Accumulator", unary,
        {{{"accumulate", accumulator}, {"latch", clocked}},
         {{{"", "x"}, {"accumulate", "step"}}, {{"latch", "y"}, {"accumulate", "previous"}},
          {{"accumulate", "y"}, {"latch", "x"}}, {{"latch", "y"}, {"", "y"}}}});
    Simulator simulation(feedback);
    simulation.schedule(5, inputs, {"latch"});
    simulation.schedule(5, {{"x", Value{std::int64_t{4}}}}, {"latch"});
    simulation.schedule(8, inputs, {"latch"});
    check(simulation.run_until(4).empty() && simulation.now() == 4,
          "future triggers must stay queued");
    Simulator replay = simulation;
    auto samples = simulation.run_until(5);
    check(samples.size() == 2 && samples[0].time == 5 && samples[1].time == 5 &&
              integer(samples[0].outputs.at("y")) == 10 &&
              integer(samples[1].outputs.at("y")) == 14,
          "clocked feedback must use the prior sample in stable event order");
    (void)replay.run_until(8);
    check(integer(simulation.read({}).at("y")) == 14 &&
              integer(replay.read({}).at("y")) == 24,
          "virtual time and scheduled triggers must be independent after copying");

    auto join = Block::primitive("Join", {{{"a", Type::integer}, {"b", Type::integer}}, unary.outputs},
        [](const Signals&) { return Signals{}; });
    auto failure = std::get<Failure>(Runner(join).read({}).at("y"));
    check(failure.causes.size() == 2, "both invalid inputs must be reported");
    auto recovery = Block::primitive("Fallback", unary,
        [](const Signals& in) {
            return Signals{{"y", std::holds_alternative<Failure>(in.at("x"))
                                    ? Signal{Value{std::int64_t{0}}} : in.at("x")}};
        }, true);
    check(integer(Runner(recovery).read({}).at("y")) == 0, "a recovery kernel can handle invalidity");
    auto wrong_type = Block::primitive("Wrong type", unary,
        [](const Signals&) { return Signals{{"y", Value{true}}}; });
    check(std::holds_alternative<Failure>(Runner(wrong_type).read(inputs).at("y")),
          "invalid kernel output types must be rejected");

    try {
        (void)Block::composite("Cycle", unary,
            {{{"loop", increment}}, {{{"loop", "y"}, {"loop", "x"}}, {{"loop", "y"}, {"", "y"}}}});
    } catch (const std::invalid_argument&) {
        return 0;
    }
    throw std::runtime_error("a cyclic graph must be rejected");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
