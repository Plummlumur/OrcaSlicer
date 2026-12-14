# Print assistant — High Level Design

## Purpose

WHALE lets Claude (Desktop or Code), connected through the MCP server ([mcp-server.md](mcp-server.md)), help a person
print: diagnose a failed print from a photo, analyse a model before slicing, guide a filament calibration, and keep
every setting it changed with the reason, so a change can be understood and taken back later. The model does the
judging, photos included, in the client. WHALE gives it the workflows (MCP prompts), numbers it cannot read off a
screenshot (the printability analysis), and memory that outlives a conversation (the settings history and the
calibration log).

## The workflows

The prompts (`src/slic3r/GUI/Mcp/McpPrompts.cpp`) are text for the model; they add no behaviour, and every change runs
through a command and its guard.

| Prompt | What it guides | Commands it leans on |
|---|---|---|
| `print_setup` | Orientation, layer height, walls, infill, speed, surface and supports for the loaded model | `object_list`, `settings_get`, `settings_set`, `plate_slice` |
| `diagnose_print` | Name the defects on a photo of a failed print, their likely causes, the settings that fix them | `settings_get`, `settings_history`, `settings_set` |
| `analyze_model` | Read the model's overhangs, bridges, thin walls and bed contact, recommend orientation, supports, walls and infill by purpose | `object_analyze`, `object_lay_on_face`, `settings_set` |
| `calibrate_filament` | Temperature, flow ratio, pressure advance, retraction and max volumetric speed in order, each print judged from photos, ending in a saved filament preset | `calibration_generate_test`, `calibration_record`, `calibration_history`, `preset_save` |

`diagnose_print` carries a table from defect to setting keys and typical step sizes, so its proposals name real keys;
the model still reads each value with `settings_get` before it proposes a change. The prompts that change settings
share one rule: a table of current and proposed values, the person's OK, then `settings_set` with a `reason`, and few
changes at a time so the next print shows what helped. `calibrate_filament` carries notes for the printers WHALE is
tested with: Bambu Lab printers can measure pressure advance themselves in the print dialog, which must be off when it
is calibrated by hand; a Klipper printer such as the Elegoo Centauri Carbon 2 takes the filament preset's pressure
advance at the print's start.

## Printability analysis

`object_analyze` reads the objects' meshes as their first instance stands on the bed and runs
`analyze_printability()` and `compare_orientations()` (`src/libslic3r/PrintabilityAnalysis.cpp`) on the call's thread,
after copying the meshes on the UI thread.

- **Faces.** A down-facing face flatter than the overhang angle from the horizontal is an overhang, and a bridge when
  flatter than 5°; one lying within 0.05 mm of the lowest point is bed contact instead. The overhang angle is the
  process's `support_threshold_angle` when set, so the analysis agrees with the supports the slicer would make, else
  45°.
- **Thin features.** Up to 200 cross-sections, at least 0.2 mm apart, are each opened by half a width (a morphological
  opening); what the opening removes is narrower than that width. One line width (nozzle × 1.05) marks what may not
  print at all, two what prints as a single wall pair. A removed sliver under about a millimetre long is a sharp
  corner and is ignored.
- **Orientations.** The current orientation and the five other axis-aligned ones, compared by overhang area, then bed
  contact. An orientation's `normal` goes to `object_lay_on_face {frame: "world"}` as it is.

It is an estimate from the geometry, meant to ground a recommendation in numbers; the slice decides, and Orca's own
overhang and thin-wall handling stays what prints.

## Settings history

`settings_set` adds an entry to the history for every call an agent makes that changes something; a person's edits in
the GUI are not entries. An entry holds the type, the preset (or the object), the `reason` the call gave, every changed
key with its value before and after, including those the app adjusted in turn, and the `settings_set` arguments that
take the change back. `settings_revert {entry}` runs those arguments as a child call, so the revert is an ordinary
settings change with its own entry and guard, and marks the entry `reverted_by`. A preset's change is taken back only
while that preset is selected, since the old values would otherwise land on another preset; an object's names the
object by id too, so a revert after the objects changed is refused rather than applied elsewhere. A revert changes
the edited preset, which stays unsaved until `preset_save`, as any other change does.

## Calibration log

`calibration_record` keeps a session per filament calibration: who (filament, printer, nozzle), then one step per test
printed, with the test's parameters, the model's observation of the print, the value judged best and photos. A photo
is copied in by absolute path, scaled to 1600 px on its longest edge and stored as JPEG; a format wx cannot read (such
as HEIC) is refused with what to do. `calibration_history` lists the sessions, or reads one with its photos as image
content, so a later conversation can compare a new print with the earlier ones. Photos a person drops into the chat
are seen by the model but have no path on disk; the model asks for the file path when they should be kept.

## Storage

Both stores (`src/slic3r/GUI/Mcp/AssistantStore.cpp`) live in `<datadir>/assistant`: `settings_history.json` (the
last 1000 entries) and `calibration/<session>/` with `session.json` and the photos. A session is named after the time
it started, letters, digits and dashes only, so a name cannot leave the folder. Files are written beside their target
and renamed over it, so a crash leaves the old file; a file that does not parse is set aside as `.damaged.json` and
the store starts again. The stores are in the automation core (no wx), so `tests/automation` tests them directly;
the commands (`src/slic3r/GUI/Mcp/Tools/AssistantTools.cpp`) do the GUI side.
