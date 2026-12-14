#include "AssistantStore.hpp"

#include "McpPaths.hpp"

#include "libslic3r/Utils.hpp"

#include <boost/filesystem/fstream.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/system/error_code.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <ctime>
#include <iomanip>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r { namespace GUI { namespace Mcp {

namespace fs = boost::filesystem;
using nlohmann::json;

namespace {

json read_json(const fs::path& file, json fallback)
{
    if (!fs::exists(file))
        return fallback;
    fs::ifstream in(file);
    try {
        return json::parse(in);
    } catch (const json::exception&) {
        // A damaged file is set aside rather than lost, and the store starts again.
        boost::system::error_code ec;
        fs::rename(file, fs::path(file).replace_extension(".damaged.json"), ec);
        return fallback;
    }
}

// Writes beside the file and renames over it, so a crash mid-write leaves the old file whole.
void write_json(const fs::path& file, const json& value)
{
    fs::create_directories(file.parent_path());
    const fs::path tmp = fs::path(file).replace_extension(".tmp");
    {
        fs::ofstream out(tmp, std::ios::trunc);
        out << value.dump(2);
        if (!out)
            throw std::runtime_error("Could not write " + tmp.string());
    }
    fs::rename(tmp, file);
}

// A session id names a folder, so it is only letters, digits and dashes.
void check_session_id(const std::string& id)
{
    if (id.empty() || !std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) || c == '-'; }))
        throw std::runtime_error("Unknown calibration session \"" + id + "\"");
}

std::string local_stamp(std::time_t when)
{
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &when);
#else
    localtime_r(&when, &tm);
#endif
    std::ostringstream s;
    s << std::put_time(&tm, "%Y%m%d-%H%M%S");
    return s.str();
}

} // namespace

fs::path assistant_dir()
{
    // A process without a data folder (a test) keeps its files in the temporary folder, never in the working one.
    fs::path dir = (data_dir().empty() ? fs::temp_directory_path() / "orca-assistant" : path_from_utf8(data_dir())) / "assistant";
    fs::create_directories(dir);
    return dir;
}

std::string iso_time(std::time_t when)
{
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &when);
#else
    gmtime_r(&when, &tm);
#endif
    std::ostringstream s;
    s << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
    return s.str();
}

// ---- ChangeHistory ----

ChangeHistory::ChangeHistory(fs::path file) : m_file(std::move(file)) {}

json ChangeHistory::load() const
{
    json entries = read_json(m_file, json::array());
    return entries.is_array() ? entries : json::array();
}

void ChangeHistory::save(const json& entries) const { write_json(m_file, entries); }

json ChangeHistory::add(json entry)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    json                        entries = load();
    entry["id"]                         = entries.empty() ? 1 : entries.back().value("id", 0) + 1;
    entry["time"]                       = iso_time();
    entries.push_back(entry);
    if (entries.size() > kMaxEntries)
        entries.erase(entries.begin(), entries.begin() + std::ptrdiff_t(entries.size() - kMaxEntries));
    save(entries);
    return entry;
}

json ChangeHistory::list(std::size_t limit, const std::string& preset) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const json                  entries = load();
    json                        out     = json::array();
    for (auto it = entries.rbegin(); it != entries.rend() && out.size() < limit; ++it)
        if (preset.empty() || it->value("preset", "") == preset)
            out.push_back(*it);
    return out;
}

std::optional<json> ChangeHistory::get(int id) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const json& entry : load())
        if (entry.value("id", 0) == id)
            return std::optional<json>(entry);
    return std::nullopt;
}

void ChangeHistory::mark_reverted(int id, int by)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    json                        entries = load();
    for (json& entry : entries)
        if (entry.value("id", 0) == id)
            entry["reverted_by"] = by;
    save(entries);
}

// ---- CalibrationLog ----

CalibrationLog::CalibrationLog(fs::path dir) : m_dir(std::move(dir)) {}

fs::path CalibrationLog::session_dir(const std::string& id) const
{
    check_session_id(id);
    return m_dir / id;
}

json CalibrationLog::load(const std::string& id) const
{
    const fs::path file = session_dir(id) / "session.json";
    if (!fs::exists(file))
        throw std::runtime_error("Unknown calibration session \"" + id + "\"");
    return read_json(file, json::object());
}

void CalibrationLog::save(const json& session) const { write_json(session_dir(session["id"].get<std::string>()) / "session.json", session); }

json CalibrationLog::start(json info)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const std::time_t           now = std::time(nullptr);
    // Named by when it started, so the folders sort by date; a second session in the same second gets "-2"...
    const std::string stamp = local_stamp(now);
    std::string       id    = stamp;
    for (int n = 2; fs::exists(m_dir / id); ++n)
        id = stamp + "-" + std::to_string(n);
    json session = std::move(info);
    session.update({{"id", id}, {"created", iso_time(now)}, {"updated", iso_time(now)}, {"status", "open"}, {"steps", json::array()}});
    save(session);
    return session;
}

json CalibrationLog::add_step(const std::string& id, json step)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    json                        session = load(id);
    step["index"]                       = session["steps"].size() + 1;
    step["time"]                        = iso_time();
    session["steps"].push_back(step);
    session["updated"] = step["time"];
    save(session);
    return step;
}

json CalibrationLog::update(const std::string& id, const json& fields)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    json                        session = load(id);
    for (auto it = fields.begin(); it != fields.end(); ++it)
        session[it.key()] = it.value();
    session["updated"] = iso_time();
    save(session);
    return session;
}

json CalibrationLog::list(std::size_t limit) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string>    ids;
    if (fs::is_directory(m_dir))
        for (const fs::directory_entry& entry : fs::directory_iterator(m_dir))
            if (fs::exists(entry.path() / "session.json"))
                ids.push_back(entry.path().filename().string());
    std::sort(ids.rbegin(), ids.rend());
    json out = json::array();
    for (const std::string& id : ids) {
        if (out.size() >= limit)
            break;
        json session          = read_json(m_dir / id / "session.json", json::object());
        session["step_count"] = session.value("steps", json::array()).size();
        session.erase("steps");
        out.push_back(std::move(session));
    }
    return out;
}

std::optional<json> CalibrationLog::get(const std::string& id) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    try {
        return std::optional<json>(load(id));
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

ChangeHistory& change_history()
{
    static ChangeHistory history(assistant_dir() / "settings_history.json");
    return history;
}

CalibrationLog& calibration_log()
{
    static CalibrationLog log(assistant_dir() / "calibration");
    return log;
}

}}} // namespace Slic3r::GUI::Mcp
