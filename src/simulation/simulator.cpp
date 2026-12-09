// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

#include <utility>

namespace peachpup::runtime {

Simulator::Simulator(BlockPtr root) : runner_(std::move(root)) {}

Simulator::Tick Simulator::now() const noexcept {
    return now_;
}

void Simulator::schedule(Tick time, Signals inputs, std::vector<std::string> path) {
    if (time < now_) {
        throw std::invalid_argument("cannot schedule a trigger in the past");
    }
    if (inspect(*runner_.root_, path).contract.evaluation != Evaluation::clocked) {
        throw std::invalid_argument("only clocked blocks accept scheduled triggers");
    }
    pending_.emplace(time, Trigger{std::move(inputs), std::move(path)});
}

std::vector<Simulator::Sample> Simulator::run_until(Tick time) {
    if (time < now_) {
        throw std::invalid_argument("cannot move virtual time backwards");
    }
    std::vector<Sample> samples;
    auto event = pending_.begin();
    while (event != pending_.end() && event->first <= time) {
        const auto& [stamp, trigger] = *event;
        Sample sample{stamp, trigger.path, {}};
        sample.outputs = runner_.trigger(trigger.inputs, trigger.path);
        now_ = stamp;
        event = pending_.erase(event);
        samples.push_back(std::move(sample));
    }
    now_ = time;
    return samples;
}

Signals Simulator::read(const Signals& inputs, const std::vector<std::string>& ports) const {
    return runner_.read(inputs, ports);
}
} // namespace peachpup::runtime
