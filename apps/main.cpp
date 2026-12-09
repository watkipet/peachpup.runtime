// SPDX-License-Identifier: Apache-2.0
#include <peachpup/persistence.hpp>
#include <peachpup/runtime.hpp>

#include <iostream>
#include <string_view>

int main(int argc, char** argv) try {
    using namespace peachpup::runtime;

    if (argc == 1) {
        std::cout << "PeachPup Runtime " << version() << '\n';
        return 0;
    }
    const std::string_view command = argv[1];
    if (argc == 3 && (command == "--inspect-graph" || command == "--mermaid-graph")) {
        const auto description = load_graph(argv[2], text_graph_codec());
        const auto graph = inspect_graph(*description);
        std::cout << (command == "--inspect-graph" ? describe(*graph) : mermaid(*graph));
        return 0;
    }
    std::cerr << "Usage: peachpup-runtime [--inspect-graph|--mermaid-graph FILE]\n";
    return 2;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
