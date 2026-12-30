#include "mm6r/app/music_player.h"
#include "mm6r/app/title_flow.h"
#include "mm6r/app/title_screens.h"
#include "mm6r/assets/asset_catalog.h"
#include "mm6r/audio/mixer.h"
#include "mm6r/rules/music.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "support/lod_builder.h"
#include "support/object_tables.h"
#include "support/silent_wave.h"
#include "support/temp_dir.h"

using mm6r::Vec2;
using mm6r::app::TitleFlow;
using mm6r::test::LodBuilder;

namespace {

// A game's folder with the tables AssetCatalog asks for, all empty, and no
// picture: the screens open without a renderer.
void writeEmptyGame(const mm6r::test::TempDir& dir) {
    const auto table = [](std::string_view name, const std::vector<std::byte>& bytes) {
        auto entry = LodBuilder::headerEntry(name, 0, static_cast<std::uint32_t>(bytes.size()), 0, 0, 0, 0);
        entry.insert(entry.end(), bytes.begin(), bytes.end());
        return entry;
    };
    dir.write("Data/icons.lod",
              LodBuilder("MMVI", "Icons")
                  .directory("icons")
                  .entry("dsft.bin", table("dsft.bin", mm6r::test::spriteFrameTable({})))
                  .entry("dtft.bin", table("dtft.bin", std::vector<std::byte>(4)))
                  .entry("dtile.bin", table("dtile.bin", mm6r::test::tileTable({})))
                  .entry("ddeclist.bin", table("ddeclist.bin", mm6r::test::decorationList({})))
                  .entry("dmonlist.bin", table("dmonlist.bin", mm6r::test::monsterList({})))
                  .build());
    dir.write("Data/bitmaps.lod", LodBuilder("MMVI", "Bitmaps").directory("bitmaps").build());
    dir.write("Data/sprites.lod", LodBuilder("MMVI", "Sprites").directory("sprites08").build());
    dir.write("Data/games.lod", LodBuilder("GameMMVI", "Maps").directory("maps").build());
}

} // namespace

TEST_CASE("the title's layout: the exe's videos, buttons and story window") {
    std::ifstream in(std::filesystem::path(MM6R_UI_DIR) / "title.json", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto layout = mm6r::app::parseTitleLayout(text, "title.json");
    REQUIRE(layout.ok());
    const auto& title = layout.value();
    REQUIRE(title.intro.size() == 3);
    CHECK(title.intro[2] == "MM6Intro");
    CHECK(title.titleButtons[0].position == Vec2(482.0f, 9.0f));
    CHECK(title.titleButtons[0].key == mm6r::platform::Key::N);
    CHECK_FALSE(title.titleButtons[3].key.has_value());
    CHECK(title.titleButtons[3].contains(Vec2(500.0f, 210.0f)));
    CHECK_FALSE(title.titleButtons[3].contains(Vec2(500.0f, 240.0f)));
    CHECK(title.hoverLetters.size() == 4);
    CHECK(title.segueButtons[1].key == mm6r::platform::Key::Q);
    CHECK(title.segueButtons[1].pressed == "quick_dn");
    CHECK(title.storySound == 999);
    CHECK(title.colour == 0xECE69CFFU);
    CHECK(title.windowSize == Vec2(512.0f, 320.0f));
    CHECK_FALSE(mm6r::app::parseTitleLayout("{}", "a.json").ok());
}

TEST_CASE("the lit button's frames go there and back, a step each") {
    CHECK(mm6r::app::hoverFrame(0.0, 0.05, 7) == 0);
    CHECK(mm6r::app::hoverFrame(0.051, 0.05, 7) == 1);
    CHECK(mm6r::app::hoverFrame(0.301, 0.05, 7) == 6);
    CHECK(mm6r::app::hoverFrame(0.351, 0.05, 7) == 5);
    CHECK(mm6r::app::hoverFrame(0.601, 0.05, 7) == 0);
    CHECK(mm6r::app::hoverFrame(0.651, 0.05, 7) == 1);
}

TEST_CASE("the story waits, then scrolls a pixel a step, to its end") {
    CHECK(mm6r::app::scrolled(28.9, 29.0, 0.05, 580) == 0);
    CHECK(mm6r::app::scrolled(29.0, 29.0, 0.05, 580) == 1);
    CHECK(mm6r::app::scrolled(29.051, 29.0, 0.05, 580) == 2);
    CHECK(mm6r::app::scrolled(1000.0, 29.0, 0.05, 580) == 580);
}

TEST_CASE("the screens before the game: intro, title, segue, and what comes of them") {
    TitleFlow flow(3);
    CHECK(flow.stage() == TitleFlow::Stage::Intro);
    flow.videoEnded();
    CHECK(flow.video() == 1);
    // Escape skips the rest of the intro.
    flow.escape();
    CHECK(flow.stage() == TitleFlow::Stage::Title);
    flow.escape();
    CHECK(flow.stage() == TitleFlow::Stage::Title);
    // Load opens the Load window; Escape there is back to the title.
    flow.choose(TitleFlow::Choice::Load);
    CHECK(flow.stage() == TitleFlow::Stage::Load);
    flow.escape();
    CHECK(flow.stage() == TitleFlow::Stage::Title);
    flow.choose(TitleFlow::Choice::Credits);
    CHECK(flow.stage() == TitleFlow::Stage::Credits);
    flow.videoEnded();
    CHECK(flow.stage() == TitleFlow::Stage::Title);
    flow.choose(TitleFlow::Choice::New);
    CHECK(flow.stage() == TitleFlow::Stage::Segue);
    flow.escape();
    CHECK(flow.stage() == TitleFlow::Stage::Title);
    flow.choose(TitleFlow::Choice::New);
    flow.start(TitleFlow::Start::QuickStart);
    CHECK(flow.stage() == TitleFlow::Stage::Done);
    CHECK(flow.outcome() == TitleFlow::Outcome::QuickStart);

    TitleFlow none(0);
    CHECK(none.stage() == TitleFlow::Stage::Title);
    none.choose(TitleFlow::Choice::Exit);
    CHECK(none.stage() == TitleFlow::Stage::Done);
    CHECK(none.outcome() == TitleFlow::Outcome::Quit);

    TitleFlow played(1);
    played.videoEnded();
    CHECK(played.stage() == TitleFlow::Stage::Title);
}

TEST_CASE("the title plays its track each time it is come to, the new game's story its own and its sound") {
    const mm6r::test::TempDir dir;
    writeEmptyGame(dir);
    const auto catalog = mm6r::assets::AssetCatalog::open(dir.path());
    REQUIRE(catalog.ok());
    std::ifstream in(std::filesystem::path(MM6R_UI_DIR) / "title.json", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto layout = mm6r::app::parseTitleLayout(text, "title.json");
    REQUIRE(layout.ok());
    constexpr int kMap = 4;
    mm6r::rules::MusicRules rules;
    rules.titleTrack = 13;
    rules.storyTrack = 10;
    for (const int track : {kMap, rules.storyTrack, rules.titleTrack}) {
        mm6r::test::writeWave(dir.path() / (std::to_string(track) + ".wav"));
    }
    const auto mixer = mm6r::audio::Mixer::open(true);
    REQUIRE(mixer != nullptr);
    mm6r::app::MusicPlayer music(mixer.get(), dir.path(), rules);
    std::ifstream wave(dir.path() / "4.wav", std::ios::binary);
    const std::string sound{std::istreambuf_iterator<char>(wave), std::istreambuf_iterator<char>()};
    const auto* bytes = reinterpret_cast<const std::byte*>(sound.data());
    const auto storySound = std::make_shared<const std::vector<std::byte>>(bytes, bytes + sound.size());
    const mm6r::app::TitleSetup setup{
        .layout = layout.value(), .mixer = mixer.get(), .storySound = storySound, .music = &music};
    // Come to again from the story, then from a map.
    for (const int before : {rules.storyTrack, kMap}) {
        CAPTURE(before);
        music.play(before);
        const auto title = mm6r::app::TitleScreens::open(catalog.value(), setup, /*intro=*/false);
        CHECK(title->flow().stage() == TitleFlow::Stage::Title);
        CHECK(music.track() == rules.titleTrack);
        CHECK(mixer->playing() == 0);
        mm6r::platform::Event event;
        event.type = mm6r::platform::Event::Type::KeyDown;
        event.key = mm6r::platform::Key::N;
        CHECK(title->handle(event, {}));
        CHECK(title->flow().stage() == TitleFlow::Stage::Segue);
        CHECK(music.track() == rules.storyTrack);
        CHECK(mixer->playing() == 1);
    }
}
