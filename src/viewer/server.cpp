// SPDX-License-Identifier: Apache-2.0
#include <peachpup/persistence.hpp>
#include <peachpup/viewer.hpp>

#include "assets.hpp"
#include "platform.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <sstream>
#include <ostream>
#include <stop_token>
#include <thread>

namespace peachpup::viewer {
namespace {
using namespace runtime;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void quoted(std::string& json, std::string_view text) {
    constexpr std::string_view hex = "0123456789abcdef";
    json += '"';
    for (const auto c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            json += '\\';
        } else if (byte < 32) {
            json += "\\u00";
            json += hex[byte >> 4];
            json += hex[byte & 15];
            continue;
        }
        json += c;
    }
    json += '"';
}

std::string_view type_name(Type type) {
    switch (type) {
        case Type::boolean: return "boolean";
        case Type::integer: return "integer";
        case Type::text: return "text";
        case Type::block: return "block";
        case Type::graph_description: return "graph description";
    }
    throw std::invalid_argument("unknown viewer port type");
}

template<class Range, class Append>
void array(std::string& json, const Range& values, Append append) {
    json += '[';
    bool first = true;
    for (const auto& value : values) {
        if (!std::exchange(first, false)) {
            json += ',';
        }
        append(value);
    }
    json += ']';
}

std::string graph_json(const GraphDescription& graph, const std::vector<std::string>& sources) {
    auto json = "{\"root\":" + std::to_string(graph.root) + ",\"definitions\":";
    auto ports = [&](const std::vector<Port>& list) {
        array(json, list, [&](const Port& port) {
            json += "{\"name\":";
            quoted(json, port.name);
            json += ",\"type\":";
            if (port.block_type.empty()) {
                quoted(json, type_name(port.type));
            } else {
                quoted(json, "block<" + port.block_type + ">");
            }
            json += '}';
        });
    };
    auto endpoint = [&](const Endpoint& end) {
        json += "{\"child\":";
        quoted(json, end.child);
        json += ",\"port\":";
        quoted(json, end.port);
        json += '}';
    };
    std::size_t definition = 0;
    array(json, graph.definitions, [&](const BlockDescription& block) {
        json += "{\"name\":";
        quoted(json, block.name);
        if (!sources[definition].empty()) {
            json += ",\"sourcePath\":";
            quoted(json, sources[definition]);
        }
        ++definition;
        json += ",\"evaluation\":";
        quoted(json, block.contract.evaluation == Evaluation::clocked ? "clocked" : "functional");
        json += ",\"inputs\":";
        ports(block.contract.inputs);
        json += ",\"outputs\":";
        ports(block.contract.outputs);
        if (block.literal) {
            if (const auto* definition = std::get_if<DefinitionId>(&*block.literal)) {
                json += ",\"blockValue\":" + std::to_string(*definition);
            }
        }
        json += ",\"children\":";
        if (block.layout) {
            array(json, block.layout->children, [&](const ChildDescription& child) {
                json += "{\"name\":";
                quoted(json, child.name);
                json += ",\"definition\":";
                json += std::to_string(child.definition);
                json += '}';
            });
            json += ",\"connections\":";
            array(json, block.layout->connections, [&](const Connection& edge) {
                json += "{\"from\":";
                endpoint(edge.from);
                json += ",\"to\":";
                endpoint(edge.to);
                json += '}';
            });
        } else {
            json += "null,\"connections\":[]";
        }
        json += '}';
    });
    return json + '}';
}

bool send_all(const platform::Socket& client, std::string_view bytes) {
    const auto deadline = Clock::now() + 2s;
    while (!bytes.empty() && Clock::now() < deadline) {
        auto size = platform::send(client, bytes);
        if (size == 0) {
            return false;
        }
        bytes.remove_prefix(size);
    }
    return bytes.empty();
}

void reply(const platform::Socket& client, std::string_view status, std::string_view type,
           std::string_view body, bool head = false) {
    std::string header = "HTTP/1.1 ";
    header += status;
    header += "\r\nContent-Type: ";
    header += type;
    header += "\r\nContent-Length: " + std::to_string(body.size()) +
              "\r\nCache-Control: no-store\r\nConnection: close\r\n"
              "X-Content-Type-Options: nosniff\r\n"
              "Content-Security-Policy: default-src 'none'; script-src 'self'; "
              "style-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'\r\n\r\n";
    if (send_all(client, header) && !head) {
        send_all(client, body);
    }
}

constexpr std::string_view text = "text/plain; charset=utf-8";

using Modules = std::map<std::string, NativeModule, std::less<>>;
constexpr std::size_t source_limit = 1024 * 1024;
constexpr std::string_view json_type = "application/json; charset=utf-8";

bool valid_source(std::string_view source) {
    for (std::size_t i = 0; i < source.size();) {
        const auto lead = static_cast<unsigned char>(source[i++]);
        if (lead == 0 || (lead >= 0x80 && (lead < 0xc2 || lead > 0xf4))) {
            return false;
        }
        if (lead < 0x80) {
            continue;
        }
        const std::size_t length = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (source.size() - i < length) {
            return false;
        }
        const auto next = static_cast<unsigned char>(source[i]);
        if ((lead == 0xe0 && next < 0xa0) || (lead == 0xed && next >= 0xa0) ||
            (lead == 0xf0 && next < 0x90) || (lead == 0xf4 && next >= 0x90)) {
            return false;
        }
        for (const auto byte : source.substr(i, length)) {
            if ((static_cast<unsigned char>(byte) & 0xc0) != 0x80) {
                return false;
            }
        }
        i += length;
    }
    return true;
}

struct Editor {
    struct Revision {
        std::size_t definition;
        std::string expected;
        BlockPtr block;
    };

    const GraphDescription& graph;
    const Modules modules;
    const std::shared_ptr<NativeToolchain> tools;
    std::map<std::size_t, Revision> revisions;
    std::size_t next_revision = 1;

    std::vector<std::string> paths() const {
        std::vector<std::string> result(graph.definitions.size());
        if (!tools) {
            return result;
        }
        for (std::size_t i = 0; i < result.size(); ++i) {
            const auto& binding = graph.definitions[i].binding;
            if (!binding) {
                continue;
            }
            const auto module = modules.find(binding->key);
            if (module == modules.end()) {
                continue;
            }
            std::istringstream manifest(module->second.source_manifest());
            const auto prefix = "source." + binding->key + "=";
            for (std::string line; std::getline(manifest, line);) {
                if (line.ends_with('\r')) {
                    line.pop_back();
                }
                if (line.starts_with(prefix)) {
                    result[i] = line.substr(prefix.size());
                    break;
                }
            }
        }
        return result;
    }

    void open(const platform::Socket& client, std::size_t id) {
        const auto& definition = graph.definitions[id];
        const auto& binding = *definition.binding;
        const auto& module = modules.at(binding.key);
        BlockPtr block;
        try {
            block = module.create(binding);
        } catch (const std::exception&) {
            throw std::runtime_error("Could not instantiate the native block for source validation.");
        }
        if (!block || block->contract != definition.contract) {
            throw std::runtime_error("The native block contract differs from the graph.");
        }
        auto source = tools->read(module, binding);
        if (source.size() > source_limit) {
            throw std::runtime_error("The source exceeds the 1 MiB editor limit.");
        }
        if (!valid_source(source)) {
            throw std::runtime_error("The editor requires UTF-8 source text.");
        }
        const auto revision = next_revision++;
        std::string response = "{\"revision\":\"" + std::to_string(revision) + "\",\"source\":";
        quoted(response, source);
        response += ",\"location\":";
        quoted(response, tools->location(module));
        response += '}';
        if (revisions.size() == 8) {
            revisions.erase(revisions.begin());
        }
        revisions.emplace(revision, Revision{id, std::move(source), std::move(block)});
        reply(client, "200 OK", json_type, response);
    }

    void apply(const platform::Socket& client, std::size_t id, std::size_t revision, const std::string& edited) {
        const auto found = revisions.find(revision);
        if (found == revisions.end() || found->second.definition != id) {
            reply(client, "409 Conflict", text, "This editor revision expired. Save your draft separately and reopen source to continue.");
            return;
        }
        const auto& binding = *graph.definitions[id].binding;
        if (!valid_source(edited)) {
            throw std::runtime_error("The editor requires UTF-8 source text.");
        }
        if (edited == found->second.expected) {
            reply(client, "200 OK", text, "The source is unchanged.");
            return;
        }
        auto message = tools->apply(modules.at(binding.key), binding, found->second.expected, edited);
        revisions.erase(found);
        reply(client, "200 OK", text, message);
    }
};

using Headers = std::map<std::string, std::string_view, std::less<>>;
bool parse_headers(std::string_view raw, Headers& headers) {
    while (!raw.empty()) {
        const auto end = raw.find("\r\n");
        const auto line = raw.substr(0, end);
        raw.remove_prefix(end == raw.npos ? raw.size() : end + 2);
        const auto colon = line.find(':');
        if (colon == line.npos || colon == 0) {
            return false;
        }
        std::string name(line.substr(0, colon));
        for (auto& c : name) {
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                std::string_view("!#$%&'*+-.^`_|~").find(c) != std::string_view::npos) {
                continue;
            }
            if (c >= 'A' && c <= 'Z') {
                c += 'a' - 'A';
            } else {
                return false;
            }
        }
        auto value = line.substr(colon + 1);
        const auto start = value.find_first_not_of(" \t");
        value = start == value.npos ? std::string_view{} :
            value.substr(start, value.find_last_not_of(" \t") - start + 1);
        if (std::ranges::any_of(value, [](unsigned char c) { return (c < 32 && c != '\t') || c == 127; }) ||
            !headers.emplace(std::move(name), value).second) {
            return false;
        }
    }
    return true;
}

bool number(std::string_view value, std::size_t& result) {
    if (value.empty()) {
        return false;
    }
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size();
}

void edit(const platform::Socket& client, std::string_view route, Headers& headers,
          std::string_view host, std::string body, Editor& editor, const std::vector<std::string>& paths) {
    route.remove_prefix(std::string_view("/api/source/").size());
    const auto slash = route.find('/');
    std::size_t id;
    if (slash == route.npos || !number(route.substr(0, slash), id) ||
        id >= paths.size() || paths[id].empty()) {
        reply(client, "404 Not Found", text, "Source editing is unavailable for this block.");
        return;
    }
    const auto action = route.substr(slash + 1);
    if (headers["origin"] != "http://" + std::string(host) || headers["x-peachpup-editor"] != "1") {
        reply(client, "403 Forbidden", text, "Source editing requires the viewer origin.");
        return;
    }
    std::size_t size;
    if (headers.contains("transfer-encoding") || !number(headers["content-length"], size) ||
        body.size() > size || (action == "open" && size != 0)) {
        reply(client, "400 Bad Request", text, "Invalid editor request body.");
        return;
    }
    if (size > source_limit) {
        reply(client, "413 Content Too Large", text, "The source exceeds the 1 MiB editor limit.");
        return;
    }
    const auto deadline = Clock::now() + 2s;
    std::array<char, 8192> buffer;
    while (body.size() < size && Clock::now() < deadline) {
        const auto read = platform::receive(client, std::span(buffer).first(std::min(buffer.size(), size - body.size())));
        if (read == 0) {
            break;
        }
        body.append(buffer.data(), read);
    }
    if (body.size() != size) {
        reply(client, "400 Bad Request", text, "Incomplete editor request body.");
        return;
    }
    try {
        if (action == "open") {
            editor.open(client, id);
        } else if (std::size_t revision; action == "apply" && number(headers["x-peachpup-revision"], revision)) {
            editor.apply(client, id, revision, body);
        } else {
            reply(client, "400 Bad Request", text, "Invalid editor action or revision.");
        }
    } catch (const std::exception& error) {
        reply(client, "422 Unprocessable Content", text, error.what());
    }
}

void service(const platform::Socket& client, std::string_view host, std::string_view graph,
             Editor& editor, const std::vector<std::string>& paths) {
    std::string request;
    std::array<char, 2048> buffer;
    const auto deadline = Clock::now() + 1s;
    std::size_t end = request.npos;
    while (request.size() < 8192 && Clock::now() < deadline) {
        auto size = platform::receive(client, buffer);
        if (size == 0) {
            return;
        }
        request.append(buffer.data(), size);
        end = request.find("\r\n\r\n");
        if (end != request.npos) {
            break;
        }
    }
    const std::string_view raw = request;
    auto line_end = raw.find("\r\n");
    Headers headers;
    if (end == raw.npos || end >= 8192 || line_end >= end ||
        !parse_headers(raw.substr(line_end + 2, end - line_end - 2), headers) || headers["host"] != host) {
        reply(client, "400 Bad Request", text, "Invalid viewer request.");
        return;
    }
    auto line = raw.substr(0, line_end);
    const auto method_end = line.find(' ');
    const bool head = line.substr(0, method_end) == "HEAD";
    const bool post = line.substr(0, method_end) == "POST";
    if (!head && !post && line.substr(0, method_end) != "GET") {
        reply(client, "405 Method Not Allowed", text, "Use GET, HEAD or POST.");
        return;
    }
    line.remove_prefix(method_end + 1);
    const auto route_end = line.find(' ');
    const auto route = line.substr(0, route_end);
    if (route_end == line.npos || (line.substr(route_end + 1) != "HTTP/1.1" &&
                                   line.substr(route_end + 1) != "HTTP/1.0")) {
        reply(client, "400 Bad Request", text, "Invalid viewer request.", head);
    } else if (post) {
        if (route.starts_with("/api/source/")) {
            edit(client, route, headers, host, request.substr(end + 4), editor, paths);
        } else {
            reply(client, "405 Method Not Allowed", text, "Use GET or HEAD.");
        }
    } else if (route == "/") {
        reply(client, "200 OK", "text/html; charset=utf-8", assets::html, head);
    } else if (route == "/styles.css") {
        reply(client, "200 OK", "text/css; charset=utf-8", assets::styles, head);
    } else if (route == "/app.js") {
        reply(client, "200 OK", "text/javascript; charset=utf-8", assets::script, head);
    } else if (route == "/api/graph") {
        reply(client, "200 OK", "application/json; charset=utf-8", graph, head);
    } else {
        reply(client, "404 Not Found", text, "Viewer resource not found.", head);
    }
}
} // namespace

struct GraphViewer::Impl {
    Impl(const Block& root, Modules modules, std::shared_ptr<NativeToolchain> tools, std::uint16_t port)
        : description(describe_graph(root)), editor{*description, std::move(modules), std::move(tools), {}},
          paths(editor.paths()), graph(graph_json(*description, paths)), listener(platform::listen(port)),
          host("127.0.0.1:" + std::to_string(listener.port)), url("http://" + host + "/"),
          worker([this](std::stop_token stop) { serve(stop); }) {}

    void serve(std::stop_token stop) {
        while (!stop.stop_requested()) {
            try {
                if (const auto client = platform::accept(listener.socket)) {
                    service(client, host, graph, editor, paths);
                }
            } catch (const std::exception&) {
                // A failed connection must not stop the server for other clients.
            }
        }
    }

    const GraphDescriptionPtr description;
    Editor editor;
    const std::vector<std::string> paths;
    const std::string graph;
    const platform::Listener listener;
    const std::string host;
    const std::string url;
    std::jthread worker;
};

GraphViewer::GraphViewer(const Block& root, std::uint16_t port) : GraphViewer(root, {}, {}, port) {}
GraphViewer::GraphViewer(const Block& root, Modules modules, std::shared_ptr<NativeToolchain> tools,
                         std::uint16_t port)
    : impl_(std::make_unique<Impl>(root, std::move(modules), std::move(tools), port)) {}
GraphViewer::~GraphViewer() = default;
const std::string& GraphViewer::url() const { return impl_->url; }
void GraphViewer::open_browser() const { platform::open_browser(url()); }
void GraphViewer::wait() { impl_->worker.join(); }

void announce(const GraphViewer& viewer, bool open, std::ostream& output) {
    output << "PeachPup graph at " << viewer.url() << std::endl;
    if (open) {
        try {
            viewer.open_browser();
        } catch (const std::exception& error) {
            output << error.what() << ". Open the URL above to view the graph.\n";
        }
    }
}

} // namespace peachpup::viewer
