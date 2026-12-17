// SPDX-License-Identifier: Apache-2.0
#include <peachpup/embedded.hpp>

#include <array>
#include <future>
#include <iostream>
#include <random>
#include <stdexcept>

using namespace peachpup::runtime;
using peachpup::runtime::detail::Runner;
namespace fs = std::filesystem;

namespace {

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template<class Operation>
void rejects(Operation operation, const char* message) {
    try {
        operation();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

struct TempDirectory {
    TempDirectory() {
        std::random_device random;
        for (int attempt = 0; attempt < 10; ++attempt) {
            auto candidate = fs::temp_directory_path() /
                ("peachpup persistence " + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("could not create a persistence fixture directory");
    }

    ~TempDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }

    fs::path path;
};

std::int64_t number(const Signal& signal) {
    return std::get<std::int64_t>(std::get<Value>(signal));
}

const Value& stored(const BlockPtr& block, std::string_view name) {
    for (const auto& element : *block->stored_values()) {
        if (element.name == name) {
            return std::get<Value>(element.signal);
        }
    }
    throw std::runtime_error("missing test field");
}

void enumeration_round_trip(const GraphCodec& codec) {
    const EmbeddedRuntime runtime;
    TempDirectory files;
    auto round_trip = [&](const BlockPtr& block, const char* name) {
        const auto path = files.path / name;
        save_graph(path, describe_graph(*block), codec);
        return restore_graph(*load_graph(path, codec));
    };
    const auto start = round_trip(Block::enumerable("Create FIFO"), "fifo.ppgraph");
    const auto next = round_trip(Block::enumerate_next("Advance FIFO"), "next.ppgraph");
    const auto yield = round_trip(Block::yield("Yield item"), "yield.ppgraph");
    const auto state = [](std::int64_t index) {
        return Block::values("Test position", {{"index", Value{index}}});
    };
    const Contract producer_contract{{{"state", Type::block}},
        {{"step", Type::block, "peachpup.enumeration-step"}}};
    int requests = 0;
    std::weak_ptr<const Block> first_item;
    const auto producer = Block::primitive("Produce on demand", producer_contract,
        [&](const Signals& in, const ExecutionContext& execution) {
            ++requests;
            const auto& position = std::get<BlockPtr>(std::get<Value>(in.at("state")));
            const auto index = std::get<std::int64_t>(stored(position, "index"));
            if (index == 2) {
                return Signals{{"step", Value{Block::enumeration_end()}}};
            }
            auto item = index == 0
                ? Block::values("First", {{"number", Value{std::int64_t{42}}}}, "test.number")
                : Block::values("Second", {{"text", Value{std::string("two")}}}, "test.text");
            if (index == 0) {
                first_item = item;
            }
            return execution.evaluate(yield, {{"item", Value{std::move(item)}}, {"state", Value{state(index + 1)}}});
        });
    auto open = [&](const BlockPtr& input) {
        return std::get<BlockPtr>(std::get<Value>(runtime.evaluate(start,
            {{"producer", Value{input}}, {"state", Value{state(0)}}}).at("enumerable")));
    };
    auto cursor = open(producer);
    check(requests == 0, "creating an enumerable must not run its producer");
    for (const auto* type : {"test.number", "test.text"}) {
        auto outputs = runtime.evaluate(next, {{"enumerable", Value{cursor}}});
        const auto& result = std::get<BlockPtr>(std::get<Value>(outputs.at("result")));
        const auto& item = std::get<BlockPtr>(stored(result, "item"));
        check(item->type_id == type && !std::get<bool>(stored(result, "done")),
            "enumeration preserves the order and type of arbitrary block payloads");
        if (item->type_id == "test.number") {
            check(requests == 1, "the first item must arrive before later items are produced");
        } else {
            const auto& previous = std::get<BlockPtr>(stored(result, "previous"));
            check(std::get<BlockPtr>(stored(previous, "item")) == first_item.lock(),
                "an entry exposes the preceding payload");
        }
        cursor = std::get<BlockPtr>(stored(result, "next"));
    }
    check(first_item.expired(), "keeping only the current cursor must release older entries");
    const auto end = runtime.evaluate(next, {{"enumerable", Value{cursor}}});
    check(requests == 3 && std::get<bool>(stored(std::get<BlockPtr>(std::get<Value>(end.at("result"))), "done")),
        "end of enumeration is observable only after advancing past the last item");

    const auto broken = Block::primitive("Fail reading", producer_contract, [](const Signals&) {
        return Signals{{"step", Failure{"", "read failed", {}}}};
    });
    check(std::holds_alternative<Failure>(runtime.evaluate(next, {{"enumerable", Value{open(broken)}}}).at("result")),
        "a producer failure must not become end of enumeration");
}

void graphs_round_trip(const std::filesystem::path& module) {
    const Contract unary{{{"x", Type::integer}}, {{"y", Type::integer}}};
    // The configured kernel doubles as a latch. Its state belongs to the runner's samples.
    auto latch = Block::primitive("Latch", {unary.inputs, unary.outputs, Evaluation::clocked},
        [](const Signals& in) { return Signals{{"y", in.at("x")}}; })
        ->with_binding({"test.latch", 2, std::string("x\0\n\\\"", 5)});
    auto tick = Block::composite("Clocked feedback\nGraph", unary,
        {{{"a", latch}, {"b", latch}},
         {{{"", "x"}, {"a", "x"}}, {{"a", "y"}, {"b", "x"}}, {{"b", "y"}, {"", "y"}}}});
    // A self-feedback loop is legal on a clocked block.
    auto feedback = Block::composite("Clock feedback", {{}, unary.outputs},
        {{{"latch", latch}}, {{{"latch", "y"}, {"latch", "x"}}, {{"latch", "y"}, {"", "y"}}}});
    auto codec = EmbeddedRuntime{}.load_codec(module);
    enumeration_round_trip(codec);
    const EmbeddedRuntime runtime;
    auto prototype = Block::values("String template",
        {{"value", Value{std::string("initial")}}, {"flag", Value{true}}}, "example.String");
    auto factory = Block::factory("Make string block", prototype, {{"value", Type::text}});
    TempDirectory factory_files;
    const auto factory_path = factory_files.path / "factory.ppgraph";
    save_graph(factory_path, describe_graph(*factory), codec);
    auto restored_factory = restore_graph(*load_graph(factory_path, codec));
    const auto product = runtime.evaluate(restored_factory, {{"value", Value{std::string("changed")}}});
    auto realized = std::get<BlockPtr>(std::get<Value>(product.at("block")));
    const auto realized_path = factory_files.path / "realized.ppgraph";
    save_graph(realized_path, describe_graph(*realized), codec);
    auto restored_product = restore_graph(*load_graph(realized_path, codec));
    check(restored_product->type_id == "example.String" && restored_product->stored_values() &&
        std::get<std::string>(std::get<Value>(runtime.evaluate(restored_product).at("value"))) == "changed" &&
        std::get<bool>(std::get<Value>(runtime.evaluate(restored_product).at("flag"))),
        "the generative factory and its realized values must round-trip independently");

    const auto conditional_path = factory_files.path / "conditional.ppgraph";
    auto conditional = Block::conditional("Choose how to transform", unary);
    save_graph(conditional_path, describe_graph(*conditional), codec);
    auto restored_conditional = restore_graph(*load_graph(conditional_path, codec));
    const auto add = Block::primitive("Add one", unary, [](const Signals& in) {
        return Signals{{"y", Value{number(in.at("x")) + 1}}};
    });
    unsigned rejected_runs = 0;
    const auto failing_branch = Block::primitive("Fail if executed", unary, [&](const Signals&) {
        ++rejected_runs;
        return Signals{{"y", Failure{"", "chosen branch failed", {}}}};
    });
    Signals choice{{"condition", Value{true}}, {"when-true", Value{add}}, {"when-false", Value{failing_branch}},
                   {"x", Value{std::int64_t{41}}}};
    check(number(runtime.evaluate(restored_conditional, choice).at("y")) == 42 && rejected_runs == 0,
        "restored conditional must forward inputs and execute only the selected branch");
    choice.at("condition") = Value{false};
    check(std::holds_alternative<Failure>(runtime.evaluate(restored_conditional, choice).at("y")) &&
        rejected_runs == 1, "selecting the false branch must run it and propagate its failure");
    auto item = Block::primitive("Item", {{}, unary.outputs}, [](const Signals&) {
        return Signals{{"y", Value{std::int64_t{1}}}};
    });
    const auto collection = Block::collection("Batch", {{"item", item}});
    const auto encoded = Runner(codec.encode).read(
        {{"description", Value{describe_graph(*collection)}}});
    const auto& document = std::get<std::string>(std::get<Value>(encoded.at("document")));
    const std::string result_type = "\"results\" block\n";
    const auto result_port = document.find(result_type);
    check(result_port != std::string::npos, "new documents encode collections as blocks");
    const auto decoded = Runner(codec.decode).read({{"document", Value{document}}});
    const auto& description = std::get<GraphDescriptionPtr>(std::get<Value>(decoded.at("description")));
    const auto batch = inspect_graph(*description);
    check(batch->contract.outputs == std::vector<Port>{{"results", Type::block}} &&
              inspect(*batch, {"item"}).name == "Item",
          "the decoded collection must contain its member block");
    auto obsolete = document;
    obsolete.replace(result_port, result_type.size(), "\"results\" collection\n");
    const auto rejected = Runner(codec.decode).read({{"document", Value{std::move(obsolete)}}});
    check(std::holds_alternative<Failure>(rejected.at("description")),
          "the separate collection port type must be rejected");

    auto snapshot = describe_graph(*tick);
    check(snapshot->definitions.size() == 2, "the shared latch must have one ID");
    TempDirectory temp;
    const auto path = temp.path / "graph.ppgraph";
    save_graph(path, snapshot, codec);
    auto loaded = load_graph(path, codec);
    check(*loaded == *snapshot, "the graph file changed its semantic description");
    auto inspected = inspect_graph(*loaded);
    check(mermaid(*inspected) == mermaid(*tick) && describe(*inspected) == describe(*tick),
          "graph views must survive round trip");
    rejects([&] { (void)restore_graph(*loaded); }, "missing resolver should reject execution");

    int bindings = 0;
    auto resolve = [&](const NativeBinding& binding, const Contract& contract) -> Kernel {
        ++bindings;
        if (binding == *latch->native_binding && contract == latch->contract) {
            return [](const Signals& in) { return Signals{{"y", in.at("x")}}; };
        }
        return {};
    };
    auto restored = restore_graph(*loaded, resolve);
    check(bindings == 1 && &inspect(*restored, {"a"}) == &inspect(*restored, {"b"}),
          "restore should bind one shared definition");
    Runner runner(restored);
    (void)runner.trigger({{"x", Value{std::int64_t{41}}}}, {"a"});
    (void)runner.trigger({}, {"b"});
    check(number(runner.read({}).at("y")) == 41 && *describe_graph(*restored) == *loaded,
          "restored blocks must run and retain their persisted bindings");
    check(mermaid(*restore_graph(*describe_graph(*feedback), resolve)) == mermaid(*feedback),
          "clocked feedback wiring must survive restore");

    auto pipeline = Block::composite("Transfer graph", {{{"graph", Type::block}}, {{"graph", Type::block}}},
        {{{"describe", describe_graph_block()}, {"encode", codec.encode},
          {"decode", codec.decode}, {"restore", restore_graph_block(resolve)}},
         {{{"", "graph"}, {"describe", "graph"}}, {{"describe", "description"}, {"encode", "description"}},
          {{"encode", "document"}, {"decode", "document"}}, {{"decode", "description"}, {"restore", "description"}},
          {{"restore", "graph"}, {"", "graph"}}}});
    const auto transfer = Runner(pipeline).read({{"graph", Value{tick}}});
    const auto& received = std::get<BlockPtr>(std::get<Value>(transfer.at("graph")));
    check(*describe_graph(*received) == *snapshot, "the codec must work in a typed block graph");

    auto malformed = std::make_shared<GraphDescription>(*loaded);
    malformed->definitions[0].layout->connections[0].from.port = "missing";
    bindings = 0;
    rejects([&] { (void)restore_graph(*malformed, resolve); }, "broken wiring must fail");
    check(bindings == 0, "resolve must wait until structural validation succeeds");
    rejects([&] { save_graph(path, malformed, codec); }, "invalid saves must fail");
    check(*load_graph(path, codec) == *snapshot, "a failed save must keep the old file");

    malformed->definitions[0].layout->children[0].definition = 0;
    rejects([&] { (void)inspect_graph(*malformed); }, "containment cycles must fail");
    auto invalid = Runner(codec.decode).read({
        {"document", Value{std::string("PEACHPUP-GRAPH 1 1 0 99999\n")}}});
    check(std::holds_alternative<Failure>(invalid.at("description")),
          "a truncated document must fail decoding");
    const auto feedback_description = describe_graph(*feedback);
    save_graph(path, feedback_description, codec);
    check(*load_graph(path, codec) == *feedback_description, "replace should publish the new graph");

    auto opaque = Block::primitive("Opaque native", unary, [](const Signals& in) {
        return Signals{{"y", in.at("x")}};
    });
    auto opaque_model = describe_graph(*opaque);
    check(describe(*inspect_graph(*opaque_model)) == describe(*opaque), "opaque blocks can be inspected");
    rejects([&] { (void)restore_graph(*opaque_model, resolve); }, "opaque execution must fail closed");

    auto optimized = Block::composite("Optimized",
        unary, {{{"original", opaque}}, {{{"", "x"}, {"original", "x"}}, {{"original", "y"}, {"", "y"}}}})
        ->with_kernel([](const Signals& in) { return Signals{{"y", in.at("x")}}; })
        ->with_binding({"test.optimized"});
    check(mermaid(*inspect_graph(*describe_graph(*optimized))) == mermaid(*optimized),
          "inspection must retain the view for substituted graphs");
}

struct Participant final : CheckpointParticipant {
    Participant(int& requests, int& acks, int& captures, int& completions)
        : requests(requests), acks(acks), captures(captures), completions(completions) {}

    int& requests;
    int& acks;
    int& captures;
    int& completions;
    bool refuse = false;
    bool missing = false;
    CheckpointStatus result = CheckpointStatus::failed;
    std::future<std::shared_ptr<const std::string>> worker;

    void request() override {
        ++requests;
        worker = std::async(std::launch::async, [empty = missing] {
            return empty ? nullptr : std::make_shared<const std::string>("snapshot");
        });
    }
    CheckpointResponse acknowledge() override {
        check(requests == 2, "requests must be broadcast before waiting for acknowledgements");
        worker.wait();
        ++acks;
        return refuse ? CheckpointResponse::refused : CheckpointResponse::settled;
    }
    std::shared_ptr<const std::string> capture() override {
        check(acks == 2, "all participants must acknowledge before capture");
        ++captures;
        return worker.get();
    }
    void finished(CheckpointStatus status) noexcept override {
        ++completions;
        result = status;
    }
};

void checkpoint_protocol() {
    int requests = 0, acks = 0, captures = 0, completions = 0, writes = 0;
    auto first = std::make_shared<Participant>(requests, acks, captures, completions);
    auto second = std::make_shared<Participant>(requests, acks, captures, completions);
    std::array members{CheckpointMember{"first", first}, CheckpointMember{"second", second}};
    auto writer = [&](std::span<const CheckpointState> states) {
        check(captures == 2 && completions == 0, "serialize after capture and before completion");
        check(states[0].instance == "first" && *states[1].data == "snapshot",
              "writer must get the requested snapshots in order");
        ++writes;
    };
    auto result = checkpoint(members, writer);
    check(result.status == CheckpointStatus::complete && completions == 2 && writes == 1 &&
              first->result == CheckpointStatus::complete && second->result == CheckpointStatus::complete,
          "successful checkpoint must notify every participant");

    requests = acks = captures = completions = 0;
    second->refuse = true;
    result = checkpoint(members, writer);
    check(result.status == CheckpointStatus::refused && result.instance == "second" &&
              writes == 1 && captures == 0 && completions == 2 &&
              first->result == CheckpointStatus::refused && second->result == CheckpointStatus::refused,
          "refusal must cancel the snapshot and release both participants");
    second->refuse = false;
    requests = acks = captures = completions = 0;
    second->missing = true;
    result = checkpoint(members, writer);
    check(result.status == CheckpointStatus::failed && result.instance == "second" &&
              writes == 1 && completions == 2, "a missing snapshot must prevent publication");
    second->missing = false;
    requests = acks = captures = completions = 0;
    result = checkpoint(members, [](std::span<const CheckpointState>) {
        throw std::runtime_error("output unavailable");
    });
    check(result.status == CheckpointStatus::failed && result.message == "output unavailable" &&
              completions == 2 && first->result == CheckpointStatus::failed,
          "writer failure must be reported and release every participant");

    requests = acks = captures = completions = 0;
    members[1].participant.reset();
    result = checkpoint(members, writer);
    check(result.status == CheckpointStatus::unsupported && requests == 0 && writes == 1,
          "unsupported participant must prevent the snapshot");
}

} // namespace

int main(int argc, char** argv) try {
    check(argc == 2, "expected a codec module path");
    graphs_round_trip(argv[1]);
    checkpoint_protocol();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
