// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

#include <iostream>
#include <stdexcept>

using namespace peachpup::runtime;

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::int64_t integer(const Signal& signal) {
    return std::get<std::int64_t>(std::get<Value>(signal));
}

int main() try {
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
