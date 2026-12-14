// WHALE's assistant commands, the data behind its MCP prompts (McpPrompts.cpp): object_analyze reads a model's
// printability before slicing; calibration_record and calibration_history keep a calibration's steps, the assistant's
// judgement of each print and its photos across conversations; settings_history and settings_revert show and take
// back the setting changes agents made (settings_set records them). Photos are judged by the model in the client;
// these commands only keep them.
#include "slic3r/GUI/Mcp/AssistantStore.hpp"
#include "slic3r/GUI/Mcp/McpPaths.hpp"
#include "slic3r/GUI/Mcp/McpTargets.hpp"
#include "slic3r/GUI/Mcp/McpTools.hpp"
#include "slic3r/GUI/CommandCatalog.hpp"
#include "slic3r/GUI/CommandTypes.hpp"
#include "slic3r/GUI/GUI.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/PrintabilityAnalysis.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <boost/filesystem/fstream.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <nlohmann/json.hpp>
#include <wx/base64.h>
#include <wx/image.h>
#include <wx/log.h>
#include <wx/string.h>

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r { namespace GUI { namespace Mcp {

namespace fs = boost::filesystem;
using nlohmann::json;

namespace {

// ---- object_analyze ----

json band_list(const std::vector<HeightBand>& bands)
{
    // The five largest are enough to say where; the rest are the same kind of place.
    json out = json::array();
    for (std::size_t i = 0; i < bands.size() && i < 5; ++i)
        out.push_back({{"from_z", rounded(bands[i].min_z, 100)}, {"to_z", rounded(bands[i].max_z, 100)}, {"area_mm2", rounded(bands[i].area, 10)}});
    return out;
}

json analysis_reply(const PrintabilityReport& r, const std::vector<OrientationCandidate>& orientations)
{
    json turns = json::array();
    for (const OrientationCandidate& c : orientations)
        turns.push_back({{"lay_down", c.name},
                         {"normal", {c.down.x(), c.down.y(), c.down.z()}},
                         {"height", rounded(c.height, 100)},
                         {"bed_contact_mm2", rounded(c.bed_contact_area, 10)},
                         {"overhang_mm2", rounded(c.overhang_area, 10)},
                         {"bridge_mm2", rounded(c.bridge_area, 10)}});
    return {{"size", {rounded(r.size.x(), 100), rounded(r.size.y(), 100), rounded(r.size.z(), 100)}},
            {"volume_cm3", rounded(r.volume / 1000., 100)},
            {"surface_mm2", rounded(r.surface_area, 10)},
            {"bed_contact_mm2", rounded(r.bed_contact_area, 10)},
            {"overhang_mm2", rounded(r.overhang_area, 10)},
            {"bridge_mm2", rounded(r.bridge_area, 10)},
            {"overhangs", band_list(r.overhangs)},
            {"too_thin", band_list(r.too_thin)},
            {"weak_walls", band_list(r.weak)},
            {"orientations", std::move(turns)}};
}

struct AnalysisInput
{
    int                  index = 0;
    std::string          name;
    indexed_triangle_set its;
};

ToolResult analyze_objects(const json& args, ToolContext& ctx)
{
    std::vector<AnalysisInput> inputs;
    PrintabilityParams         params;
    // What the analysis needs is copied on the UI thread; the geometry runs on the call's thread.
    ctx.run_ui([&]() -> json {
        Plater&      plater = ui_plater();
        const Model& model  = plater.model();
        std::vector<int> objects;
        if (names_targets(args)) {
            const Ops::Outcome<Targets> named = resolve_targets(model, nullptr, args, kObjects, false);
            if (!named)
                throw refused(named.refusal());
            objects = named.value().objects;
        } else
            for (int i = 0; i < int(model.objects.size()); ++i)
                objects.push_back(i);
        if (objects.empty())
            throw ToolFailure("The project has no objects; add a model with project_import");
        for (int oi : objects) {
            const ModelObject& object = *model.objects[std::size_t(oi)];
            if (object.instances.empty())
                continue;
            // The model parts as the first instance stands on the bed; modifiers and negative parts print nothing.
            TriangleMesh mesh = object.raw_mesh();
            object.instances.front()->transform_mesh(&mesh);
            inputs.push_back({oi, object.name, std::move(mesh.its)});
        }
        const PresetBundle& bundle   = *wxGetApp().preset_bundle;
        const auto*         nozzles  = bundle.printers.get_edited_preset().config.option<ConfigOptionFloats>("nozzle_diameter");
        const double        nozzle   = nozzles != nullptr && !nozzles->values.empty() ? nozzles->values.front() : 0.4;
        const auto*         support  = bundle.prints.get_edited_preset().config.option<ConfigOptionInt>("support_threshold_angle");
        params.min_width             = arg_double(args, "line_width", nozzle * 1.05);
        params.weak_width            = 2. * params.min_width;
        params.overhang_angle        = arg_double(args, "overhang_angle", support != nullptr && support->value > 0 ? support->value : 45.);
        return json();
    });

    json objects = json::array();
    for (const AnalysisInput& in : inputs) {
        if (ctx.cancelled())
            throw ToolFailure("Cancelled");
        json reply = analysis_reply(analyze_printability(in.its, params), compare_orientations(in.its, params));
        reply.update({{"index", in.index}, {"name", in.name}});
        objects.push_back(std::move(reply));
    }
    return ToolResult::ok({{"objects", std::move(objects)},
                           {"used", {{"overhang_angle", params.overhang_angle}, {"line_width", rounded(params.min_width, 1000)}}}});
}

// ---- calibration_record and calibration_history ----

// The longest edge a kept photo has: enough to judge a calibration print, small enough to show again in a reply.
constexpr int kPhotoEdge = 1600;
// The most photos one calibration_history reply shows, the newest.
constexpr std::size_t kMaxPhotos = 8;

// Copies the photo at `source` into `dir` as `name` (a JPEG), scaled down to kPhotoEdge. UI thread: wxImage.
void keep_photo(const std::string& source, const fs::path& dir, const std::string& name)
{
    const fs::path from = path_from_utf8(source);
    if (!from.is_absolute() || !fs::is_regular_file(from))
        throw ToolFailure("No photo at \"" + source + "\"; give the absolute path of an image file");
    wxImage image;
    {
        wxLogNull quiet; // a format wx cannot read is reported below, not in a message box
        if (!image.LoadFile(from_u8(source), wxBITMAP_TYPE_ANY) || !image.IsOk())
            throw ToolFailure("Could not read the photo \"" + source + "\". JPEG and PNG are read; save a HEIC photo as JPEG first");
    }
    const int edge = std::max(image.GetWidth(), image.GetHeight());
    if (edge > kPhotoEdge)
        image.Rescale(image.GetWidth() * kPhotoEdge / edge, image.GetHeight() * kPhotoEdge / edge, wxIMAGE_QUALITY_HIGH);
    image.SetOption(wxIMAGE_OPTION_QUALITY, 85);
    fs::create_directories(dir);
    if (!image.SaveFile(from_u8((dir / name).string()), wxBITMAP_TYPE_JPEG))
        throw ToolFailure("Could not save the photo in " + dir.string());
}

ToolResult record_calibration(const json& args, ToolContext& ctx)
{
    CalibrationLog& log = calibration_log();
    std::string     id  = arg_string(args, "session");
    json            session;
    try {
        if (id.empty()) {
            if (!args.contains("filament"))
                throw ToolFailure("A new session needs filament: the filament preset it calibrates");
            json info = json::object();
            for (const char* key : {"filament", "printer", "nozzle", "notes"})
                if (args.contains(key))
                    info[key] = args[key];
            session = log.start(std::move(info));
            id      = session["id"].get<std::string>();
        } else if (!log.get(id))
            throw ToolFailure("No calibration session \"" + id + "\"; calibration_history lists them");

        json reply{{"session", id}};
        if (args.contains("test") || args.contains("observation") || args.contains("photos")) {
            json step = json::object();
            for (const char* key : {"test", "params", "observation", "result"})
                if (args.contains(key))
                    step[key] = args[key];
            // The photos are copied in before the step is written, so a photo that cannot be read leaves no step.
            const std::size_t index  = log.get(id)->at("steps").size() + 1;
            json              photos = json::array();
            const json        given  = args.value("photos", json::array());
            ctx.run_ui([&]() -> json {
                for (std::size_t i = 0; i < given.size(); ++i) {
                    const std::string name = "step-" + std::to_string(index) + "-" + std::to_string(i + 1) + ".jpg";
                    keep_photo(given[i].get<std::string>(), log.session_dir(id), name);
                    photos.push_back(name);
                }
                return json();
            });
            step["photos"] = std::move(photos);
            reply["step"]  = log.add_step(id, std::move(step));
        }
        json fields = json::object();
        for (const char* key : {"status", "final_result", "saved_preset"})
            if (args.contains(key))
                fields[key] = args[key];
        if (!fields.empty())
            log.update(id, fields);
        if (!reply.contains("step") && fields.empty() && session.is_null())
            throw ToolFailure("Nothing to record: give a step (test, observation, photos) or the session's status or result");
        reply["steps"] = log.get(id)->at("steps").size();
        return ToolResult::ok(reply);
    } catch (const ToolFailure&) {
        throw;
    } catch (const std::runtime_error& e) {
        // The log's own failures: an unknown session, a file it could not write.
        throw ToolFailure(e.what());
    }
}

ToolResult calibration_history_reply(const json& args, ToolContext&)
{
    CalibrationLog&   log = calibration_log();
    const std::string id  = arg_string(args, "session");
    if (id.empty())
        return ToolResult::ok({{"sessions", log.list(std::size_t(arg_int(args, "limit", 20)))}});
    std::optional<json> session = log.get(id);
    if (!session)
        throw ToolFailure("No calibration session \"" + id + "\"; calibration_history without session lists them");
    ToolResult result = ToolResult::ok(*session);
    if (!arg_bool(args, "photos", false))
        return result;
    // The newest photos, oldest of them first, so they read in the order the prints were made.
    std::vector<std::string> names;
    for (const json& step : (*session)["steps"])
        for (const json& photo : step.value("photos", json::array()))
            names.push_back(photo.get<std::string>());
    if (names.size() > kMaxPhotos)
        names.erase(names.begin(), names.end() - std::ptrdiff_t(kMaxPhotos));
    for (const std::string& name : names) {
        fs::ifstream      in(log.session_dir(id) / name, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (bytes.empty())
            continue;
        result.content.push_back({{"type", "text"}, {"text", name}});
        result.content.push_back(
            {{"type", "image"}, {"mimeType", "image/jpeg"}, {"data", into_u8(wxBase64Encode(bytes.data(), bytes.size()))}});
    }
    return result;
}

// ---- settings_history and settings_revert ----

// The name of the preset a settings history entry's revert would change now: the one being edited of its type, a
// filament slot's for a filament.
std::string current_preset(const json& revert_args)
{
    const PresetBundle& bundle = *wxGetApp().preset_bundle;
    const std::string   type   = revert_args.value("type", "process");
    if (type == "printer")
        return bundle.printers.get_edited_preset().name;
    if (type == "filament") {
        const std::size_t slot = std::size_t(std::max(1, revert_args.value("filament_slot", 1)));
        return slot <= bundle.filament_presets.size() ? bundle.filament_presets[slot - 1] : std::string();
    }
    return bundle.prints.get_edited_preset().name;
}

ToolResult revert_change(const json& args, ToolContext& ctx)
{
    const int                 id    = arg_int(args, "entry", 0);
    const std::optional<json> entry = change_history().get(id);
    if (!entry)
        throw ToolFailure("No settings history entry " + std::to_string(id) + "; settings_history lists them");
    if (entry->contains("reverted_by"))
        throw ToolFailure("Entry " + std::to_string(id) + " was already taken back by entry " + entry->at("reverted_by").dump());
    json revert = entry->at("revert_args");
    // A preset's change is taken back on that preset only: another one selected now would take the old values.
    if (entry->contains("preset")) {
        const std::string preset = entry->at("preset").get<std::string>();
        const std::string now    = ctx.run_ui([&]() -> json { return current_preset(revert); }).get<std::string>();
        if (now != preset)
            throw ToolFailure("Entry " + std::to_string(id) + " changed \"" + preset + "\", but \"" + now +
                              "\" is selected; select \"" + preset + "\" with preset_select first");
    }
    revert["reason"] = "Revert of change " + std::to_string(id) + (args.contains("reason") ? ": " + arg_string(args, "reason") : "");
    ToolResult r = ctx.call_child("settings_set", revert);
    if (r.is_error)
        return r;
    if (r.data.contains("history_id"))
        change_history().mark_reverted(id, r.data["history_id"].get<int>());
    return ToolResult::ok({{"reverted", id}, {"settings_set", r.data}});
}

} // namespace

void register_assistant_tools(CommandCatalog& catalog)
{
    catalog.add(with_target_ids(inspect_tool(
        "object_analyze", L("Analyse printability"),
        "Analyse objects' printability from their meshes before slicing, the named ones or all: size, volume, the area lying "
        "on the bed, overhangs (down-facing surfaces flatter than `overhang_angle` from the horizontal, off the bed) and the "
        "bridges among them (flatter than 5°), with the heights where they are; thin features, where a cross-section is "
        "narrower than one line width (`too_thin`, may not print) or two (`weak_walls`, a single wall pair); and the six "
        "axis-aligned orientations compared, fewest overhangs first, then most bed contact. Areas in mm², heights in mm above "
        "the bed, as the first instance stands. An orientation's `normal` is the direction to lay down: "
        "`object_lay_on_face {object, normal, frame: \"world\"}` turns the object so. An estimate from the geometry; the slice "
        "decides.",
        with_targets(object_schema({{"overhang_angle",
                                     prop("number", "Degrees from the horizontal under which a surface overhangs; default the "
                                                    "process's support threshold angle, else 45.")},
                                    {"line_width", prop("number", "mm: the narrowest feature that prints; default the nozzle "
                                                                  "diameter × 1.05.")}}),
                     kObjects, false),
        analyze_objects)));

    catalog.add(mutate_tool(
        "calibration_record", L("Record a calibration step"),
        "Keep a calibration's progress across conversations: start a session for a filament (no session: give filament, "
        "printer, nozzle), then record each test printed as a step: the test, its params, your observation of the print, the "
        "value you judged best (`result`) and photos of it, copied in by absolute path and scaled down (JPEG or PNG). Close the "
        "session with status done, `final_result` (the settings found) and `saved_preset`. Reply: session, the step as kept, "
        "and the session's step count. `calibration_history` reads it back, photos included.",
        object_schema({{"session", prop("string", "The session to add to, as calibration_history lists it; none starts one.")},
                       {"filament", prop("string", "New session: the filament preset calibrated.")},
                       {"printer", prop("string", "New session: the printer preset.")},
                       {"nozzle", prop("number", "New session: the nozzle diameter, mm.")},
                       {"notes", prop("string", "New session: anything worth knowing later, such as the spool or the room.")},
                       {"test", enum_prop({"temperature", "flow_ratio", "pressure_advance", "retraction", "max_volumetric", "vfa",
                                           "cornering", "input_shaping_freq", "input_shaping_damp", "other"},
                                          "The test printed, as calibration_generate_test names it.")},
                       {"params", {{"type", "object"}, {"description", "The test's parameters, as calibration_generate_test replied them."}}},
                       {"observation", prop("string", "What the print shows: per block, tower section or line, as precisely as the "
                                                      "photo allows.")},
                       {"result", {{"type", "object"}, {"description", "The value judged best, `{key: value}` with the setting key "
                                                                       "it belongs to (the test's `result_keys`)."}}},
                       {"photos", array_prop({{"type", "string"}}, "Absolute paths of photos of the print.")},
                       {"status", enum_prop({"open", "done", "abandoned"}, "The session's status.")},
                       {"final_result", {{"type", "object"}, {"description", "Closing: every setting the calibration found, `{key: value}`."}}},
                       {"saved_preset", prop("string", "Closing: the filament preset the results were saved as.")}}),
        record_calibration));

    catalog.add(inspect_tool(
        "calibration_history", L("Read calibration history"),
        "Read the calibration sessions calibration_record kept: without session, the newest sessions (filament, printer, "
        "status, step count); with session, its steps with each test, observation and result, and with `photos: true` the "
        "photos of its prints as images (the newest eight), to compare a new print with the earlier ones.",
        object_schema({{"session", prop("string", "The session to read.")},
                       {"photos", prop("boolean", "Include the session's photos as images. Default false.")},
                       {"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 200}, {"description", "Sessions listed. Default 20."}}}}),
        calibration_history_reply));

    catalog.add(inspect_tool(
        "settings_history", L("Read settings history"),
        "Read the setting changes agents made with settings_set, newest first: each entry's id, time, type, preset (or "
        "object), reason, changes `{key: {before, after}}` and `reverted_by` when taken back. Kept across runs, the last 1000. "
        "`settings_revert {entry}` takes one back.",
        object_schema({{"preset", prop("string", "Only this preset's changes.")},
                       {"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 1000}, {"description", "Default 20."}}}}),
        [](const json& args, ToolContext&) {
            return ToolResult::ok({{"entries", change_history().list(std::size_t(arg_int(args, "limit", 20)), arg_string(args, "preset"))}});
        }));

    catalog.add(mutate_tool(
        "settings_revert", L("Revert a settings change"),
        "Take back one change of the settings history: set every setting it changed back to its value before, with "
        "settings_set, on the same preset or object. A preset's change needs that preset selected; the values change as "
        "unsaved edits, which `preset_save` keeps. The revert is an entry of its own, so it can be taken back too. Reply: "
        "reverted (the entry) and settings_set's reply.",
        object_schema({{"entry", {{"type", "integer"}, {"minimum", 1}, {"description", "The entry's id, from settings_history."}}},
                       {"reason", prop("string", "Why it is taken back, kept with the revert.")}},
                      {"entry"}),
        revert_change));
}

}}} // namespace Slic3r::GUI::Mcp
