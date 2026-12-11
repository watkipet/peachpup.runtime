// SPDX-License-Identifier: Apache-2.0
#include <peachpup/blocks.hpp>

namespace peachpup::runtime {
namespace {

BlockPtr compose_factory(std::string name, BlockPtr prototype, std::string type,
                         std::vector<Port> fields, std::string member) {
    auto modifier = Block::modify(type, fields, std::move(member));
    Graph graph{{{"modify", modifier}}, {}};
    if (prototype) {
        graph.children.push_back({"template", Block::constant("Template block",
            {"block", Type::block, type}, Value{std::move(prototype)})});
        graph.connections.push_back({{"template", "block"}, {"modify", "template"}});
    } else {
        fields.insert(fields.begin(), {"template", Type::block, type});
    }
    for (const auto& port : fields) {
        graph.connections.push_back({{"", port.name}, {"modify", port.name}});
    }
    graph.connections.push_back({{"modify", "block"}, {"", "block"}});
    return Block::composite(std::move(name), {std::move(fields), {{"block", Type::block, std::move(type)}}},
                            std::move(graph));
}

} // namespace

BlockPtr Block::modify(std::string type, std::vector<Port> fields, std::string member) {
    if (type.empty() || fields.empty()) {
        throw std::invalid_argument("a modifier needs a nominal type and replacement properties");
    }
    fields.insert(fields.begin(), {"template", Type::block, type});
    Contract contract{fields, {{"block", Type::block, type}}};
    const auto configuration = member;
    return primitive("Modify block properties", std::move(contract),
        [member = std::move(member), fields = std::move(fields)](const Signals& inputs) {
            const auto& prototype = std::get<BlockPtr>(std::get<Value>(inputs.at("template")));
            const auto& record = member.empty() ? *prototype : inspect(*prototype, {member});
            for (auto port = fields.begin() + 1; port != fields.end(); ++port) {
                bool compatible = false;
                for (const auto& output : record.contract.outputs) {
                    if (output == *port) {
                        compatible = true;
                        break;
                    }
                }
                if (!compatible) {
                    throw std::invalid_argument("incompatible stored property " + port->name);
                }
            }
            auto changes = inputs;
            changes.erase("template");
            auto updated = record.with_values(changes);
            if (!member.empty()) {
                updated = prototype->with_child(member, std::move(updated));
            }
            return Signals{{"block", Value{std::move(updated)}}};
        })->with_binding({"peachpup.modify", 1, configuration});
}

BlockPtr Block::factory(std::string name, BlockPtr prototype, std::vector<Port> fields, std::string member) {
    if (!prototype) {
        throw std::invalid_argument("a factory needs a template block");
    }
    auto type = prototype->type_id;
    return compose_factory(std::move(name), std::move(prototype), std::move(type),
                           std::move(fields), std::move(member));
}

BlockPtr Block::factory(std::string name, std::string type, std::vector<Port> fields, std::string member) {
    return compose_factory(std::move(name), {}, std::move(type), std::move(fields), std::move(member));
}

} // namespace peachpup::runtime
