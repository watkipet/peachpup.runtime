// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

#include <map>
#include <sstream>

namespace peachpup::runtime {
namespace {
const char* type_name(Type type) {
    switch (type) {
    case Type::boolean: return "boolean";
    case Type::integer: return "integer";
    case Type::text: return "text";
    case Type::block: return "block";
    case Type::graph_description: return "graph description";
    }
    return "";
}

std::string port_type(const Port& port) {
    if (port.block_type.empty()) {
        return type_name(port.type);
    }
    return "block<" + port.block_type + ">";
}

void describe_block(std::ostream& stream, const Block& block, const std::string& instance,
                    const std::string& indent) {
    stream << indent << instance << " [" << block.name << ", "
           << (block.contract.evaluation == Evaluation::clocked ? "clocked" : "functional")
           << "]\n";
    for (const auto& port : block.contract.inputs) {
        stream << indent << "  input " << port.name << " (" << port_type(port) << ")\n";
    }
    for (const auto& port : block.contract.outputs) {
        stream << indent << "  output " << port.name << " (" << port_type(port) << ")\n";
    }
    if (!block.graph) {
        return;
    }
    for (const auto& child : block.graph->children) {
        describe_block(stream, *child.block, child.name, indent + "  ");
    }
    for (const auto& edge : block.graph->connections) {
        stream << indent << "  "
               << (edge.from.child.empty() ? "input" : edge.from.child) << '.' << edge.from.port
               << " -> "
               << (edge.to.child.empty() ? "output" : edge.to.child) << '.' << edge.to.port << '\n';
    }
}

std::string label(std::string_view value) {
    std::string escaped;
    for (unsigned char character : value) {
        if (character < 32 || character == '"' || character == '|' ||
            character == '#' || character == '&' || character == '<' || character == '>') {
            escaped += "#" + std::to_string(character) + ";";
        } else {
            escaped += static_cast<char>(character);
        }
    }
    return escaped;
}

struct Diagram {
    using Endpoints = std::map<std::string, std::string, std::less<>>;

    std::ostream& stream;
    unsigned next_id = 0;

    std::string id() { return "n" + std::to_string(next_id++); }

    struct Boundary {
        Endpoints inputs;
        Endpoints outputs;
    };

    Boundary block(const Block& block, const std::string& name) {
        stream << "  subgraph " << id() << "[\"" << label(name) << "\"]\n";
        Boundary boundary{ports(block.contract.inputs, "in"), ports(block.contract.outputs, "out")};
        if (block.graph) {
            std::map<std::string, Boundary> children;
            for (const auto& child : block.graph->children) {
                children.emplace(child.name, this->block(*child.block, child.name));
            }
            for (const auto& edge : block.graph->connections) {
                const auto& sources = edge.from.child.empty()
                    ? boundary.inputs : children.at(edge.from.child).outputs;
                const auto& targets = edge.to.child.empty()
                    ? boundary.outputs : children.at(edge.to.child).inputs;
                stream << "  " << sources.at(edge.from.port) << " --> "
                       << targets.at(edge.to.port) << '\n';
            }
        }
        stream << "  end\n";
        return boundary;
    }

    Endpoints ports(const std::vector<Port>& specs, const char* direction) {
        Endpoints endpoints;
        for (const auto& port : specs) {
            auto node = id();
            stream << "  " << node << "[\"" << direction << ' ' << label(port.name)
                   << " (" << label(port_type(port)) << ")\"]\n";
            endpoints.emplace(port.name, node);
        }
        return endpoints;
    }
};
} // namespace

std::string describe(const Block& block) {
    std::ostringstream stream;
    describe_block(stream, block, block.name, "");
    return stream.str();
}

std::string mermaid(const Block& block) {
    std::ostringstream stream;
    stream << "flowchart LR\n";
    Diagram{stream}.block(block, block.name);
    return stream.str();
}
} // namespace peachpup::runtime
