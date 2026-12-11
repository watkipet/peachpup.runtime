// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <peachpup/blocks.hpp>

#include <filesystem>
#include <span>

namespace peachpup::runtime {

using DefinitionId = std::size_t;

struct ChildDescription {
    std::string name;
    DefinitionId definition;
    bool operator==(const ChildDescription&) const = default;
};

struct GraphLayout {
    std::vector<ChildDescription> children;
    std::vector<Connection> connections;
    bool operator==(const GraphLayout&) const = default;
};

struct BlockDescription {
    std::string name;
    Contract contract;
    std::optional<GraphLayout> layout;
    bool native = false;
    bool handles_invalid = false;
    std::optional<NativeBinding> binding;
    // A definition ID is a block-valued constant referencing the same table.
    std::optional<std::variant<bool, std::int64_t, std::string, DefinitionId, Failure>> literal;
    bool values = false;
    std::string type_id;
    bool operator==(const BlockDescription&) const = default;
};

struct GraphDescription {
    static constexpr std::uint32_t current_version = 2;
    std::uint32_t version = current_version;
    DefinitionId root = 0;
    // Definition IDs are indices local to this description.
    std::vector<BlockDescription> definitions;
    bool operator==(const GraphDescription&) const = default;
};

// Resolve explicitly bound native kernels using a caller-owned registry.
using KernelResolver = std::function<Kernel(const NativeBinding&, const Contract&)>;

[[nodiscard]] GraphDescriptionPtr describe_graph(const Block& root);
[[nodiscard]] BlockPtr inspect_graph(const GraphDescription& description);
[[nodiscard]] BlockPtr restore_graph(const GraphDescription& description,
                                     const KernelResolver& resolve = {});
[[nodiscard]] BlockPtr describe_graph_block();
[[nodiscard]] BlockPtr restore_graph_block(KernelResolver resolve = {});

struct GraphCodec {
    // Encode wires "description" to "document"; decode wires "document" to "description".
    BlockPtr encode;
    BlockPtr decode;
};

void save_graph(const std::filesystem::path& path, GraphDescriptionPtr description,
                const GraphCodec& codec);
[[nodiscard]] GraphDescriptionPtr load_graph(const std::filesystem::path& path,
                                             const GraphCodec& codec);

enum class CheckpointResponse { settled, refused };
enum class CheckpointStatus { complete, unsupported, refused, failed };

class CheckpointParticipant {
public:
    virtual ~CheckpointParticipant() = default;
    // Send the request. Acknowledgement may wait for the participant's safe point.
    virtual void request() = 0;
    virtual CheckpointResponse acknowledge() = 0;
    virtual std::shared_ptr<const std::string> capture() = 0;
    // Release the safe point or cancel an outstanding request.
    virtual void finished(CheckpointStatus status) noexcept = 0;
};

struct CheckpointMember {
    std::string instance;
    std::shared_ptr<CheckpointParticipant> participant;
};

struct CheckpointState {
    std::string instance;
    std::shared_ptr<const std::string> data;
};

struct CheckpointResult {
    CheckpointStatus status;
    std::string instance;
    std::string message;
};

using CheckpointWriter = std::function<void(std::span<const CheckpointState>)>;

// A call owns its participants until notification, and invokes the writer only
// after every participant has acknowledged and supplied a snapshot.
[[nodiscard]] CheckpointResult checkpoint(std::span<const CheckpointMember> members,
                                          const CheckpointWriter& write);

} // namespace peachpup::runtime
