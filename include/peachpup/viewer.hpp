// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <peachpup/embedded.hpp>
#include <peachpup/toolchain.hpp>
#include <iosfwd>
#include <map>

namespace peachpup::viewer {

// Owns a loopback server for a logical graph snapshot and optional native source editing.
class GraphViewer {
public:
    explicit GraphViewer(const runtime::Block& root, std::uint16_t port = 0);
    GraphViewer(const runtime::Block& root,
                std::map<std::string, runtime::NativeModule, std::less<>> modules,
                std::shared_ptr<runtime::NativeToolchain> tools, std::uint16_t port = 0);
    ~GraphViewer();
    GraphViewer(const GraphViewer&) = delete;
    GraphViewer& operator=(const GraphViewer&) = delete;

    [[nodiscard]] const std::string& url() const;
    void open_browser() const;
    // A command-line host can keep serving until the process is interrupted.
    void wait();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Report the URL before optionally launching the system browser.
void announce(const GraphViewer& viewer, bool open, std::ostream& output);

} // namespace peachpup::viewer
