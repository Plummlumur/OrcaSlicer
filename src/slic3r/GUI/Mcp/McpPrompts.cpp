#include "McpPrompts.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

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
    "with `target: \"object\"` when only one object should differ), each with a `reason`. Then `plate_slice` and report "
    "`plate_slice_stats`: print time, filament use and anything the slice warns about. Offer one round of "
    "tuning, and save the result with `project_save` only when I ask.";

// Shared by the prompts that change settings: how a change is proposed, made and kept, so that each can be taken back.
const char* const kChangeRules =
    "\n\nWhen you change settings: show a table (setting, current value, proposed value, why) and wait for my OK. Then apply "
    "each with `settings_set` and a `reason` of one sentence; the settings history keeps it and `settings_revert` takes it "
    "back. Change few settings at a time, so the next print shows what helped. Changes stay unsaved until `preset_save`: "
    "ask me before saving, and save a system preset under a new name.";

// Diagnosing a failed print from a photo. The model sees the photo in the client; the table maps what it sees to the
// settings that change it, so its proposal names real keys.
const char* const kDiagnosePrintText =
    "I'll show you a photo of a print that went wrong. Find out why and fix the profile with me. Reply in the language I "
    "write in, briefly.\n"
    "\n"
    "1. Look at the photo closely and name each defect you see and where: stringing, warping or lifted corners, poor "
    "first-layer adhesion, elephant foot, layer shift, under-extrusion (gaps, thin walls), over-extrusion (blobs, rough "
    "top), zits or a visible seam, ringing/ghosting, sagging overhangs or bridges, pillowing on top surfaces, layer "
    "separation, z-banding, spaghetti. Say how sure you are. If the photo doesn't show it well, ask for a close-up with "
    "light from the side, or another angle.\n"
    "2. Read the context before you judge: `app_state` (printer, filament, process), `settings_get` of the keys the defect "
    "points to (type process, filament or printer), and `settings_history` for recent changes, which may be the cause. "
    "Ask me what material and how old the spool is when it matters.\n"
    "3. Name the likely causes, most likely first, and tell me what isn't a setting (wet filament, a dirty plate, loose "
    "belts, a clogged nozzle, a draught). Typical fixes, as a start (check each key with `settings_get`; `settings_list "
    "{query}` finds one by name):\n"
    "   - Stringing: `nozzle_temperature` −5 to −10 °C; `filament_retraction_length` +0.2 to 0.5 mm (direct drive) and "
    "`filament_retraction_speed`; higher `travel_speed`; dry the filament (PETG, TPU and nylon above all).\n"
    "   - Warping, lifted corners, poor adhesion: the plate's bed temperature (`hot_plate_temp`, `textured_plate_temp`, "
    "`cool_plate_temp`, `eng_plate_temp`, by the plate type); `brim_type` and `brim_width` 5-8 mm; "
    "`close_fan_the_first_x_layers`; slower `initial_layer_speed`; a closed enclosure for ABS/ASA; clean the plate.\n"
    "   - Elephant foot: `elefant_foot_compensation` 0.1-0.2 mm; a lower bed temperature.\n"
    "   - Layer shift: mostly mechanical (belts, a part curling up into the nozzle); lower `default_acceleration` and "
    "speeds, `z_hop` against collisions.\n"
    "   - Under-extrusion: `filament_flow_ratio` +2-5 %; `nozzle_temperature` +5-10 °C; a lower "
    "`filament_max_volumetric_speed`; check for a clog or wet filament.\n"
    "   - Over-extrusion, rough top surfaces: `filament_flow_ratio` −2-5 %; a flow ratio calibration "
    "(`calibrate_filament`).\n"
    "   - Ringing/ghosting: lower `outer_wall_acceleration` and `outer_wall_speed`; input shaping calibration.\n"
    "   - Zits and seams: `seam_position` (aligned or back), `seam_gap`, `wipe_on_loops`; pressure advance "
    "(`pressure_advance`, `enable_pressure_advance`) calibrated.\n"
    "   - Sagging overhangs and bridges: more cooling (`overhang_fan_speed`, `fan_max_speed`), `enable_overhang_speed`, "
    "lower `bridge_flow` and `bridge_speed`; supports (`enable_support`, `support_threshold_angle`).\n"
    "   - Pillowing: more `top_shell_layers`, a higher `sparse_infill_density`, more cooling.\n"
    "   - Layer separation, weak parts: `nozzle_temperature` +5-10 °C, less cooling (`fan_max_speed`), slower walls.\n"
    "4. Propose the fewest changes that address the most likely cause, and say what the next print should show if the "
    "diagnosis is right. When a calibration would settle it, offer the calibration prompt instead of guessing.";

// The analysis before slicing: object_analyze's numbers, read with what the part is for.
const char* const kAnalyzeModelText =
    "Analyse the model in the current project before we slice it, and recommend how to print it for what it is for. Reply "
    "in the language I write in, briefly, with numbers.\n"
    "\n"
    "1. `app_state`, `object_list {detail: true}` (mesh errors: repair with `object_fix` first), then `object_analyze`. "
    "A `window_screenshot {target: \"canvas\"}` helps to tell a cosmetic face from a functional one.\n"
    "2. Ask what the part is for, if I haven't said: visual, functional, mechanical load (which direction), heat, outdoor, "
    "watertight; and which faces must look good.\n"
    "3. Judge, explaining each point in a sentence:\n"
    "   - Orientation: compare `orientations`. Fewer overhangs and more bed contact are better, but the load decides first: "
    "layers are weakest when pulled apart, so lay them across the load. Keep visible faces off the bed and away from "
    "supports. Name the `normal` you recommend.\n"
    "   - Supports: overhangs off the bed (`overhang_mm2` less `bridge_mm2`; `overhangs` says where) larger than about 1 cm² need them. Tree supports "
    "for organic shapes and few contact points, normal ones for flat ceilings; only on the build plate when the overhangs "
    "are over the plate. A short bridge (under about 10 mm) prints without.\n"
    "   - Thin features: `too_thin` heights may not print at all (enable `detect_thin_wall`, a smaller nozzle, or thicken "
    "the model); `weak_walls` print as single lines, fragile under load.\n"
    "   - Walls and infill by purpose: visual 2-3 walls, 10-15 % infill; functional 3-4 walls, 20-40 % gyroid or cubic; "
    "high load 4-6 walls, 40-60 %; more walls add more strength than more infill.\n"
    "   - Adhesion: small bed contact against a tall part, or a warping material, needs a brim.\n"
    "4. Present the plan: orientation, supports, walls, infill, layer height, adhesion, with the current and proposed "
    "values. After my OK, turn the object with `object_lay_on_face {object, normal, frame: \"world\"}`, set the settings, "
    "`plate_slice` and report `plate_slice_stats`, and compare with the analysis.";

// The calibration assistant: Orca's calibration tests in a sound order, each judged from photos and kept in the
// calibration log, so the session survives the conversation and the earlier prints can be shown again.
const char* const kCalibrateFilamentText =
    "Guide me through calibrating a filament on my printer with OrcaSlicer's calibration tests, judge each print from my "
    "photos, and save a clean filament profile at the end. Reply in the language I write in, one step at a time.\n"
    "\n"
    "1. Start: `app_state` for the printer and filament presets; `calibration_history` for an open session of this "
    "filament, which we continue (`calibration_history {session, photos: true}` shows its steps and photos). Else ask "
    "which filament (brand, type, colour) and start one with `calibration_record {filament, printer, nozzle}`.\n"
    "2. The order, skipping what I don't need: temperature (`temperature` tower), flow ratio (`flow_ratio`, method yolo or "
    "pass1 then pass2), pressure advance (`pressure_advance`: line or pattern for direct drive), retraction "
    "(`retraction`), max volumetric speed (`max_volumetric`). For each test: say what it measures and what to look for, "
    "generate it with `calibration_generate_test` (it replaces the project; ask me about unsaved changes first), "
    "`plate_slice`, and let me print it.\n"
    "3. Judging: ask me for photos of the print, sharp, close, with light from the side; for flow and pressure advance a "
    "photo of the top surface, for a tower one of each side. Name the block, line or section you judge best and why, "
    "using the test's printed labels and `params` to read off the value; when two are close, say so and ask what I see "
    "by touch or under light. Then `calibration_record {session, test, params, observation, result, photos}`; photos are "
    "copied in only from absolute paths I give you, so ask me for the file path if I want them kept. Compare with the "
    "earlier steps' photos (`calibration_history {session, photos: true}`) when a result looks off.\n"
    "4. After each result: set it in the filament preset with `settings_set {type: \"filament\", values, reason}` (the "
    "test's `result_keys` name the key) before the next test, since the next one builds on it.\n"
    "5. At the end: show all results as a table, save the filament preset under a clear name with `preset_save` after my "
    "OK, and close the session with `calibration_record {session, status: \"done\", final_result, saved_preset}`.\n"
    "\n"
    "Printer notes: on a Bambu Lab printer (such as the A1 mini) the print dialog's Flow Dynamics Calibration measures "
    "pressure advance itself; when we calibrate it by hand, turn that off for our prints and keep the value in the "
    "filament preset (`enable_pressure_advance`, `pressure_advance`). On a Klipper printer (such as the Elegoo Centauri "
    "Carbon 2) the filament preset's pressure advance is sent to the firmware at the print's start. On a printer with a "
    "multi-material unit, print the tests with the slot the filament is loaded in (`filament_slot`).";

struct Prompt
{
    const char* name;
    const char* title;
    const char* description;
    const char* text;
    // The prompt's optional arguments: name, description, and the line that adds the person's value to the text.
    struct Argument
    {
        const char* name;
        const char* description;
        const char* line;
    };
    std::vector<Argument> arguments;
};

const std::vector<Prompt>& prompts()
{
    static const std::vector<Prompt> all{
        {kPrintSetup,
         "Set up my print",
         "Analyse the loaded model, printer and filament, and propose orientation, layer height, walls, infill, speed, "
         "surface and supports; apply them after you agree",
         kPrintSetupText,
         {{"goal", "What matters most for this print, such as strength, speed, surface quality or saving filament",
           "My goal for this print: "},
          {"purpose", "What the part is for and how it is used", "What the part is for: "}}},
        {"diagnose_print",
         "Diagnose a failed print",
         "Attach a photo of a failed print: name the defects, their likely causes and the profile changes that fix them; "
         "apply them after you agree",
         kDiagnosePrintText,
         {{"problem", "What went wrong, in your words", "What I noticed: "},
          {"material", "The filament, such as PLA, PETG or ABS", "The material: "}}},
        {"analyze_model",
         "Analyse my model before slicing",
         "Measure the model's overhangs, bridges, thin walls and bed contact, and recommend orientation, supports, walls and "
         "infill for what the part is for",
         kAnalyzeModelText,
         {{"purpose", "What the part is for and how it is loaded", "What the part is for: "}}},
        {"calibrate_filament",
         "Calibrate a filament",
         "Step by step through temperature, flow, pressure advance, retraction and max speed, judging each print from your "
         "photos and keeping the history; ends with a saved filament profile",
         kCalibrateFilamentText,
         {{"filament", "The filament to calibrate: brand, type and colour", "The filament: "}}},
    };
    return all;
}

} // namespace

json prompts_list()
{
    json out = json::array();
    for (const Prompt& p : prompts()) {
        json arguments = json::array();
        for (const Prompt::Argument& a : p.arguments)
            arguments.push_back({{"name", a.name}, {"description", a.description}, {"required", false}});
        out.push_back({{"name", p.name}, {"title", p.title}, {"description", p.description}, {"arguments", std::move(arguments)}});
    }
    return out;
}

std::optional<json> prompt_get(const std::string& name, const json& arguments)
{
    const auto& all = prompts();
    const auto  it  = std::find_if(all.begin(), all.end(), [&name](const Prompt& p) { return name == p.name; });
    if (it == all.end())
        return std::nullopt;
    std::string text = it->text;
    // The prompts that change settings carry the rules for changing them; print_setup words its own step.
    if (name != kPrintSetup)
        text += kChangeRules;
    for (const Prompt::Argument& a : it->arguments)
        if (arguments.is_object() && arguments.contains(a.name) && arguments[a.name].is_string() &&
            !arguments[a.name].get<std::string>().empty())
            text += std::string("\n\n") + a.line + arguments[a.name].get<std::string>();
    return json{{"description", it->description},
                {"messages", json::array({{{"role", "user"}, {"content", {{"type", "text"}, {"text", text}}}}})}};
}

}}} // namespace Slic3r::GUI::Mcp
