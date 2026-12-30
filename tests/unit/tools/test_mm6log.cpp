#include "mm6r/data/lod_writer.h"
#include "mm6r/tools/mm6log.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "support/temp_dir.h"

namespace {

std::string textsJson() {
    std::ifstream in(MM6R_LOG_TEXTS, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("mm6log: every action has a text, which names only the action's parameters") {
    const auto texts = mm6r::tools::parseActionTexts(textsJson(), MM6R_LOG_TEXTS);
    REQUIRE(texts.ok());
    for (const auto& info : mm6r::game::actionInfos()) {
        CAPTURE(info.name);
        const auto text = texts.value().find(info.name);
        REQUIRE(text != texts.value().end());
        for (const auto& param : mm6r::tools::namedParams(text->second)) {
            CAPTURE(param);
            CHECK(std::ranges::find(info.params, param) != info.params.end());
        }
    }
    // And no text of an action there is not.
    for (const auto& [name, text] : texts.value()) {
        CAPTURE(name);
        CHECK(mm6r::game::actionNamed(name).has_value());
    }
}

TEST_CASE("mm6log: a text is filled with the values named, ? for one missing") {
    const mm6r::game::ActionParams params{{"item", std::int64_t{465}}, {"price", std::int64_t{1000}}};
    const mm6r::tools::ValueNamer namer = [](std::string_view param, const mm6r::game::ActionValue& value) {
        return param == "item" ? std::string("Bones") : std::to_string(std::get<std::int64_t>(value));
    };
    CHECK(mm6r::tools::fillText("{character} sold {item} for {price} gold", params, namer) ==
          "? sold Bones for 1000 gold");
    CHECK(mm6r::tools::namedParams("{a} and {b}") == std::vector<std::string>{"a", "b"});
    // A part in brackets only with all it names.
    CHECK(mm6r::tools::fillText("Sold {item}[ in {house}][ for {price}]", params, namer) ==
          "Sold Bones for 1000");
}

TEST_CASE("mm6log: the game's time as a day and an hour") {
    constexpr std::uint64_t kMinute = 256;
    CHECK(mm6r::tools::gameTime(0) == "day 1 00:00");
    CHECK(mm6r::tools::gameTime(kMinute * (24 * 60 + 9 * 60 + 5)) == "day 2 09:05");
}

TEST_CASE("mm6log: tells of one hired, an item thrown and a beacon in the log of a save") {
    using mm6r::game::Action;
    const std::vector<mm6r::game::ActionEntry> entries{
        {.action = Action::CharacterCreated,
         .params = {{"character", std::int64_t{1}}, {"name", std::string("Zoltan")}}},
        {.action = Action::Hire, .params = {{"profession", std::int64_t{6}}, {"price", std::int64_t{100}}}},
        {.action = Action::Dismiss, .params = {{"profession", std::int64_t{6}}, {"npc", std::int64_t{30}}}},
        {.action = Action::Throw, .params = {{"item", std::int64_t{42}}}},
        {.action = Action::Beacon,
         .params = {{"character", std::int64_t{1}}, {"slot", std::int64_t{2}}, {"way", std::string("set")}}}};
    std::vector<std::byte> bytes;
    for (const char c : mm6r::game::writeActionLog(entries)) {
        bytes.push_back(static_cast<std::byte>(c));
    }
    const std::vector<mm6r::data::LodFile> files{{.name = "mm6r-log.jsonl", .bytes = bytes}};
    const auto save = mm6r::data::writeLod("MMVI", "a test", "chapter", files);
    REQUIRE(save.ok());
    const mm6r::test::TempDir dir;
    dir.write("a.mm6", save.value());
    // No game there: the numbers stand for the names.
    const auto data = "--data=" + (dir.path() / "none").string();
    const auto file = (dir.path() / "a.mm6").string();
    const std::vector<std::string_view> args{data, file};
    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(mm6r::tools::runLog(args, out, err) == mm6r::tools::kLogOk);
    CHECK(out.str().find("  Hired 6 for 100 gold\n") != std::string::npos);
    CHECK(out.str().find("  Dismissed 6 person 30\n") != std::string::npos);
    CHECK(out.str().find("  Threw 42 away\n") != std::string::npos);
    CHECK(out.str().find("  Beacon 3 of Zoltan: set\n") != std::string::npos);
}

TEST_CASE("mm6log: without a save it says how it is used") {
    std::ostringstream out;
    std::ostringstream err;
    const std::vector<std::string_view> none;
    CHECK(mm6r::tools::runLog(none, out, err) == mm6r::tools::kLogUsage);
    CHECK(err.str().starts_with("usage: mm6log"));
}
