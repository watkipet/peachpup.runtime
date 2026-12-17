// SPDX-License-Identifier: Apache-2.0
#include <peachpup/embedded.hpp>
#include <peachpup/os.hpp>
#include <peachpup/runtime.hpp>
#ifdef PEACHPUP_HAS_VIEWER
#include <peachpup/viewer.hpp>
#endif

#include <charconv>
#include <iostream>

namespace {
using namespace peachpup::runtime;

enum class Web { off, open, serve };

struct Options {
    std::filesystem::path codec;
    std::map<std::string, NativeModule, std::less<>> modules;
    Signals inputs;
    bool trigger = false;
    Web web = Web::off;
};

Options options(EmbeddedRuntime& runtime, int argc, char** argv) {
    Options result;
    // Multiple keys from the same image must share one reload transaction.
    std::map<std::filesystem::path, NativeModule> libraries;
    for (int i = 3; i < argc;) {
        const std::string_view option = argv[i++];
        auto argument = [&] {
            if (i == argc) {
                throw std::invalid_argument("missing argument for " + std::string(option));
            }
            return argv[i++];
        };
        if (option == "--codec") {
            result.codec = argument();
        } else if (option == "--native") {
            const std::string key = argument();
            const auto path = std::filesystem::canonical(argument());
            if (!libraries.contains(path)) {
                libraries.emplace(path, runtime.load_native(path));
            }
            if (!result.modules.emplace(key, libraries.at(path)).second) {
                throw std::invalid_argument("duplicate native implementation key " + key);
            }
        } else if (option == "--trigger") {
            result.trigger = true;
        } else if (option == "--web" || option == "--web-no-open") {
            if (result.web != Web::off) {
                throw std::invalid_argument("specify only one browser option");
            }
            result.web = option == "--web" ? Web::open : Web::serve;
        } else if (option == "--text" || option == "--integer" || option == "--boolean") {
            const std::string port = argument();
            const std::string_view raw = argument();
            Value value;
            if (option == "--text") {
                value = std::string(raw);
            } else if (option == "--boolean") {
                if (raw != "true" && raw != "false") {
                    throw std::invalid_argument("invalid Boolean input");
                }
                value = raw == "true";
            } else {
                std::int64_t integer = 0;
                const auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), integer);
                if (error != std::errc{} || end != raw.data() + raw.size()) {
                    throw std::invalid_argument("invalid integer input");
                }
                value = integer;
            }
            if (!result.inputs.emplace(port, std::move(value)).second) {
                throw std::invalid_argument("duplicate input port " + port);
            }
        } else {
            throw std::invalid_argument("unknown option " + std::string(option));
        }
    }
    if (result.codec.empty()) {
        constexpr std::string_view default_codec = PEACHPUP_TEXT_CODEC_FILENAME;
        if (default_codec.empty()) {
            throw std::invalid_argument("specify a graph codec with --codec");
        }
        result.codec = executable_path().parent_path() / default_codec;
    }
    return result;
}

bool print(const Signals& outputs) {
    bool success = true;
    for (const auto& [name, signal] : outputs) {
        if (const auto* error = std::get_if<Failure>(&signal)) {
            std::cerr << name << ": " << error->block << ": " << error->message << '\n';
            success = false;
        } else {
            std::cout << name << ": ";
            const auto& value = std::get<Value>(signal);
            if (const auto* boolean = std::get_if<bool>(&value)) {
                std::cout << (*boolean ? "true" : "false");
            } else if (const auto* integer = std::get_if<std::int64_t>(&value)) {
                std::cout << *integer;
            } else if (const auto* text = std::get_if<std::string>(&value)) {
                std::cout << *text;
            } else if (const auto* block = std::get_if<BlockPtr>(&value)) {
                std::cout << (*block)->name;
            } else {
                std::cout << "graph description";
            }
            std::cout << '\n';
        }
    }
    return success;
}
} // namespace

int main(int argc, char** argv) try {
    using namespace peachpup::runtime;
    if (argc == 1) {
        std::cout << "PeachPup Runtime " << version() << '\n';
        return 0;
    }
    const std::string_view command = argv[1];
    if (argc < 3 || (command != "--inspect-graph" && command != "--mermaid-graph" &&
                    command != "--view-graph" && command != "--run-graph")) {
        std::cerr << "Usage: peachpup-runtime --inspect-graph|--mermaid-graph|--view-graph|--run-graph FILE "
                     "[--codec LIB] [--native KEY LIB] [--text|--integer|--boolean PORT VALUE] "
                     "[--trigger] [--web|--web-no-open]\n";
        return 2;
    }

    EmbeddedRuntime runtime;
    auto flags = options(runtime, argc, argv);
    if (command == "--view-graph" && flags.web == Web::off) {
        flags.web = Web::open;
    }
#ifndef PEACHPUP_HAS_VIEWER
    if (flags.web != Web::off) {
        throw std::invalid_argument("rebuild with PEACHPUP_BUILD_VIEWER enabled");
    }
#endif
    if (flags.web != Web::off && command != "--run-graph" && command != "--view-graph") {
        throw std::invalid_argument("use --view-graph or --run-graph with the browser option");
    }
    auto codec = runtime.load_codec(flags.codec);
    if (command == "--inspect-graph" || command == "--mermaid-graph") {
        const auto graph = os::inspect_file(argv[2], codec);
        std::cout << (command == "--inspect-graph" ? describe(*graph) : mermaid(*graph));
        return 0;
    }
#ifdef PEACHPUP_HAS_VIEWER
    if (command == "--view-graph") {
        peachpup::viewer::GraphViewer viewer(*os::inspect_file(argv[2], codec), flags.modules, cmake_toolchain());
        peachpup::viewer::announce(viewer, flags.web == Web::open, std::cerr);
        viewer.wait();
        return 0;
    }
#endif

    auto vm = os::boot(argv[2], codec, [&](const NativeBinding& native, const Contract& required) -> Kernel {
        auto module = flags.modules.find(native.key);
        if (module == flags.modules.end()) {
            return {};
        }
        auto block = module->second.create(native);
        if (block->contract != required) {
            throw std::invalid_argument("native module contract differs for " + native.key);
        }
        return block->kernel;
    });
#ifdef PEACHPUP_HAS_VIEWER
    std::unique_ptr<peachpup::viewer::GraphViewer> viewer;
    if (flags.web != Web::off) {
        viewer = std::make_unique<peachpup::viewer::GraphViewer>(vm.graph(), flags.modules, cmake_toolchain());
        peachpup::viewer::announce(*viewer, flags.web == Web::open, std::cerr);
    }
#endif
    Signals outputs;
    if (flags.trigger) {
        vm.schedule(0, std::move(flags.inputs));
        outputs = std::move(vm.run_until(0).front().outputs);
    } else {
        outputs = vm.read(flags.inputs);
    }
    const bool success = print(outputs);
#ifdef PEACHPUP_HAS_VIEWER
    if (viewer && success) {
        std::cout.flush();
        viewer->wait();
    }
#endif
    return success ? 0 : 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
