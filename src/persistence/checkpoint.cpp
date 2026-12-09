// SPDX-License-Identifier: Apache-2.0
#include <peachpup/persistence.hpp>

#include <set>

namespace peachpup::runtime {
namespace {

struct Requests {
    std::vector<std::shared_ptr<CheckpointParticipant>> requested;
    CheckpointStatus status = CheckpointStatus::failed;

    ~Requests() {
        for (const auto& participant : requested) {
            participant->finished(status);
        }
    }
};

} // namespace

CheckpointResult checkpoint(std::span<const CheckpointMember> members,
                            const CheckpointWriter& write) {
    if (!write) {
        return {CheckpointStatus::failed, {}, "checkpoint requires a writer"};
    }

    std::set<std::string_view> names;
    std::set<const CheckpointParticipant*> participants;
    for (const auto& member : members) {
        if (!member.participant) {
            return {CheckpointStatus::unsupported, member.instance, "participant cannot checkpoint"};
        }
        if (member.instance.empty() || !names.insert(member.instance).second ||
            !participants.insert(member.participant.get()).second) {
            return {CheckpointStatus::failed, member.instance, "invalid or duplicate participant"};
        }
    }

    Requests requests;
    requests.requested.reserve(members.size());
    std::string instance;
    try {
        for (const auto& member : members) {
            instance = member.instance;
            requests.requested.push_back(member.participant);
            member.participant->request();
        }
        for (const auto& member : members) {
            instance = member.instance;
            const auto response = member.participant->acknowledge();
            if (response == CheckpointResponse::refused) {
                requests.status = CheckpointStatus::refused;
                return {requests.status, instance, "participant refused the checkpoint"};
            }
            if (response != CheckpointResponse::settled) {
                return {CheckpointStatus::failed, instance, "participant returned an unknown acknowledgement"};
            }
        }
        std::vector<CheckpointState> states;
        states.reserve(members.size());
        for (const auto& member : members) {
            instance = member.instance;
            auto captured = member.participant->capture();
            if (!captured) {
                return {CheckpointStatus::failed, instance, "participant did not supply a snapshot"};
            }
            states.push_back({instance, std::move(captured)});
        }
        instance.clear();
        write(states);
        requests.status = CheckpointStatus::complete;
        return {requests.status, {}, {}};
    } catch (const std::exception& error) {
        return {CheckpointStatus::failed, instance, error.what()};
    } catch (...) {
        return {CheckpointStatus::failed, instance, "unknown checkpoint exception"};
    }
}

} // namespace peachpup::runtime
