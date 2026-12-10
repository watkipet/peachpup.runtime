// SPDX-License-Identifier: Apache-2.0
#include <peachpup/persistence.hpp>

#include <fstream>
#include <iterator>
#include <random>

namespace peachpup::runtime {
namespace {
namespace fs = std::filesystem;

Value convert(BlockPtr codec, const char* input, const char* output, Value value) {
    const auto signals = detail::Runner(std::move(codec)).read({{input, std::move(value)}}, {output});
    const auto& result = signals.at(output);
    if (const auto* failure = std::get_if<Failure>(&result)) {
        throw std::runtime_error(failure->block + ": " + failure->message);
    }
    return std::get<Value>(result);
}

class TemporaryDirectory {
public:
    explicit TemporaryDirectory(const fs::path& parent) {
        std::random_device random;
        for (int attempt = 0; attempt < 10; ++attempt) {
            auto candidate = parent / (".peachpup-stage-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("could not reserve a graph staging directory");
    }

    ~TemporaryDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }

    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    fs::path path;
};

} // namespace

void save_graph(const fs::path& path, GraphDescriptionPtr description, const GraphCodec& codec) {
    const auto document = std::get<std::string>(
        convert(codec.encode, "description", "document", std::move(description)));
    TemporaryDirectory staging(path.parent_path());
    const auto temporary = staging.path / "graph";
    std::ofstream out(temporary, std::ios::binary);
    out << document;
    out.close();
    if (!out) {
        throw std::runtime_error("could not write the graph document");
    }
    fs::rename(temporary, path);
}

GraphDescriptionPtr load_graph(const fs::path& path, const GraphCodec& codec) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("could not open the graph document");
    }
    std::string document{std::istreambuf_iterator<char>(in), {}};
    if (in.bad()) {
        throw std::runtime_error("could not read the graph document");
    }
    return std::get<GraphDescriptionPtr>(
        convert(codec.decode, "document", "description", std::move(document)));
}

} // namespace peachpup::runtime
