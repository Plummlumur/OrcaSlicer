#include "McpSetup.hpp"

#include "McpPaths.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <stdexcept>
#include <string>

namespace Slic3r { namespace GUI { namespace Mcp {

std::string agent_setup(Agent agent, Transport transport, const std::string& url, const std::string& token, const std::string& exe)
{
    using nlohmann::ordered_json;
    const bool        http   = transport == Transport::Http;
    const std::string bearer = "Bearer " + token;
    switch (agent) {
    case Agent::ClaudeDesktop:
        return ordered_json{{"mcpServers", {{"orcaslicer", {{"command", exe}, {"args", ordered_json::array({"--mcp-stdio"})}}}}}}.dump(2);
    case Agent::ClaudeCode:
        return http ? "claude mcp add --transport http --scope user orcaslicer " + url + " --header \"Authorization: " + bearer + "\"" :
                      "claude mcp add --scope user orcaslicer -- \"" + exe + "\" --mcp-stdio";
    case Agent::Codex: // a table for ~/.codex/config.toml: Codex's command line takes a token only from an environment variable
        return "[mcp_servers.orcaslicer]\n" +
               (http ? "url = \"" + url + "\"\nhttp_headers = { \"Authorization\" = \"" + bearer + "\" }\n" :
                       // A JSON string is also a TOML basic string, with the path's backslashes escaped.
                       "command = " + ordered_json(exe).dump() + "\nargs = [\"--mcp-stdio\"]\n");
    case Agent::OpenCode:
        return ordered_json{{"mcp", {{"orcaslicer", http ? ordered_json{{"type", "remote"}, {"url", url}, {"headers", {{"Authorization", bearer}}}} :
                                                           ordered_json{{"type", "local"}, {"command", ordered_json::array({exe, "--mcp-stdio"})}}}}}}
            .dump(2);
    case Agent::DeepSeekHarness: { // an insert row for ~/.dsh/cordis.patch.yml, which every profile applies
        std::string quoted_exe; // a single-quoted YAML scalar, which doubles its quotes and keeps backslashes
        for (const char c : exe)
            quoted_exe += c == '\'' ? std::string("''") : std::string(1, c);
        return "- insert:\n"
               "    - id: mcp-orcaslicer\n"
               "      name: '@deepseek-ai/dsh-mcp-client'\n"
               "      config:\n"
               "        serverName: orcaslicer\n" +
               (http ? "        transport: streamable-http\n"
                       "        url: '" + url + "'\n"
                       "        headers:\n"
                       "          Authorization: '" + bearer + "'\n" :
                       "        transport: stdio\n"
                       "        command: '" + quoted_exe + "'\n"
                       "        args: ['--mcp-stdio']\n");
    }
    case Agent::OtherApps: // the mcpServers shape most apps read
        return ordered_json{{"mcpServers", {{"orcaslicer", http ? ordered_json{{"type", "http"}, {"url", url}, {"headers", {{"Authorization", bearer}}}} :
                                                                  ordered_json{{"command", exe}, {"args", ordered_json::array({"--mcp-stdio"})}}}}}}
            .dump(2);
    }
    return {};
}

std::string claude_desktop_config(const std::string& existing, const std::string& exe)
{
    using nlohmann::ordered_json;
    // ordered_json keeps the person's keys in their order.
    ordered_json config = existing.find_first_not_of(" \t\r\n") == std::string::npos ? ordered_json::object() :
                                                                                         ordered_json::parse(existing, nullptr, false);
    if (!config.is_object())
        throw std::runtime_error("claude_desktop_config.json is not a JSON object");
    if (!config.contains("mcpServers") || !config["mcpServers"].is_object())
        config["mcpServers"] = ordered_json::object();
    config["mcpServers"]["orcaslicer"] = ordered_json{{"command", exe}, {"args", ordered_json::array({"--mcp-stdio"})}};
    return config.dump(2) + "\n";
}

std::string claude_desktop_config_path()
{
    boost::filesystem::path dir;
#ifdef _WIN32
    if (const wchar_t* appdata = _wgetenv(L"APPDATA"); appdata != nullptr && *appdata != 0)
        dir = boost::filesystem::path(appdata);
#else
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != 0) {
#ifdef __APPLE__
        dir = boost::filesystem::path(home) / "Library" / "Application Support";
#else
        const char* xdg = std::getenv("XDG_CONFIG_HOME");
        dir             = xdg != nullptr && *xdg != 0 ? boost::filesystem::path(xdg) : boost::filesystem::path(home) / ".config";
#endif
    }
#endif
    if (dir.empty())
        return {};
    return path_to_utf8(dir / "Claude" / "claude_desktop_config.json");
}

}}} // namespace Slic3r::GUI::Mcp
