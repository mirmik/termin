#include "termin_cli_arguments.hpp"
#include "termin_python_backend.hpp"

#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

    namespace fs = std::filesystem;

    constexpr const char* kDefaultProfilePath = "project_settings/build_profiles.json";

    struct ToolchainOption {
        const char* name;
        const char* metavar;
    };

    constexpr ToolchainOption kToolchainOptions[] = {
        {"--sdk-root", "<dir>"},
        {"--termin-root", "<dir>"},
        {"--android-sdk-root", "<dir>"},
        {"--android-home", "<dir>"},
        {"--android-ndk-root", "<dir>"},
        {"--java-home", "<dir>"},
        {"--shader-compiler", "<file>"},
        {"--fxc", "<file>"},
        {"--android-build-script", "<file>"},
        {"--quest-openxr-build-script", "<file>"},
        {"--gradle", "<file>"},
        {"--adb", "<file>"},
    };

    struct GlobalOptions {
        fs::path project_root;
        fs::path profiles_path;
        fs::path request_output;
        std::map<std::string, std::string> toolchain;
        bool dry_run = false;
        bool json = false;
    };

    struct ParsedArgs {
        std::string command;
        std::string profile_name;
        GlobalOptions options;
    };

    void print_help() {
        std::cout
            << "termin_builder - Termin project build profile utility\n"
            << "\n"
            << "Usage:\n"
            << "  termin_builder --help\n"
            << "  termin_builder profiles [--project <dir>] [--profiles <file>]\n"
            << "  termin_builder profile <name> [--project <dir>] [--profiles <file>]\n"
            << "  termin_builder capabilities <name> [--project <dir>] [--profiles <file>] [toolchain options] "
               "[--json]\n"
            << "  termin_builder build <name> [--project <dir>] [--profiles <file>] [toolchain options] [--dry-run]\n"
            << "\n"
            << "Build toolchain options:\n";
        for (const auto& option : kToolchainOptions) {
            std::cout << "  " << option.name << ' ' << option.metavar << '\n';
        }
        std::cout
            << "\n"
            << "Profile file:\n"
            << "  project_settings/build_profiles.json\n"
            << "\n"
            << "Schema v2 profile excerpt:\n"
            << "  {\n"
            << "    \"version\": 2,\n"
            << "    \"profiles\": {\n"
            << "      \"dev\": {\n"
            << "        \"target\": {\"kind\": \"desktop\", \"os\": \"linux\", \"arch\": \"x86_64\"},\n"
            << "        \"configuration\": \"dev\",\n"
            << "        \"content\": {\n"
            << "          \"entry_scene\": \"Scenes/Main.scene\",\n"
            << "          \"scenes\": [\"Scenes/Main.scene\"]\n"
            << "        },\n"
            << "        \"runtime\": {\"backends\": [\"vulkan\", \"opengl\"]}\n"
            << "      }\n"
            << "    }\n"
            << "  }\n";
    }

    void print_usage_error() {
        std::cerr << "Usage: termin_builder profiles|profile <name>|capabilities <name>|build <name> [options]\n"
                  << "Run 'termin_builder --help' for full help.\n";
    }

    ParsedArgs parse_args(int argc, char** argv) {
        ParsedArgs parsed;
        if (argc < 2) {
            throw std::runtime_error("missing command");
        }
        parsed.command = argv[1];
        if (parsed.command == "--help" || parsed.command == "-h" || parsed.command == "help") {
            parsed.command = "help";
            return parsed;
        }
        if (parsed.command != "profiles" && parsed.command != "profile" && parsed.command != "capabilities" &&
            parsed.command != "build" && parsed.command != "resolve") {
            throw std::runtime_error("unknown command: " + parsed.command);
        }
        termin_cli::ArgumentParser parser;
        parser.value("--project", parsed.options.project_root);
        parser.value("--profiles", parsed.options.profiles_path);
        if (parsed.command == "resolve") {
            parser.value("--request-output", parsed.options.request_output);
        }
        if (parsed.command == "build" || parsed.command == "capabilities") {
            for (const auto& option : kToolchainOptions) {
                parser.value(option.name, parsed.options.toolchain[option.name]);
            }
        }
        if (parsed.command == "build") {
            parser.flag("--dry-run", parsed.options.dry_run);
        } else if (parsed.command == "capabilities") {
            parser.flag("--json", parsed.options.json);
        }

        const auto args = parser.parse(argc, argv, 2);
        if (args.help) {
            parsed.command = "help";
            return parsed;
        }
        const std::size_t profile_count = parsed.command == "profiles" ? 0 : 1;
        if (args.operands.size() > profile_count) {
            throw std::runtime_error("unexpected positional argument: " + args.operands[profile_count]);
        }
        if (profile_count == 1) {
            if (args.operands.empty() || args.operands.front().empty()) {
                throw std::runtime_error("missing profile name");
            }
            parsed.profile_name = args.operands.front();
        }
        if (parsed.command == "resolve" && parsed.options.request_output.empty()) {
            throw std::runtime_error("resolve requires --request-output");
        }
        return parsed;
    }

    bool has_termin_project_file(const fs::path& dir) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
            return false;
        }
        for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec)) {
            if (ec) {
                return false;
            }
            if (entry.is_regular_file(ec) && entry.path().extension() == ".terminproj") {
                return true;
            }
        }
        return false;
    }

    fs::path find_project_root(const fs::path& requested) {
        fs::path start = requested.empty() ? fs::current_path() : requested;
        start = fs::absolute(start);
        std::error_code ec;
        start = fs::weakly_canonical(start, ec);
        if (ec) {
            start = fs::absolute(requested.empty() ? fs::current_path() : requested);
        }
        if (fs::is_regular_file(start, ec)) {
            start = start.parent_path();
        }

        for (fs::path dir = start; !dir.empty(); dir = dir.parent_path()) {
            if (has_termin_project_file(dir)) {
                return dir;
            }
            if (dir == dir.root_path()) {
                break;
            }
        }
        throw std::runtime_error("could not find a .terminproj file from: " + start.string());
    }

    fs::path resolve_profiles_path(const GlobalOptions& options, const fs::path& project_root) {
        if (options.profiles_path.empty()) {
            return project_root / kDefaultProfilePath;
        }
        fs::path path = options.profiles_path;
        if (!path.is_absolute()) {
            path = fs::current_path() / path;
        }
        return fs::absolute(path);
    }

    std::vector<std::string>
    profile_backend_command(const ParsedArgs& args, const fs::path& project_root, const fs::path& profiles_path) {
        std::vector<std::string> command =
            termin_cli::python_backend::python_module_command("termin.project_build.profile_build");
        command.push_back(args.command);
        command.insert(command.end(),
                       {
                           "--project-root",
                           project_root.string(),
                           "--profiles-path",
                           profiles_path.string(),
                       });
        if (!args.profile_name.empty()) {
            command.push_back("--profile=" + args.profile_name);
        }
        if (args.command == "build" && args.options.dry_run) {
            command.push_back("--dry-run");
        }
        for (const auto& [name, value] : args.options.toolchain) {
            if (!value.empty()) {
                command.push_back(name + "=" + value);
            }
        }
        if (args.command == "capabilities" && args.options.json) {
            command.push_back("--json");
        }
        if (args.command == "resolve") {
            command.insert(command.end(),
                           {
                               "--request-output",
                               fs::absolute(args.options.request_output).string(),
                           });
        }
        return command;
    }

    int run_profile_backend(const ParsedArgs& args) {
        const fs::path project_root = find_project_root(args.options.project_root);
        const fs::path profiles_path = resolve_profiles_path(args.options, project_root);
        termin_cli::python_backend::configure_environment();
        const std::vector<std::string> command = profile_backend_command(args, project_root, profiles_path);
        return termin_cli::python_backend::run_process(command, "build profile backend");
    }

} // namespace

int main(int argc, char** argv) {
    try {
        const ParsedArgs args = parse_args(argc, argv);
        if (args.command == "help") {
            print_help();
            return 0;
        }
        return run_profile_backend(args);
    } catch (const std::exception& exc) {
        std::cerr << "termin_builder: " << exc.what() << "\n";
        print_usage_error();
        return 2;
    }
}
