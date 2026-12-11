// SPDX-License-Identifier: Apache-2.0
#include <peachpup/extensions.hpp>

#include <charconv>
#include <locale>
#include <sstream>
#include <utility>

namespace peachpup::runtime {
namespace {

constexpr std::pair<Type, std::string_view> types[] = {
    {Type::boolean, "boolean"}, {Type::integer, "integer"}, {Type::text, "text"},
    {Type::block, "block"},
    {Type::graph_description, "graph-description"}
};

void write_string(std::ostream& out, std::string_view value) {
    constexpr std::string_view hex = "0123456789abcdef";
    out << '"';
    for (unsigned char c : value) {
        if (c == '\\' || c == '"') {
            out << '\\' << static_cast<char>(c);
        } else if (c >= 0x20 && c <= 0x7e) {
            out << static_cast<char>(c);
        } else {
            out << "\\x" << hex[c >> 4] << hex[c & 15];
        }
    }
    out << '"';
}

void write_ports(std::ostream& out, std::string_view label, const std::vector<Port>& ports) {
    out << label << ' ' << ports.size() << '\n';
    for (const auto& port : ports) {
        write_string(out, port.name);
        if (!port.block_type.empty()) {
            out << " typed-block ";
            write_string(out, port.block_type);
            out << '\n';
            continue;
        }
        for (const auto& [type, name] : types) {
            if (type == port.type) {
                out << ' ' << name << '\n';
                break;
            }
        }
    }
}

void write_failure(std::ostream& out, const Failure& failure, unsigned depth = 0) {
    if (depth > 128) throw std::invalid_argument("graph failure nesting exceeds 128 levels");
    write_string(out, failure.block);
    out << ' ';
    write_string(out, failure.message);
    out << ' ' << failure.causes.size() << ' ';
    for (const auto& cause : failure.causes) {
        write_failure(out, cause, depth + 1);
    }
}

std::string encode(const GraphDescription& description) {
    (void)inspect_graph(description);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "PEACHPUP-GRAPH 2 " << description.version << ' ' << description.root
        << ' ' << description.definitions.size() << '\n';
    for (const auto& definition : description.definitions) {
        out << "block ";
        write_string(out, definition.name);
        out << ' ' << (definition.contract.evaluation == Evaluation::clocked ? "clocked" : "functional")
            << ' ' << definition.native << ' ' << definition.handles_invalid << ' '
            << definition.binding.has_value() << ' ' << definition.layout.has_value() << ' '
            << definition.literal.has_value() << ' ' << definition.values << ' ';
        write_string(out, definition.type_id);
        out << '\n';
        if (definition.literal) {
            out << "constant ";
            std::visit([&]<class T>(const T& value) {
                if constexpr (std::same_as<T, bool>) out << "boolean " << value;
                else if constexpr (std::same_as<T, std::int64_t>) out << "integer " << value;
                else if constexpr (std::same_as<T, DefinitionId>) out << "block " << value;
                else if constexpr (std::same_as<T, std::string>) {
                    out << "text ";
                    write_string(out, value);
                } else {
                    out << "failure ";
                    write_failure(out, value);
                }
            }, *definition.literal);
            out << '\n';
        }
        write_ports(out, "inputs", definition.contract.inputs);
        write_ports(out, "outputs", definition.contract.outputs);
        if (definition.binding) {
            out << "binding ";
            write_string(out, definition.binding->key);
            out << ' ' << definition.binding->version << ' ';
            write_string(out, definition.binding->configuration);
            out << '\n';
        }
        if (definition.layout) {
            out << "children " << definition.layout->children.size() << '\n';
            for (const auto& child : definition.layout->children) {
                write_string(out, child.name);
                out << ' ' << child.definition << '\n';
            }
            out << "connections " << definition.layout->connections.size() << '\n';
            for (const auto& connection : definition.layout->connections) {
                write_string(out, connection.from.child);
                out << ' ';
                write_string(out, connection.from.port);
                out << ' ';
                write_string(out, connection.to.child);
                out << ' ';
                write_string(out, connection.to.port);
                out << '\n';
            }
        }
    }
    return out.str();
}

class Reader {
public:
    explicit Reader(std::string_view document) : remaining_(document) {}

    std::string_view word() {
        trim();
        auto size = remaining_.find_first_of(whitespace);
        auto word = remaining_.substr(0, size);
        remaining_.remove_prefix(word.size());
        if (word.empty()) {
            throw std::invalid_argument("unexpected end of graph document");
        }
        return word;
    }

    void expect(std::string_view token) {
        if (word() != token) {
            throw std::invalid_argument("expected graph token " + std::string(token));
        }
    }

    template<class Integer>
    Integer number() {
        Integer value{};
        auto token = word();
        auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
        if (error != std::errc{} || end != token.data() + token.size()) {
            throw std::invalid_argument("invalid integer in graph document");
        }
        return value;
    }

    std::size_t count() {
        auto value = number<std::size_t>();
        if (value > remaining_.size()) {
            throw std::invalid_argument("graph record count exceeds remaining document");
        }
        return value;
    }

    bool flag() {
        const auto value = word();
        if (value == "0") {
            return false;
        }
        if (value == "1") {
            return true;
        }
        throw std::invalid_argument("invalid flag in graph document");
    }

    std::string string() {
        trim();
        if (take() != '"') {
            throw std::invalid_argument("expected a quoted graph field");
        }
        std::string value;
        while (true) {
            auto c = take();
            if (c == '"') {
                return value;
            }
            if (c == '\\') {
                c = take();
                if (c == 'x') {
                    const auto high = nibble(take());
                    const auto low = nibble(take());
                    c = static_cast<char>((high << 4) | low);
                } else if (c != '\\' && c != '"') {
                    throw std::invalid_argument("invalid graph string escape");
                }
            }
            value += c;
        }
    }

    void end() {
        trim();
        if (!remaining_.empty()) {
            throw std::invalid_argument("trailing graph data");
        }
    }

private:
    static constexpr std::string_view whitespace = " \t\r\n";
    std::string_view remaining_;

    void trim() {
        const auto start = remaining_.find_first_not_of(whitespace);
        remaining_.remove_prefix(start == remaining_.npos ? remaining_.size() : start);
    }

    char take() {
        if (remaining_.empty()) {
            throw std::invalid_argument("unterminated quoted graph field");
        }
        char c = remaining_.front();
        remaining_.remove_prefix(1);
        return c;
    }

    static unsigned nibble(char c) {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        throw std::invalid_argument("invalid hex escape in graph document");
    }
};

Type read_type(std::string_view token) {
    for (const auto& [type, name] : types) {
        if (name == token) {
            return type;
        }
    }
    throw std::invalid_argument("unknown graph port type");
}

std::vector<Port> read_ports(Reader& in, std::string_view label, bool extended) {
    in.expect(label);
    std::vector<Port> ports;
    const auto count = in.count();
    for (std::size_t i = 0; i < count; ++i) {
        auto name = in.string();
        const auto token = in.word();
        if (extended && token == "typed-block") {
            auto type = in.string();
            if (type.empty()) throw std::invalid_argument("empty nominal block type");
            ports.push_back({std::move(name), Type::block, std::move(type)});
        } else {
            ports.push_back({std::move(name), read_type(token)});
        }
    }
    return ports;
}

GraphLayout read_layout(Reader& in) {
    GraphLayout layout;
    in.expect("children");
    const auto children = in.count();
    for (std::size_t i = 0; i < children; ++i) {
        layout.children.push_back({in.string(), in.number<DefinitionId>()});
    }
    in.expect("connections");
    const auto connections = in.count();
    for (std::size_t i = 0; i < connections; ++i) {
        layout.connections.push_back({{in.string(), in.string()}, {in.string(), in.string()}});
    }
    return layout;
}

Failure read_failure(Reader& in, unsigned depth = 0) {
    if (depth > 128) throw std::invalid_argument("graph failure nesting exceeds 128 levels");
    Failure failure{in.string(), in.string(), {}};
    const auto count = in.count();
    for (std::size_t i = 0; i < count; ++i) {
        failure.causes.push_back(read_failure(in, depth + 1));
    }
    return failure;
}

GraphDescriptionPtr decode(std::string_view document) {
    Reader in(document);
    in.expect("PEACHPUP-GRAPH");
    const auto format = in.number<unsigned>();
    if (format != 1 && format != 2) throw std::invalid_argument("unsupported graph text version");
    auto description = std::make_shared<GraphDescription>();
    description->version = in.number<std::uint32_t>();
    description->root = in.number<DefinitionId>();
    const auto count = in.count();
    for (std::size_t i = 0; i < count; ++i) {
        in.expect("block");
        BlockDescription block;
        block.name = in.string();
        const auto mode = in.word();
        if (mode == "clocked") {
            block.contract.evaluation = Evaluation::clocked;
        } else if (mode != "functional") {
            throw std::invalid_argument("unknown graph evaluation mode");
        }
        block.native = in.flag();
        block.handles_invalid = in.flag();
        const bool binding = in.flag();
        const bool layout = in.flag();
        if (format == 2) {
            const bool literal = in.flag();
            block.values = in.flag();
            block.type_id = in.string();
            if (literal) {
                in.expect("constant");
                const auto type = in.word();
                if (type == "boolean") block.literal = in.flag();
                else if (type == "integer") block.literal = in.number<std::int64_t>();
                else if (type == "block") block.literal = in.number<DefinitionId>();
                else if (type == "text") block.literal = in.string();
                else if (type == "failure") block.literal = read_failure(in);
                else throw std::invalid_argument("unknown graph constant type");
            }
        }
        block.contract.inputs = read_ports(in, "inputs", format == 2);
        block.contract.outputs = read_ports(in, "outputs", format == 2);
        if (binding) {
            in.expect("binding");
            block.binding = NativeBinding{in.string(), in.number<std::uint32_t>(), in.string()};
        }
        if (layout) {
            block.layout = read_layout(in);
        }
        description->definitions.push_back(std::move(block));
    }
    in.end();
    (void)inspect_graph(*description);
    return description;
}

} // namespace

extern "C" PEACHPUP_EXPORT void peachpup_codec_cpp_v4(GraphCodec* codec) {
    auto encoder = Block::primitive("Encode PeachPup graph text",
        {{{"description", Type::graph_description}}, {{"document", Type::text}}},
        [](const Signals& inputs) {
            const auto& graph = std::get<GraphDescriptionPtr>(std::get<Value>(inputs.at("description")));
            return Signals{{"document", Value{encode(*graph)}}};
        });
    auto decoder = Block::primitive("Decode PeachPup graph text",
        {{{"document", Type::text}}, {{"description", Type::graph_description}}},
        [](const Signals& inputs) {
            const auto& document = std::get<std::string>(std::get<Value>(inputs.at("document")));
            return Signals{{"description", Value{decode(document)}}};
        });
    *codec = {std::move(encoder), std::move(decoder)};
}

} // namespace peachpup::runtime
