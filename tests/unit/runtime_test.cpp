// SPDX-License-Identifier: Apache-2.0
#include <peachpup/runtime.hpp>
int main() {
    return peachpup::runtime::version() == "0.1.0" ? 0 : 1;
}
