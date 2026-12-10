#pragma once

#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace termin_cli {

struct ParsedArguments {
    bool help = false;
    std::vector<std::string> operands;
};

class ArgumentParser {
public:
    using Flag = std::function<void()>;
    using Value = std::function<void(const std::string&)>;

    void on_flag(std::string name, Flag action) {
        add(std::move(name), std::move(action));
    }

    void on_value(std::string name, Value action) {
        add(std::move(name), std::move(action));
    }

    void flag(std::string name, bool& destination) {
        on_flag(std::move(name), [&destination] { destination = true; });
    }

    template <class T>
    void value(std::string name, T& destination) {
        on_value(std::move(name), [&destination](const std::string& value) { destination = value; });
    }

    // Wrappers can forward everything after "--" to a child process.
    // Other commands receive those arguments as ordinary operands.
    ParsedArguments parse(int argc, char** argv, int first,
                          std::vector<std::string>* forwarded = nullptr) const {
        ParsedArguments result;
        for (int i = first; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--") {
                auto& rest = forwarded ? *forwarded : result.operands;
                rest.insert(rest.end(), argv + i + 1, argv + argc);
                break;
            }
            if (arg == "--help" || arg == "-h") {
                result.help = true;
                break;
            }
            if (arg.size() < 2 || arg.front() != '-') {
                result.operands.push_back(arg);
                continue;
            }
            if (arg[1] == '-') {
                const auto equals = arg.find('=');
                const std::string name = arg.substr(0, equals);
                const auto& action = lookup(name);
                if (const auto* flag = std::get_if<Flag>(&action)) {
                    if (equals != std::string::npos) {
                        throw std::runtime_error("option does not take a value: " + name);
                    }
                    (*flag)();
                } else {
                    std::get<Value>(action)(equals == std::string::npos
                        ? next_value(argc, argv, i, name) : arg.substr(equals + 1));
                }
                continue;
            }

            // In a short option group, the first option taking a value
            // consumes the rest of the token, or the next argument.
            for (std::size_t j = 1; j < arg.size(); ++j) {
                const std::string name = std::string("-") + arg[j];
                if (name == "-h") {
                    result.help = true;
                    return result;
                }
                const auto& action = lookup(name);
                if (const auto* flag = std::get_if<Flag>(&action)) {
                    (*flag)();
                } else {
                    std::get<Value>(action)(j + 1 < arg.size()
                        ? arg.substr(j + 1) : next_value(argc, argv, i, name));
                    break;
                }
            }
        }
        return result;
    }

private:
    using Action = std::variant<Flag, Value>;
    std::map<std::string, Action> options_;

    void add(std::string name, Action action) {
        const auto [it, inserted] = options_.emplace(std::move(name), std::move(action));
        if (!inserted) {
            throw std::logic_error("duplicate option: " + it->first);
        }
    }

    const Action& lookup(const std::string& name) const {
        const auto it = options_.find(name);
        if (it == options_.end()) {
            throw std::runtime_error("unknown option: " + name);
        }
        return it->second;
    }

    static std::string next_value(int argc, char** argv, int& i, const std::string& name) {
        if (i + 1 >= argc) {
            throw std::runtime_error("missing value for " + name);
        }
        return argv[++i];
    }
};

} // namespace termin_cli
