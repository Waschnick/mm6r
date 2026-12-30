// Whole saves: those of the original brought into a world and written again,
// and that of a game begun here.

#include "mm6r/data/ddm.h"
#include "mm6r/data/dlv.h"
#include "mm6r/data/lod_archive.h"
#include "mm6r/data/lod_entry.h"
#include "mm6r/data/lod_writer.h"
#include "mm6r/data/map_files.h"
#include "mm6r/data/party_save.h"
#include "mm6r/data/pcx.h"
#include "mm6r/data/people_save.h"
#include "mm6r/game/map_source.h"
#include "mm6r/game/save_file.h"
#include "mm6r/game/world.h"
#include "mm6r/rules/ruleset.h"

#include <doctest/doctest.h>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <ostream>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/blv_writer.h"
#include "support/data_path.h"
#include "support/dlv_writer.h"
#include "support/temp_dir.h"

using mm6r::data::LodArchive;
using mm6r::game::World;

namespace {

mm6r::rules::Ruleset rulesOf() {
    auto rules = mm6r::rules::loadRuleset(std::filesystem::path(MM6R_RULES_DIR), "mm6");
    REQUIRE(rules.ok());
    return std::move(rules).value();
}

// The original finds a name in any letter case, and writes it in either.
std::vector<std::string> namesOf(const LodArchive& archive) {
    std::vector<std::string> names;
    for (const auto& entry : archive.entries()) {
        auto& name = names.emplace_back(entry.name);
        std::ranges::transform(name, name.begin(), [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        });
    }
    return names;
}

// Where two files of one size first differ, -1 nowhere.
std::ptrdiff_t firstDifference(std::span<const std::byte> one, std::span<const std::byte> other) {
    const auto [a, b] = std::ranges::mismatch(one, other);
    return a == one.end() && b == other.end() ? -1 : a - one.begin();
}

class TemporaryDir {
public:
    TemporaryDir() : m_path(std::filesystem::temp_directory_path() / "mm6r-test-save-file") {
        std::filesystem::remove_all(m_path);
    }
    TemporaryDir(const TemporaryDir&) = delete;
    TemporaryDir& operator=(const TemporaryDir&) = delete;
    TemporaryDir(TemporaryDir&&) = delete;
    TemporaryDir& operator=(TemporaryDir&&) = delete;
    ~TemporaryDir() {
        std::error_code ignored;
        std::filesystem::remove_all(m_path, ignored);
    }
    [[nodiscard]] const std::filesystem::path& path() const { return m_path; }

private:
    std::filesystem::path m_path;
};

} // namespace

TEST_CASE("storeSave puts the file in the place of the one there, nothing left beside it") {
    const TemporaryDir dir;
    const auto file = dir.path() / "Saves" / "save000.mm6";
    const std::vector<std::byte> first(100, std::byte{1});
    const std::vector<std::byte> second(10, std::byte{2});
    REQUIRE(mm6r::game::storeSave(file, first).ok());
    CHECK(std::filesystem::file_size(file) == 100);
    REQUIRE(mm6r::game::storeSave(file, second).ok());
    CHECK(std::filesystem::file_size(file) == 10);
    CHECK(std::distance(std::filesystem::directory_iterator(file.parent_path()),
                        std::filesystem::directory_iterator{}) == 1);
}

TEST_CASE("openSave refuses a save whose party.bin is cut, and opens the whole one") {
    const TemporaryDir dir;
    const auto file = dir.path() / "save000.mm6";
    const auto opens = [&file](std::size_t partySize) {
        auto party = mm6r::data::newPartySave();
        party.resize(partySize);
        const std::vector<mm6r::data::LodFile> files{
            {.name = "header.bin",
             .bytes = mm6r::data::writeSaveHeader({.name = "One", .map = "d01.blv"}, "header.bin").value()},
            {.name = "npcdata.bin", .bytes = std::vector<std::byte>(mm6r::data::kPeopleSaveSize)},
            {.name = "party.bin", .bytes = std::move(party)}};
        const auto bytes = mm6r::data::writeLod("MMVI", "", "chapter", files);
        REQUIRE(bytes.ok());
        REQUIRE(mm6r::game::storeSave(file, bytes.value()).ok());
        return mm6r::game::openSave(file).ok();
    };
    CHECK(opens(mm6r::data::kPartySaveSize));
    CHECK_FALSE(opens(mm6r::data::kPartySaveSize / 2));
}

// Only to a temporary folder: the saves are the player's.
TEST_CASE("saves: the original's saves brought into the game are written as they were" *
          doctest::skip(!mm6r::test::hasSaves() || !mm6r::test::hasData())) {
    const auto rules = rulesOf();
    auto opened = mm6r::game::LodMapSource::open(*mm6r::test::dataPath());
    REQUIRE(opened.ok());
    auto& maps = opened.value();
    int saves = 0;
    for (const auto& entry : std::filesystem::directory_iterator(*mm6r::test::savesPath())) {
        if (entry.path().extension() != ".mm6") {
            continue;
        }
        const auto file = entry.path().filename().string();
        CAPTURE(file);
        const auto save = mm6r::game::openSave(entry.path());
        REQUIRE(save.ok());
        const auto& before = save.value();
        maps.setSaved(before.files);
        World world(maps, rules.travel, rules.clock);
        REQUIRE(mm6r::game::bringSave(world, before, maps, rules.characters).ok());
        REQUIRE(world.enter(before.header.map, before.placement()).ok());
        const auto picture = mm6r::data::decodePcx(before.files->data("image.pcx").value(), "image.pcx");
        REQUIRE(picture.ok());
        auto files = mm6r::game::saveFiles(world, maps, rules.characters, "Written");
        REQUIRE(files.ok());
        const auto written = mm6r::game::packSave(std::move(files).value(), picture.value());
        REQUIRE(written.ok());

        const auto after = LodArchive::fromBytes(written.value(), file);
        REQUIRE(after.ok());
        // No mm6r.json: nothing for it; the log begun with the party as it was.
        auto names = namesOf(after.value());
        CHECK(std::erase(names, "mm6r-log.jsonl") == 1);
        CHECK(names == namesOf(*before.files));
        const auto log = after.value().data("mm6r-log.jsonl");
        REQUIRE(log.ok());
        std::string text(log.value().size(), ' ');
        std::ranges::transform(log.value(), text.begin(),
                               [](std::byte b) { return std::to_integer<char>(b); });
        const auto entries = mm6r::game::readActionLog(text);
        REQUIRE(entries.size() == 6);
        CHECK(entries[5].action == mm6r::game::Action::Loaded);
        CHECK(entries[0].action == mm6r::game::Action::Joined);
        CHECK(entries[0].map == world.mapFile());
        CHECK(entries[4].action == mm6r::game::Action::CharacterState);
        // The first has all of the party; nothing else changed it since.
        CHECK(entries[0].changes.contains("c0.level"));
        for (std::size_t n = 1; n < entries.size(); ++n) {
            CHECK(entries[n].changes.empty());
        }
        CHECK(mm6r::game::stateOfLog(entries, static_cast<std::int64_t>(world.clock().ticks())) ==
              world.partyStateNow());
        CHECK(world.unloggedChanges().empty());
        for (const auto* same : {"clock.bin", "overlay.bin", "npcdata.bin", "image.pcx"}) {
            CAPTURE(same);
            CHECK(firstDifference(after.value().data(same).value(), before.files->data(same).value()) == -1);
        }
        const auto header = mm6r::data::parseSaveHeader(after.value().data("header.bin").value(), file);
        REQUIRE(header.ok());
        CHECK(header.value().name == "Written");
        CHECK(header.value().ticks == before.party.ticks);
        const auto ours = after.value().data("party.bin").value();
        const auto theirs = before.files->data("party.bin").value();
        REQUIRE(ours.size() == theirs.size());
        std::vector<std::size_t> differ;
        for (std::size_t i = 0; i < ours.size(); ++i) {
            // The party looks straight on (0x38), and the place last drawn
            // (0x3C) and the height a fall is counted from (0x74) are where it is.
            const bool place = (i >= 0x38 && i < 0x50) || (i >= 0x74 && i < 0x78);
            if (!place && ours[i] != theirs[i]) {
                differ.push_back(i);
            }
        }
        CAPTURE(differ.size());
        CHECK((differ.empty() ? 0 : differ.front()) == 0);
        ++saves;
    }
    CHECK(saves > 0);
}

namespace {

// One dungeon, d01.blv, read from archives made here as the game reads its
// own; `saved` is the save's, as LodMapSource::setSaved takes it.
class OneDungeon final : public mm6r::game::MapSource {
public:
    std::shared_ptr<const LodArchive> saved;

    OneDungeon() {
        mm6r::data::BlvMap map;
        map.vertices.resize(4);
        map.sectors.resize(1);
        m_games = archive({packed("d01.blv", mm6r::test::writeBlv(map)),
                           packed("d01.dlv", mm6r::test::writeDlv(mm6r::data::DlvMap{}))});
    }

    static mm6r::data::LodFile packed(const std::string& name, const std::vector<std::byte>& bytes) {
        auto entry = mm6r::data::packMapEntry(bytes, name);
        REQUIRE(entry.ok());
        return {.name = name, .bytes = std::move(entry).value()};
    }
    static std::vector<std::byte> lod(const std::vector<mm6r::data::LodFile>& files) {
        auto bytes = mm6r::data::writeLod("MMVI", "made here", "chapter", files);
        REQUIRE(bytes.ok());
        return std::move(bytes).value();
    }

    [[nodiscard]] mm6r::core::Result<mm6r::data::IndoorMapFiles>
    indoor(std::string_view name) const override {
        return mm6r::data::loadIndoorMap(*m_games, name, saved.get());
    }
    [[nodiscard]] mm6r::core::Result<mm6r::data::OutdoorMapFiles>
    outdoor(std::string_view name) const override {
        return mm6r::data::loadOutdoorMap(*m_games, name, saved.get());
    }
    [[nodiscard]] mm6r::core::Result<mm6r::game::MapScript> script(std::string_view /*name*/) const override {
        return mm6r::game::MapScript{};
    }
    [[nodiscard]] const mm6r::data::TileTable& tiles() const noexcept override { return m_tiles; }
    [[nodiscard]] const mm6r::data::DecorationList& decorations() const noexcept override {
        return m_decorations;
    }
    [[nodiscard]] const mm6r::data::HouseTable& houses() const noexcept override { return m_houses; }
    [[nodiscard]] const mm6r::data::NumberedText& text() const noexcept override { return m_text; }
    [[nodiscard]] const mm6r::data::NpcTable& npcs() const noexcept override { return m_npcs; }
    [[nodiscard]] const mm6r::data::NumberedText& topics() const noexcept override { return m_text; }
    [[nodiscard]] const mm6r::game::MapScript& talk() const noexcept override { return m_talk; }
    [[nodiscard]] const mm6r::data::ItemTable& items() const noexcept override { return m_items; }
    [[nodiscard]] const mm6r::data::ObjectList& objects() const noexcept override { return m_objects; }

private:
    static std::shared_ptr<const LodArchive> archive(const std::vector<mm6r::data::LodFile>& files) {
        auto read = LodArchive::fromBytes(lod(files), "made here");
        REQUIRE(read.ok());
        return std::make_shared<const LodArchive>(std::move(read).value());
    }

    std::shared_ptr<const LodArchive> m_games;
    mm6r::data::TileTable m_tiles;
    mm6r::data::DecorationList m_decorations;
    mm6r::data::HouseTable m_houses;
    mm6r::data::NumberedText m_text;
    mm6r::data::NpcTable m_npcs;
    mm6r::game::MapScript m_talk;
    mm6r::data::ItemTable m_items;
    mm6r::data::ObjectList m_objects;
};

// A save on `map` with `state` as its d01.dlv, written to a file and read.
mm6r::game::SavedGame saveOn(const std::filesystem::path& dir, const std::string& map,
                             mm6r::data::LodFile state) {
    auto header = mm6r::data::writeSaveHeader({.name = "One", .map = map}, "header.bin");
    REQUIRE(header.ok());
    std::vector<mm6r::data::LodFile> files;
    files.push_back({.name = "header.bin", .bytes = std::move(header).value()});
    files.push_back({.name = "party.bin", .bytes = mm6r::data::newPartySave()});
    files.push_back({.name = "npcdata.bin", .bytes = {}});
    files.back().bytes.resize(mm6r::data::kPeopleSaveSize);
    files.push_back(std::move(state));
    const auto file = dir / "save000.mm6";
    REQUIRE(mm6r::game::storeSave(file, OneDungeon::lod(files)).ok());
    auto save = mm6r::game::openSave(file);
    REQUIRE(save.ok()); // the Load window offers it
    return std::move(save).value();
}

} // namespace

TEST_CASE("a save whose map is not there, not named or not whole is refused, a whole one is gone on from") {
    const auto rules = rulesOf();
    const mm6r::test::TempDir dir;
    OneDungeon maps;
    const auto whole = mm6r::test::writeDlv(mm6r::data::DlvMap{});
    const auto goOn = [&](const std::string& map, mm6r::data::LodFile state) {
        const auto save = saveOn(dir.path(), map, std::move(state));
        maps.saved = save.files;
        World world(maps, rules.travel, rules.clock);
        const auto gone =
            mm6r::game::goOnFrom(world, save, maps, rules.characters, save.header.map, save.placement());
        maps.saved.reset(); // the file is written anew
        CHECK((world.mapFile() == "d01.blv") == gone.ok());
        return gone.ok();
    };
    CHECK(goOn("d01.blv", OneDungeon::packed("d01.dlv", whole)));
    for (const std::string map : {"", "d01", "nomap.blv", "nomap.odm"}) {
        CAPTURE(map);
        CHECK_FALSE(goOn(map, OneDungeon::packed("d01.dlv", whole)));
    }
    const std::vector<std::byte> half(whole.begin(), whole.begin() + std::ssize(whole) / 2);
    CHECK_FALSE(goOn("d01.blv", OneDungeon::packed("d01.dlv", half)));
    // Its bytes as they are stored, not a packed file.
    CHECK_FALSE(goOn("d01.blv", {.name = "d01.dlv", .bytes = std::vector<std::byte>(16, std::byte{0xFF})}));
}

namespace {

// The log among the files of a save to be written.
std::string logIn(const std::vector<mm6r::data::LodFile>& files) {
    const auto log = std::ranges::find(files, std::string("mm6r-log.jsonl"), &mm6r::data::LodFile::name);
    if (log == files.end()) {
        return {};
    }
    std::string text(log->bytes.size(), '\0');
    std::ranges::transform(log->bytes, text.begin(), [](std::byte b) { return std::to_integer<char>(b); });
    return text;
}

} // namespace

TEST_CASE(
    "data: the log tells the party at any time: a change with no entry is found, a spell ended is not one" *
    doctest::skip(!mm6r::test::hasData())) {
    const auto rules = rulesOf();
    auto opened = mm6r::game::LodMapSource::open(*mm6r::test::dataPath());
    REQUIRE(opened.ok());
    World world(opened.value(), rules.travel, rules.clock);
    world.clock().setTime(0, rules.newGame.hour);
    REQUIRE(world.enterAtStart(rules.newGame.map).ok());
    world.roster().gold = 77;
    world.roster().characters[0].hitPoints = 30;
    world.setActionLog({});
    world.logAction(mm6r::game::Action::Joined);
    CHECK(world.actionLog().entries().front().changes.at("gold") == 77);
    CHECK(world.unloggedChanges().empty());

    world.roster().gold += 5;
    CHECK(world.unloggedChanges() == std::vector<std::string>{"gold: 77 -> 82"});
    world.logAction(mm6r::game::Action::Gold, {{"amount", std::int64_t{5}}});
    CHECK(world.unloggedChanges().empty());
    CHECK(world.actionLog().entries().back().changes == mm6r::game::PartyState{{"gold", 82}});

    // A spell on the first character till a time; past it the game takes it off.
    const auto cast = static_cast<std::int64_t>(world.clock().ticks());
    world.roster().characters[0].buffs[0] = {.expires = cast + 100, .power = 3, .mastery = 1};
    world.logAction(mm6r::game::Action::Cast, {{"character", std::int64_t{0}}});
    world.clock().setTicks(static_cast<std::uint64_t>(cast + 200));
    world.roster().characters[0].buffs[0] = {};
    CHECK(world.unloggedChanges().empty());
    const auto& entries = world.actionLog().entries();
    CHECK(mm6r::game::stateOfLog(entries, cast + 50).at("c0.buff.0.power") == 3);
    CHECK_FALSE(mm6r::game::stateOfLog(entries, cast + 200).contains("c0.buff.0.power"));
    CHECK(mm6r::game::stateOfLog(entries, cast + 200) == world.partyStateNow());
    CHECK(mm6r::game::stateOfLog(entries, cast + 200).at("c0.hp") == 30);
}

TEST_CASE("data: a game begun here is written with all that a save of the original has" *
          doctest::skip(!mm6r::test::hasData())) {
    const TemporaryDir dir;
    const auto file = dir.path() / "save000.mm6";
    const auto rules = rulesOf();
    auto opened = mm6r::game::LodMapSource::open(*mm6r::test::dataPath());
    REQUIRE(opened.ok());
    auto& maps = opened.value();
    World world(maps, rules.travel, rules.clock);
    world.clock().setTime(0, rules.newGame.hour);
    REQUIRE(world.enterAtStart(rules.newGame.map).ok());
    world.roster().gold = 77;
    world.roster().characters[0].name = "Someone";
    world.setQuestBits({3, 40});
    world.setFirstSky(rules.saves.firstSky);
    // Once played: an item in the hand, in the air, houses known by their
    // names, a spell cast instead of a blow.
    world.clock().setTicks(world.clock().ticks() + 1000);
    world.held() = mm6r::rules::CharacterItem{.number = 64, .flags = 1};
    world.setVisitedHouses({3, 92});
    world.setVisitedPlaces({{"outc3.odm", 77}});
    world.roster().characters[1].spells.assign(99, 0);
    world.roster().characters[1].spells[1] = 1;
    world.roster().characters[1].attackSpell = 2;
    world.setWeatherSeed(0x123456789ULL);
    world.logAction(mm6r::game::Action::Buy, {{"item", std::int64_t{465}}}); // the party as it is now
    const mm6r::core::Image picture(150, 112);
    auto files = mm6r::game::saveFiles(world, maps, rules.characters, "First");
    REQUIRE(files.ok());
    const auto written = mm6r::game::packSave(std::move(files).value(), picture);
    REQUIRE(written.ok());
    REQUIRE(mm6r::game::storeSave(file, written.value()).ok());

    const auto save = mm6r::game::openSave(file);
    REQUIRE(save.ok());
    const auto& read = save.value();
    CHECK(read.header.name == "First");
    CHECK(read.header.map == rules.newGame.map);
    CHECK(read.files->entries().size() == 76); // the original's 74, mm6r.json and mm6r-log.jsonl
    CHECK(read.party.hand.number == 64);
    CHECK(read.party.wearCountedTo == world.clock().ticks());
    CHECK_FALSE(read.party.flying);
    CHECK(read.files->data("clock.bin").value().size() == 40);
    CHECK(read.files->data("overlay.bin").value().size() == 1008);
    CHECK(read.files->data("npcdata.bin").value().size() == mm6r::data::kPeopleSaveSize);
    CHECK(read.party.gold == 77);
    CHECK(read.party.characters[0].name == "Someone");
    CHECK(read.party.questBits == std::vector<std::int32_t>{3, 40});
    CHECK(read.party.date.year == 1165);
    CHECK(read.party.date.hour == 9);
    CHECK(read.people.size() == mm6r::data::kSavedPeople);
    // The sky of the map the party is on, a texture the original finds; none
    // of one not visited.
    const auto bitmaps = LodArchive::open(*mm6r::test::dataPath() / "data" / "BITMAPS.LOD");
    REQUIRE(bitmaps.ok());
    CHECK(bitmaps.value().data(rules.saves.firstSky).ok());
    const auto skyOf = [&read](const std::string& map) {
        const auto bytes = mm6r::data::unpackMapEntry(read.files->data(map).value(), map);
        REQUIRE(bytes.ok());
        return mm6r::data::mapSky(mm6r::data::parseDdm(bytes.value(), map).value().time);
    };
    CHECK(skyOf("oute3.ddm") == rules.saves.firstSky);
    CHECK(skyOf("outd3.ddm").empty());

    // And the game goes on from it where it was.
    maps.setSaved(read.files);
    World again(maps, rules.travel, rules.clock);
    REQUIRE(mm6r::game::bringSave(again, read, maps, rules.characters).ok());
    REQUIRE(again.enter(read.header.map, read.placement()).ok());
    CHECK(again.clock().ticks() == world.clock().ticks());
    CHECK(again.roster().characters[0].name == "Someone");
    REQUIRE(again.held().has_value());
    CHECK(again.held()->number == 64);
    CHECK(again.visitedHouses() == std::set<std::uint32_t>{3, 92});
    CHECK(again.visitedPlaces() == std::set<World::VisitedPlace>{{"outc3.odm", 77}});
    // The log goes on from the save's, which keeps what came before: only the
    // load is kept, and it changed nothing of the party as the save's log left it.
    REQUIRE(again.actionLog().entries().size() == 1);
    CHECK(again.actionLog().entries().back().action == mm6r::game::Action::Loaded);
    CHECK(again.actionLog().entries().back().changes == mm6r::game::PartyState{});
    CHECK(again.logBase() == file);
    CHECK(again.unloggedChanges().empty());
    // Written on: the save's log and the load after it, all of the party told.
    auto onward = mm6r::game::saveFiles(again, maps, rules.characters, "Second");
    REQUIRE(onward.ok());
    const auto onwardLog = mm6r::game::readActionLog(logIn(onward.value()));
    REQUIRE(onwardLog.size() >= 2); // what the first map did as it loaded, if it changed the party
    CHECK(onwardLog[onwardLog.size() - 2].action == mm6r::game::Action::Buy);
    CHECK(onwardLog.back().action == mm6r::game::Action::Loaded);
    CHECK(mm6r::game::stateOfLog(onwardLog, static_cast<std::int64_t>(again.clock().ticks())) ==
          again.partyStateNow());
    // Once on disk, nothing of it is kept; the next save copies it from there.
    const auto second = dir.path() / "save001.mm6";
    const auto total = again.loggedTotal();
    const auto hash = mm6r::game::logHashOf(onward.value());
    const auto packed = mm6r::game::packSave(std::move(onward).value(), picture);
    REQUIRE(packed.ok());
    REQUIRE(mm6r::game::storeSave(second, packed.value()).ok());
    again.logStored(second, total, hash);
    CHECK(again.actionLog().entries().empty());
    CHECK(again.logBase() == second);
    again.roster().gold += 3;
    again.logAction(mm6r::game::Action::Gold, {{"amount", std::int64_t{3}}});
    auto third = mm6r::game::saveFiles(again, maps, rules.characters, "Third");
    REQUIRE(third.ok());
    const auto thirdLog = mm6r::game::readActionLog(logIn(third.value()));
    REQUIRE(thirdLog.size() == onwardLog.size() + 1);
    CHECK(thirdLog.back().changes == mm6r::game::PartyState{{"gold", again.roster().gold}});
    CHECK(mm6r::game::stateOfLog(thirdLog, static_cast<std::int64_t>(again.clock().ticks())) ==
          again.partyStateNow());
    // That save written over by another: its log is not taken (its hash is not
    // the one written), the party as it was before in one entry in its place.
    std::filesystem::copy_file(file, second, std::filesystem::copy_options::overwrite_existing);
    auto fourth = mm6r::game::saveFiles(again, maps, rules.characters, "Fourth");
    REQUIRE(fourth.ok());
    const auto fourthLog = mm6r::game::readActionLog(logIn(fourth.value()));
    REQUIRE(fourthLog.size() == 2);
    CHECK(fourthLog.front().action == mm6r::game::Action::Joined);
    CHECK(mm6r::game::stateOfLog(fourthLog, static_cast<std::int64_t>(again.clock().ticks())) ==
          again.partyStateNow());
    CHECK(again.roster().characters[1].attackSpell == 2);
    CHECK(again.roster().characters[0].attackSpell == 0);
    CHECK(again.weatherSeed() == 0x123456789ULL);
    CHECK_FALSE(again.flying());

    // One saved in the air is there again.
    auto flown = read;
    flown.party.flying = true;
    REQUIRE(mm6r::game::bringSave(again, flown, maps, rules.characters).ok());
    REQUIRE(again.enter(read.header.map, read.placement()).ok());
    CHECK(again.flying());
    CHECK(glm::distance(again.party().position, world.party().position) < 1.0f);
}

TEST_CASE("data: the world tells before the party leaves a map, not as it stays or first enters one" *
          doctest::skip(!mm6r::test::hasData())) {
    const auto rules = rulesOf();
    auto opened = mm6r::game::LodMapSource::open(*mm6r::test::dataPath());
    REQUIRE(opened.ok());
    World world(opened.value(), rules.travel, rules.clock);
    world.clock().setTime(0, rules.newGame.hour);
    std::vector<std::pair<std::string, std::uint64_t>> left;
    world.setLeavingMap([&] { left.emplace_back(world.mapFile(), world.clock().ticks()); });
    REQUIRE(world.enterAtStart("oute3.odm").ok());
    CHECK(left.empty());
    const auto before = world.clock().ticks();
    REQUIRE(world.travel("OutE3.odm", 1, world.party()).ok());
    CHECK(left.empty());
    const auto later = world.clock().ticks();
    CHECK(later > before);
    REQUIRE(world.travel("outd3.odm", 2, world.party()).ok());
    REQUIRE(left.size() == 1);
    CHECK(left[0].first == "oute3.odm");
    CHECK(left[0].second == later); // the days of the journey not passed yet
}
