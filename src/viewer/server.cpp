// SPDX-License-Identifier: Apache-2.0
#include <peachpup/persistence.hpp>
#include <peachpup/viewer.hpp>

#include "assets.hpp"
#include "platform.hpp"

#include <array>
#include <chrono>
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

std::string graph_json(const GraphDescription& graph) {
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
    array(json, graph.definitions, [&](const BlockDescription& block) {
        json += "{\"name\":";
        quoted(json, block.name);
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

bool host_matches(std::string_view headers, std::string_view host) {
    bool found = false;
    while (!headers.empty()) {
        auto end = headers.find("\r\n");
        auto line = headers.substr(0, end);
        headers.remove_prefix(end == headers.npos ? headers.size() : end + 2);
        if (line.size() < 5 || line[4] != ':') {
            continue;
        }
        auto letter = [&](std::size_t position, char lower) {
            return line[position] == lower || line[position] == lower - 'a' + 'A';
        };
        if (!letter(0, 'h') || !letter(1, 'o') || !letter(2, 's') || !letter(3, 't')) {
            continue;
        }
        auto value = line.substr(5);
        const auto start = value.find_first_not_of(" \t");
        if (start == value.npos || found ||
            value.substr(start, value.find_last_not_of(" \t") - start + 1) != host) {
            return false;
        }
        found = true;
    }
    return found;
}

void service(const platform::Socket& client, std::string_view host, std::string_view graph) {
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
    if (end == raw.npos || end >= 8192 || line_end >= end ||
        !host_matches(raw.substr(line_end + 2, end - line_end - 2), host)) {
        reply(client, "400 Bad Request", text, "Invalid viewer request.");
        return;
    }
    auto line = raw.substr(0, line_end);
    const auto method_end = line.find(' ');
    const bool head = line.substr(0, method_end) == "HEAD";
    if (!head && line.substr(0, method_end) != "GET") {
        reply(client, "405 Method Not Allowed", text, "Use GET or HEAD.");
        return;
    }
    line.remove_prefix(method_end + 1);
    const auto route_end = line.find(' ');
    const auto route = line.substr(0, route_end);
    if (route_end == line.npos || (line.substr(route_end + 1) != "HTTP/1.1" &&
                                   line.substr(route_end + 1) != "HTTP/1.0")) {
        reply(client, "400 Bad Request", text, "Invalid viewer request.", head);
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
    Impl(const Block& root, std::uint16_t port)
        : graph(graph_json(*describe_graph(root))), listener(platform::listen(port)),
          host("127.0.0.1:" + std::to_string(listener.port)), url("http://" + host + "/"),
          worker([this](std::stop_token stop) { serve(stop); }) {}

    void serve(std::stop_token stop) {
        while (!stop.stop_requested()) {
            try {
                if (const auto client = platform::accept(listener.socket)) {
                    service(client, host, graph);
                }
            } catch (const std::exception&) {
                // A failed connection must not stop the server for other clients.
            }
        }
    }

    const std::string graph;
    const platform::Listener listener;
    const std::string host;
    const std::string url;
    std::jthread worker;
};

GraphViewer::GraphViewer(const Block& root, std::uint16_t port) : impl_(std::make_unique<Impl>(root, port)) {}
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
