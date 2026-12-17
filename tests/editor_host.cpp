// SPDX-License-Identifier: Apache-2.0
#include <peachpup/viewer.hpp>
#include <iostream>

int main(int, char** argv) {
    using namespace peachpup::runtime;
    EmbeddedRuntime runtime;
    auto module = runtime.load_native(argv[1]);
    auto block = module.create({"fixture.echo"});
    peachpup::viewer::GraphViewer viewer(*block, {{"fixture.echo", module}}, cmake_toolchain(argv[2]));
    std::cout << viewer.url() << std::endl;
    for (std::string input; std::getline(std::cin, input);) {
        auto result = runtime.evaluate(block, {{"source", Value{input}}});
        std::cout << std::get<std::string>(std::get<Value>(result.at("result"))) << std::endl;
    }
}
