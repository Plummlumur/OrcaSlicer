#include "McpPrompts.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

namespace Slic3r { namespace GUI { namespace Mcp {

namespace {

using nlohmann::json;

const char* const kPrintSetup = "print_setup";

// The print setup workflow. It names the tools and settings keys it relies on, so a renamed key shows up in
// review; the model reads every setting's meaning and range from settings_get before it changes one.
const char* const kPrintSetupText =
    "Help me set up the current OrcaSlicer project for the best print. Reply in the language I write in, "
    "briefly, and explain each recommendation in one sentence.\n"
    "\n"
    "1. Look before you change anything: `app_state` (printer, process and filament presets, plates), "
    "`object_list {detail: true}` (size, parts, mesh errors), `filament_list`. If no model is loaded, ask me "
    "for a file and add it with `project_import`. Take a `window_screenshot {target: \"canvas\"}` when the shape "
    "matters for orientation or supports.\n"
    "2. Ask me what matters, if I haven't said: what the part is for (functional, mechanical load, visual, "
    "prototype), which surfaces must look good, and whether time or quality comes first. Keep it to one short "
    "question round.\n"
    "3. Read the current values with `settings_get` before proposing changes; read `settings_list` for a page "
    "when you need to find a key. Consider, in this order:\n"
    "   - Orientation: largest flat face down, fewest overhangs, layer lines across the load for strength, the "
    "visible surface facing up or sideways. `object_auto_orient` is a good start; `object_lay_on_face` or "
    "`object_transform {rotate}` for a deliberate choice. Repair mesh errors with `object_fix`.\n"
    "   - Layer height (`layer_height`, `initial_layer_print_height`): finer for curved or detailed surfaces, "
    "coarser for large functional parts; `object_set_variable_layer_height {action: \"adaptive\"}` for both.\n"
    "   - Walls and shells (`wall_loops`, `top_shell_layers`, `bottom_shell_layers`): more walls give more "
    "strength than more infill.\n"
    "   - Infill (`sparse_infill_density`, `sparse_infill_pattern`): about 10-15 % for visual parts, 20-40 % "
    "gyroid, cubic or grid for functional ones.\n"
    "   - Speed (`outer_wall_speed`, `inner_wall_speed`, `sparse_infill_speed`, `travel_speed`): slower outer "
    "walls for surface quality; stay within the filament's max volumetric speed.\n"
    "   - Surface (`top_surface_pattern`, `ironing_type`, `seam_position`, `fuzzy_skin`): ironing for flat top "
    "faces, a rear or aligned seam for visible parts.\n"
    "   - Supports (`enable_support`, `support_type`, `support_threshold_angle`, `support_on_build_plate_only`): "
    "only where overhangs need them, tree supports for organic shapes; `part_add {type: \"support_blocker\"}` "
    "or `\"support_enforcer\"` for local control.\n"
    "   - Adhesion (`brim_type`, `brim_width`): a brim for small footprints, tall parts or warping materials.\n"
    "   - Respect the filament (temperatures, cooling) and the printer's limits from the selected presets.\n"
    "4. Present the plan as a short table: setting, current value, proposed value, why. Wait for my OK.\n"
    "5. After I agree, apply it: object changes with the object tools, settings with `settings_set` (per object "
    "with `target: \"object\"` when only one object should differ). Then `plate_slice` and report "
    "`plate_slice_stats`: print time, filament use and anything the slice warns about. Offer one round of "
    "tuning, and save the result with `project_save` only when I ask.";

json print_setup_arguments()
{
    return json::array({
        {{"name", "goal"},
         {"description", "What matters most for this print, such as strength, speed, surface quality or saving filament"},
         {"required", false}},
        {{"name", "purpose"}, {"description", "What the part is for and how it is used"}, {"required", false}},
    });
}

} // namespace

json prompts_list()
{
    return json::array({{{"name", kPrintSetup},
                         {"title", "Set up my print"},
                         {"description", "Analyse the loaded model, printer and filament, and propose orientation, layer height, "
                                         "walls, infill, speed, surface and supports; apply them after you agree"},
                         {"arguments", print_setup_arguments()}}});
}

std::optional<json> prompt_get(const std::string& name, const json& arguments)
{
    if (name != kPrintSetup)
        return std::nullopt;
    std::string text = kPrintSetupText;
    auto        argument = [&arguments](const char* key) {
        return arguments.is_object() && arguments.contains(key) && arguments[key].is_string() ? arguments[key].get<std::string>() :
                                                                                                 std::string();
    };
    if (const std::string goal = argument("goal"); !goal.empty())
        text += "\n\nMy goal for this print: " + goal;
    if (const std::string purpose = argument("purpose"); !purpose.empty())
        text += "\n\nWhat the part is for: " + purpose;
    return json{{"description", "Set up the current project for the best print"},
                {"messages", json::array({{{"role", "user"}, {"content", {{"type", "text"}, {"text", text}}}}})}};
}

}}} // namespace Slic3r::GUI::Mcp
