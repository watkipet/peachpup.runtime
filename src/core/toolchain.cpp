// SPDX-License-Identifier: Apache-2.0
#include <peachpup/embedded.hpp>
#include <peachpup/toolchain.hpp>
#include "../platform/process.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>

namespace peachpup::runtime {
namespace {

namespace fs = std::filesystem;
using Fields = std::map<std::string, std::string>;
std::mutex workspace_mutex;

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

fs::path path_from(const std::string& value) {
    return fs::path(std::u8string(value.begin(), value.end()));
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open " + utf8(path));
    std::ostringstream contents;
    contents << input.rdbuf();
    if (input.bad() || contents.bad()) throw std::runtime_error("Cannot read " + utf8(path));
    return contents.str();
}

fs::path create_unique(const fs::path& parent) {
    std::random_device random;
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto path = parent / ("peachpup-" + std::to_string(random()) + "-" + std::to_string(random()));
        if (fs::create_directory(path)) {
            try {
                fs::permissions(path, fs::perms::owner_all, fs::perm_options::replace);
            } catch (...) {
                std::error_code ignored;
                fs::remove(path, ignored);
                throw;
            }
            return path;
        }
    }
    throw std::runtime_error("Cannot allocate a PeachPup workspace");
}

struct Directory {
    fs::path path;
    explicit Directory(fs::path directory) : path(std::move(directory)) {}
    ~Directory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void replace_file(const fs::path& path, const std::string& text) {
    Directory staging{create_unique(path.parent_path())};
    const auto temporary = staging.path / "source";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    if (!output) throw std::runtime_error("Cannot write " + utf8(path));
    fs::permissions(temporary, fs::status(path).permissions());
    fs::rename(temporary, path);
}

Fields parse(const std::string& manifest) {
    Fields fields;
    std::istringstream lines(manifest);
    for (std::string line; std::getline(lines, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.empty()) continue;
        const auto separator = line.find('=');
        if (separator == 0 || separator == std::string::npos || line.find('\0') != std::string::npos ||
            !fields.emplace(line.substr(0, separator), line.substr(separator + 1)).second) {
            throw std::runtime_error("Invalid native source manifest");
        }
    }
    return fields;
}

std::string field(const Fields& fields, const std::string& key, const std::string& fallback = {}) {
    const auto it = fields.find(key);
    return it == fields.end() || it->second.empty() ? fallback : it->second;
}

std::string required(const Fields& fields, const std::string& key) {
    auto result = field(fields, key);
    if (result.empty()) throw std::runtime_error("Native source manifest requires " + key);
    return result;
}

fs::path contained(const fs::path& root, const std::string& value) {
    auto relative = path_from(value);
    if (relative.has_root_path()) throw std::runtime_error("Expected a relative path for " + value);
    auto canonical_root = fs::canonical(root);
    auto result = fs::weakly_canonical(canonical_root / relative);
    const auto [prefix, suffix] = std::mismatch(canonical_root.begin(), canonical_root.end(),
                                                result.begin(), result.end());
    if (prefix != canonical_root.end()) throw std::runtime_error("Path leaves the workspace: " + value);
    return result;
}

fs::path checkout_parent() {
#ifdef _WIN32
    const auto* home = _wgetenv(L"LOCALAPPDATA");
#else
    const auto* home = std::getenv("HOME");
#endif
    if (!home || !*home) throw std::runtime_error("Cannot locate a persistent Git workspace");
    auto path = fs::path(home) / ".peachpup" / "source-checkouts";
    return path;
}

void run(const std::vector<std::string>& args, const fs::path& log, const char* operation) {
    const auto status = platform::run_process(args, log);
    if (!status) return;
    std::ifstream output(log, std::ios::binary);
    output.seekg(0, std::ios::end);
    const auto end = output.tellg();
    constexpr std::streamoff limit = 16384;
    if (end > limit) output.seekg(end - limit);
    else output.seekg(0);
    std::ostringstream details;
    details << output.rdbuf();
    throw std::runtime_error(std::string(operation) + " exited with status " + std::to_string(status) +
                             "\n" + details.str());
}

struct Workspace {
    fs::path root;
    bool git;
    std::string git_error;
};

class CMakeToolchain final : public NativeToolchain {
public:
    explicit CMakeToolchain(fs::path directory) : checkout_directory_(std::move(directory)) {}

    std::string location(const NativeModule& module) const override {
        const std::scoped_lock lock(workspace_mutex);
        const auto found = workspaces_.find(module.path());
        if (found == workspaces_.end()) return {};
        const auto& workspace = found->second;
        auto description = std::string(workspace.git ? "Git checkout " : "Local source root ") +
                           utf8(workspace.root);
        if (!workspace.git_error.empty()) description += "\nGit checkout failed. " + workspace.git_error;
        return description;
    }

    std::string read(const NativeModule& module, const NativeBinding& binding) override {
        const std::scoped_lock lock(workspace_mutex);
        const auto fields = parse(module.source_manifest());
        const auto source_name = required(fields, "source." + binding.key);
        const auto& workspace = resolve(module, fields, source_name);
        return read_file(contained(workspace.root, source_name));
    }

    std::string apply(const NativeModule& module, const NativeBinding& binding,
                      const std::string& expected, const std::string& edited) override {
        const std::scoped_lock lock(workspace_mutex);
        const auto fields = parse(module.source_manifest());
        const auto source_name = required(fields, "source." + binding.key);
        const auto& workspace = resolve(module, fields, source_name);
        const auto source = contained(workspace.root, source_name);
        const auto project = contained(workspace.root, field(fields, "project", "."));
        const auto target = required(fields, "target");
        const auto artifact = required(fields, "artifact");
        const auto config = field(fields, "config", "Release");
        if (target.starts_with('-')) throw std::runtime_error("Invalid CMake build target");
        if (read_file(source) != expected) throw std::runtime_error("Source changed since it was read");

        auto build = std::make_shared<Directory>(create_unique(fs::temp_directory_path()));
        const auto log = build->path / "toolchain.log";
        const auto tree = build->path / "build";
        const auto tracked_source = utf8(source.lexically_relative(fs::canonical(workspace.root)));
        if (workspace.git) {
            run({"git", "-C", utf8(workspace.root), "--literal-pathspecs", "ls-files",
                 "--error-unmatch", "--", tracked_source}, log, "Verifying tracked source");
        }
        auto configure = std::vector<std::string>{
            "cmake", "-S", utf8(project), "-B", utf8(tree), "-DCMAKE_BUILD_TYPE=" + config
        };
        if (const auto generator = field(fields, "generator"); !generator.empty()) {
            configure.insert(configure.end(), {"-G", generator});
        }
        for (const auto& [key, value] : fields) {
            if (key.starts_with("cmake.")) configure.push_back("-D" + key.substr(6) + "=" + value);
        }
        auto success = std::string("Rebuilt and reloaded. ");
        if (workspace.git) success += "Committed the edit in " + utf8(workspace.root);
        else success += "Updated local source " + utf8(source);
        if (!workspace.git_error.empty()) success += "\nGit checkout failed. " + workspace.git_error;

        replace_file(source, edited);
        try {
            run(configure, log, "CMake configure");
            run({"cmake", "--build", utf8(tree), "--config", config, "--target", target},
                log, "CMake build");
            auto library = contained(tree, artifact);
            if (!fs::is_regular_file(library)) {
                library = contained(tree, utf8(path_from(config) / path_from(artifact)));
            }
            if (!fs::is_regular_file(library)) throw std::runtime_error("Build did not produce " + artifact);

            module.reload(library, [&] {
                if (read_file(source) != edited) throw std::runtime_error("Source changed during the build");
                if (workspace.git) {
                    run({"git", "-C", utf8(workspace.root), "--literal-pathspecs", "-c",
                         "user.name=PeachPup Runtime", "-c", "user.email=runtime@peachpup.invalid",
                         "commit", "--only", "-m", "Edit native block source", "--", tracked_source},
                        log, "Creating local commit");
                }
            }, build);
        } catch (const std::exception& error) {
            try {
                if (read_file(source) == edited) replace_file(source, expected);
            } catch (const std::exception& rollback) {
                throw std::runtime_error(std::string(error.what()) + "\nSource rollback failed: " +
                                         rollback.what());
            }
            throw;
        }
        return success;
    }

private:
    const Workspace& resolve(const NativeModule& module, const Fields& fields, const std::string& source) {
        const auto path = module.path();
        const auto found = workspaces_.find(path);
        if (found != workspaces_.end()) return found->second;
        return workspaces_.emplace(path, locate(path, fields, source)).first->second;
    }

    Workspace locate(const fs::path& module_path, const Fields& fields, const std::string& source) {
        const auto git = field(fields, "git");
        const auto revision = field(fields, "revision");
        std::string git_error;
        if (!git.empty() || !revision.empty()) {
            try {
                if (git.empty() || (revision.size() != 40 && revision.size() != 64) ||
                    revision.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos) {
                    throw std::runtime_error("Native source manifest requires a Git URL and full revision");
                }
                const auto key = std::pair{git, revision};
                const auto found = checkouts_.find(key);
                if (found != checkouts_.end()) return {found->second, true, {}};
                if (checkout_directory_.empty()) checkout_directory_ = checkout_parent();
                fs::create_directories(checkout_directory_);
                Directory checkout{create_unique(checkout_directory_)};
                const auto root = checkout.path / "repo";
                const auto log = checkout.path / "git.log";
                run({"git", "clone", "--no-checkout", "--", git, utf8(root)}, log, "Git clone");
                run({"git", "-C", utf8(root), "checkout", "--detach", revision}, log, "Git checkout");
                if (!fs::is_regular_file(contained(root, source))) {
                    throw std::runtime_error("Git revision does not contain " + source);
                }
                fs::remove(log);
                checkouts_.emplace(key, root);
                checkout.path.clear();
                return {root, true, {}};
            } catch (const std::exception& error) {
                git_error = error.what();
            }
        }
        const auto relative = path_from(field(fields, "relative"));
        const auto absolute = path_from(field(fields, "absolute"));
        const auto relative_root = module_path.parent_path() / relative;
        if (!relative.empty() && !relative.has_root_path() && fs::is_directory(relative_root) &&
            fs::is_regular_file(contained(relative_root, source))) return {fs::canonical(relative_root), false, git_error};
        if (absolute.is_absolute() && fs::is_directory(absolute) &&
            fs::is_regular_file(contained(absolute, source))) return {fs::canonical(absolute), false, git_error};
        throw std::runtime_error("Cannot locate native source " + source +
                                 (git_error.empty() ? std::string{} : "\n" + git_error));
    }

    fs::path checkout_directory_;
    std::map<fs::path, Workspace> workspaces_;
    std::map<std::pair<std::string, std::string>, fs::path> checkouts_;
};

} // namespace

std::shared_ptr<NativeToolchain> cmake_toolchain(fs::path checkout_directory) {
    return std::make_shared<CMakeToolchain>(std::move(checkout_directory));
}

} // namespace peachpup::runtime
