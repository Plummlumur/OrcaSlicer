#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

namespace Slic3r { namespace GUI { namespace Mcp {

// The server's MCP prompts: guided workflows a person picks in their client (Claude Desktop lists them under
// the server's name). A prompt only words a task for the model; the tools do the work, so a prompt adds no
// behaviour of its own.

// prompts/list's `prompts`.
nlohmann::json prompts_list();

// prompts/get's result for the prompt `name` with the person's `arguments` (an object of strings, any missing),
// or nothing for a name the server has no prompt of.
std::optional<nlohmann::json> prompt_get(const std::string& name, const nlohmann::json& arguments);

}}} // namespace Slic3r::GUI::Mcp
