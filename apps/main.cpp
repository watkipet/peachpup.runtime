// SPDX-License-Identifier: Apache-2.0
#include <peachpup/runtime.hpp>
#include <iostream>
int main() {
    std::cout << "PeachPup Runtime " << peachpup::runtime::version() << '\n';
    return 0;
}
