// SPDX-License-Identifier: Apache-2.0
#include <peachpup/embedded.hpp>

#include <iostream>

using namespace peachpup::runtime;

void check(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

int main(int argc, char** argv) try {
    check(argc == 3, "expected C and C++ fixture libraries");
    BlockPtr echo, produced;
    {
        EmbeddedRuntime first, second;
        echo = first.load_native(argv[1]).create({"fixture.echo"});
        auto rejecting = second.load_native(argv[1]).create({"fixture.echo", 1, "error"});
        const auto invalid = second.evaluate(rejecting, {{"source", Value{std::string("hello")}}});
        check(std::get<Failure>(invalid.at("result")).message == "fixture rejected input",
              "independent modules should use their own configuration");

        auto graph = second.load_native(argv[2]).create({"fixture.factory", 1, "module still loaded"});
        const auto output = first.evaluate(graph);
        produced = std::get<BlockPtr>(std::get<Value>(output.at("graph")));
    }
    auto echoed = EmbeddedRuntime{}.evaluate(echo, {{"source", Value{std::string("a\0b", 3)}}});
    check(std::get<std::string>(std::get<Value>(echoed.at("result"))) == std::string("a\0b", 3),
          "C ABI must retain the module and copy all bytes");
    auto result = EmbeddedRuntime{}.evaluate(produced);
    check(std::get<std::string>(std::get<Value>(result.at("message"))) == "module still loaded",
          "a dynamically produced C++ block must retain its library after the host scope ends");
    try {
        (void)EmbeddedRuntime{}.load_codec(argv[1]);
    } catch (const std::invalid_argument&) {
        return 0;
    }
    throw std::runtime_error("a native library must not be accepted as a codec");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
