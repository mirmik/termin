#pragma once

#include <process.h>
#include <string>
#include <string_view>
#include <vector>

namespace termin_cli {

    // _spawnv and _spawnvp join argv with spaces. Encode each argument for
    // the child's CRT, which treats backslashes specially only before a quote.
    inline std::string quote_windows_argument(std::string_view arg) {
        if (!arg.empty() && arg.find_first_of(" \t\"") == std::string_view::npos)
            return std::string(arg);

        std::string result = "\"";
        std::size_t backslashes = 0;
        for (char ch : arg) {
            if (ch == '\\') {
                ++backslashes;
                continue;
            }
            result.append(ch == '"' ? 2 * backslashes + 1 : backslashes, '\\');
            result.push_back(ch);
            backslashes = 0;
        }
        result.append(2 * backslashes, '\\');
        result.push_back('"');
        return result;
    }

    inline int spawn_wait(const std::vector<std::string>& command, decltype(&_spawnv) spawn) {
        std::vector<std::string> quoted;
        quoted.reserve(command.size());
        for (const auto& arg : command)
            quoted.push_back(quote_windows_argument(arg));

        std::vector<const char*> argv;
        argv.reserve(quoted.size() + 1);
        for (const auto& arg : quoted)
            argv.push_back(arg.c_str());
        argv.push_back(nullptr);
        return static_cast<int>(spawn(_P_WAIT, command.front().c_str(), argv.data()));
    }

} // namespace termin_cli
