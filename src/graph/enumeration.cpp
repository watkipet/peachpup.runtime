// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

namespace peachpup::runtime {
namespace {
constexpr char enumerable_type[] = "peachpup.enumerable";
constexpr char step_type[] = "peachpup.enumeration-step";
constexpr char result_type[] = "peachpup.fifo-result";
const Contract producer_contract{{{"state", Type::block}}, {{"step", Type::block, step_type}}};

BlockPtr block_at(const Signals& signals, const char* port) {
    return std::get<BlockPtr>(std::get<Value>(signals.at(port)));
}

const std::vector<Element>& fields(const BlockPtr& block) {
    if (block && block->stored_values()) {
        return *block->stored_values();
    }
    throw std::invalid_argument("expected a stored enumerable record");
}

const Element* find(const BlockPtr& record, std::string_view name) {
    for (const auto& field : fields(record)) {
        if (field.name == name) {
            return &field;
        }
    }
    return nullptr;
}

const Value& field_at(const BlockPtr& record, std::string_view name) {
    if (const auto* field = find(record, name)) {
        return std::get<Value>(field->signal);
    }
    throw std::invalid_argument("missing enumerable field " + std::string(name));
}

BlockPtr cursor(const BlockPtr& producer, BlockPtr state, BlockPtr previous = {}) {
    std::vector<Element> data{{"producer", Value{producer}}, {"state", Value{std::move(state)}}};
    if (previous) {
        data.push_back({"previous", Value{std::move(previous)}});
    }
    return Block::values("Enumerable cursor", std::move(data), enumerable_type);
}
} // namespace

BlockPtr Block::enumerable(std::string name) {
    return primitive(std::move(name),
        {{{"producer", Type::block}, {"state", Type::block}}, {{"enumerable", Type::block, enumerable_type}}},
        [](const Signals& in) {
            const auto producer = block_at(in, "producer");
            if (!producer || producer->contract != producer_contract) {
                throw std::invalid_argument("an enumerable producer needs a functional state-to-step contract");
            }
            return Signals{{"enumerable", Value{cursor(producer, block_at(in, "state"))}}};
        })->with_binding({"peachpup.enumerable"});
}

BlockPtr Block::yield_item(BlockPtr item, BlockPtr state) {
    if (!item || !state) {
        throw std::invalid_argument("yield requires an item block and a continuation state block");
    }
    return values("Yield a block", {{"done", Value{false}}, {"item", Value{std::move(item)}},
                                    {"state", Value{std::move(state)}}}, step_type);
}

BlockPtr Block::enumeration_end() {
    return values("End enumeration", {{"done", Value{true}}}, step_type);
}

BlockPtr Block::yield(std::string name) {
    return primitive(std::move(name), {{{"item", Type::block}, {"state", Type::block}}, producer_contract.outputs},
        [](const Signals& in) {
            return Signals{{"step", Value{yield_item(block_at(in, "item"), block_at(in, "state"))}}};
        })->with_binding({"peachpup.yield"});
}

BlockPtr Block::enumerate_next(std::string name) {
    return primitive(std::move(name),
        {{{"enumerable", Type::block, enumerable_type}}, {{"result", Type::block, result_type}}},
        [](const Signals& in, const ExecutionContext& execution) {
            const auto enumerable = block_at(in, "enumerable");
            const auto& producer = std::get<BlockPtr>(field_at(enumerable, "producer"));
            const auto& state = std::get<BlockPtr>(field_at(enumerable, "state"));
            if (!state || !producer || producer->contract != producer_contract) {
                throw std::invalid_argument("invalid enumerable cursor");
            }
            auto result = execution.evaluate(producer, {{"state", Value{state}}});
            const auto& signal = result.at("step");
            if (const auto* failure = std::get_if<Failure>(&signal)) {
                return Signals{{"result", *failure}};
            }
            const auto& step = std::get<BlockPtr>(std::get<Value>(signal));
            if (std::get<bool>(field_at(step, "done"))) {
                return Signals{{"result", Value{values("Enumerable exhausted", {{"done", Value{true}}}, result_type)}}};
            }
            const auto& item = std::get<BlockPtr>(field_at(step, "item"));
            const auto& next_state = std::get<BlockPtr>(field_at(step, "state"));
            if (!item || !next_state) {
                throw std::invalid_argument("expected an item block and continuation state");
            }
            auto entry = values("FIFO entry", {{"item", Value{item}}}, "peachpup.fifo-entry");
            std::vector<Element> output{{"done", Value{false}}, {"item", Value{item}},
                {"next", Value{cursor(producer, next_state, std::move(entry))}}};
            if (const auto* previous = find(enumerable, "previous")) {
                output.push_back(*previous);
            }
            return Signals{{"result", Value{values("FIFO entry", std::move(output), result_type)}}};
        })->with_binding({"peachpup.enumerate-next"});
}
} // namespace peachpup::runtime
