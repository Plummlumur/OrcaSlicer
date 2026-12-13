#include <catch2/catch_test_macros.hpp>

#include "slic3r/GUI/Mcp/AssistantStore.hpp"
#include "test_utils.hpp"

#include <boost/filesystem/operations.hpp>
#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

using namespace Slic3r::GUI::Mcp;
using nlohmann::json;
namespace fs = boost::filesystem;

TEST_CASE("the change history numbers entries, lists them newest first and records a revert", "[Mcp]")
{
    ScopedTemporaryDir dir("orca-assistant");
    ChangeHistory      history(dir.path() / "history.json");
    const json         first = history.add({{"preset", "PLA"}, {"reason", "stringing"}, {"changes", {{"retraction_length", {{"before", "0.8"}, {"after", "1.2"}}}}}});
    const json         second = history.add({{"preset", "PETG"}, {"reason", "warping"}});
    CHECK(first["id"] == 1);
    CHECK(second["id"] == 2);
    CHECK(first.contains("time"));

    const json all = history.list(10);
    REQUIRE(all.size() == 2);
    CHECK(all[0]["id"] == 2);
    CHECK(history.list(10, "PLA").size() == 1);

    history.mark_reverted(1, 3);
    CHECK((*history.get(1))["reverted_by"] == 3);
    CHECK_FALSE(history.get(7).has_value());

    // A second store on the same file reads what the first wrote: the history outlives the app's run.
    CHECK(ChangeHistory(dir.path() / "history.json").list(10).size() == 2);
}

TEST_CASE("the change history keeps its newest entries", "[Mcp]")
{
    ScopedTemporaryDir dir("orca-assistant");
    ChangeHistory      history(dir.path() / "history.json");
    for (std::size_t i = 0; i < ChangeHistory::kMaxEntries + 5; ++i)
        history.add({{"reason", "r"}});
    const json all = history.list(ChangeHistory::kMaxEntries + 10);
    CHECK(all.size() == ChangeHistory::kMaxEntries);
    CHECK(all.front()["id"] == ChangeHistory::kMaxEntries + 5);
}

TEST_CASE("a calibration session keeps its steps and lives in a folder of its own", "[Mcp]")
{
    ScopedTemporaryDir dir("orca-assistant");
    CalibrationLog     log(dir.path() / "calibration");
    const json         session = log.start({{"filament", "Elegoo PLA"}, {"printer", "Elegoo Centauri Carbon 2"}});
    const std::string  id      = session["id"];
    CHECK(session["status"] == "open");
    CHECK(fs::is_directory(log.session_dir(id)));

    const json step = log.add_step(id, {{"test", "flow_ratio"}, {"observation", "block +5 smoothest"}, {"photos", {"step-1-1.jpg"}}});
    CHECK(step["index"] == 1);
    log.add_step(id, {{"test", "pressure_advance"}});
    log.update(id, {{"status", "done"}, {"result", {{"filament_flow_ratio", "0.98"}}}});

    const json read = *log.get(id);
    CHECK(read["steps"].size() == 2);
    CHECK(read["status"] == "done");
    CHECK(read["filament"] == "Elegoo PLA");

    const json listed = log.list(10);
    REQUIRE(listed.size() == 1);
    CHECK(listed[0]["step_count"] == 2);
    CHECK_FALSE(listed[0].contains("steps"));

    // A second session in the same second gets a name of its own.
    CHECK(log.start({{"filament", "PETG"}})["id"] != id);
}

TEST_CASE("a calibration session id cannot leave the calibration folder", "[Mcp]")
{
    ScopedTemporaryDir dir("orca-assistant");
    CalibrationLog     log(dir.path() / "calibration");
    CHECK_THROWS_AS(log.session_dir("../x"), std::runtime_error);
    CHECK_THROWS_AS(log.add_step("nope", json::object()), std::runtime_error);
    CHECK_FALSE(log.get("../../etc").has_value());
}
