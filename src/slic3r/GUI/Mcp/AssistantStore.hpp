#pragma once

#include <boost/filesystem/path.hpp>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <ctime>
#include <mutex>
#include <optional>
#include <string>

namespace Slic3r { namespace GUI { namespace Mcp {

// What the assistant keeps between conversations, as JSON files in the data folder (assistant_dir()): the history of
// the setting changes an agent made, each with its reason, and the calibration sessions with their steps and photos.
// A conversation with Claude ends and its context goes; these files let the next one see what was changed and why,
// revert a change, and judge a calibration print against the earlier ones. Calls come from several threads, so each
// store guards its files with a mutex; the files are small and read whole.

// <datadir>/assistant, created on first use.
boost::filesystem::path assistant_dir();

// The time `when` as UTC ISO 8601, "2026-12-13T20:55:00Z".
std::string iso_time(std::time_t when = std::time(nullptr));

// The setting changes agents made through settings_set, newest last, at most kMaxEntries of them. An entry:
// `{id, time, type, preset, target, reason, changes: {key: {before, after}}, revert_args, reverted_by}`; the store
// numbers and stamps it, the command that changed the settings fills in the rest.
class ChangeHistory
{
public:
    static constexpr std::size_t kMaxEntries = 1000;

    explicit ChangeHistory(boost::filesystem::path file);

    // Adds `entry`, giving it the next id and the time; returns it as stored.
    nlohmann::json add(nlohmann::json entry);
    // The newest `limit` entries, newest first; with `preset`, only that preset's.
    nlohmann::json list(std::size_t limit, const std::string& preset = {}) const;
    std::optional<nlohmann::json> get(int id) const;
    // Records that entry `id` was taken back by entry `by`.
    void mark_reverted(int id, int by);

private:
    nlohmann::json load() const;
    void           save(const nlohmann::json& entries) const;

    boost::filesystem::path m_file;
    mutable std::mutex      m_mutex;
};

// Calibration sessions, one folder each under `dir`: session.json and the photos of its prints. A session:
// `{id, created, updated, status: open|done, filament, printer, nozzle, notes, steps: [...], result}`. A step:
// `{index, time, test, params, observation, result, photos: [file names]}`.
class CalibrationLog
{
public:
    explicit CalibrationLog(boost::filesystem::path dir);

    // Starts a session with `info` (filament, printer, nozzle, notes); returns it.
    nlohmann::json start(nlohmann::json info);
    // Adds `step` to session `id`, numbering it; returns the step. Throws std::runtime_error for an unknown session.
    nlohmann::json add_step(const std::string& id, nlohmann::json step);
    // Merges `fields` (status, result, notes) into session `id`; returns the session.
    nlohmann::json update(const std::string& id, const nlohmann::json& fields);
    // The sessions without their steps, newest first, each with its step count.
    nlohmann::json list(std::size_t limit) const;
    std::optional<nlohmann::json> get(const std::string& id) const;
    // The folder of session `id`, where its photos go.
    boost::filesystem::path session_dir(const std::string& id) const;

private:
    nlohmann::json load(const std::string& id) const;
    void           save(const nlohmann::json& session) const;

    boost::filesystem::path m_dir;
    mutable std::mutex      m_mutex;
};

// The stores of the running app, in assistant_dir().
ChangeHistory&  change_history();
CalibrationLog& calibration_log();

}}} // namespace Slic3r::GUI::Mcp
