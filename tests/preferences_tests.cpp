#include "settings/config.hpp"
#include "settings/session.hpp"
#include "model/size_text.hpp"
#include "platform/instance.hpp"
#include <Windows.h>
#include <winioctl.h>
#include <cstring>
#include <fstream>
#include <print>
#include <cstdio>
#include <array>
#include <format>
#include <source_location>
#include <algorithm>
#include <stdexcept>
#include <string_view>

#include "test_support.hpp"
namespace chaoszip::tests {
namespace fs = std::filesystem;
void preferences() {
    require(display::size_text(0) == L"0 B");
    require(display::size_text(1) == L"1 B");
    require(display::size_text(1023) == L"1023 B");
    require(display::size_text(1024) == L"1.0 KiB");
    require(display::size_text(1536) == L"1.5 KiB");
    require(display::size_text((1ull << 20) - 1) == L"1.0 MiB");
    require(display::size_text(1ull << 30) == L"1.0 GiB");
    require(display::size_text(100ull << 30) == L"100.0 GiB");
    require(display::size_text(1ull << 40) == L"1.0 TiB");
    require(display::size_text(1ull << 50) == L"1.0 PiB");
    require(display::size_text(1ull << 60) == L"1.0 EiB");
    require(display::size_text(UINT64_MAX) == L"16.0 EiB");
    require(display::size_detail(1536) == L"1.5 KiB (1536 bytes)");
    require(display::rate_text(1536.0) == L"1.5 KiB/s");
    require(display::rate_text(0.0) == L"0.0 B/s");
    require(display::rate_text(-1.0) == L"—");
    constexpr auto si = display::UnitSystem::si;
    require(display::size_text(999, si) == L"999 B");
    require(display::size_text(1000, si) == L"1.0 kB");
    require(display::size_text(1536, si) == L"1.5 kB");
    require(display::size_text(1048576, si) == L"1.0 MB");
    require(display::size_text(999999, si) == L"1.0 MB");
    require(display::size_text(UINT64_MAX, si) == L"18.4 EB");
    require(display::size_detail(1000, si) == L"1.0 kB (1000 bytes)");
    require(display::rate_text(1000.0, si) == L"1.0 kB/s");
    namespace hk = chaoszip::hotkeys;
    auto keys = hk::defaults();
    require(hk::valid(keys));
    require(hk::lookup(keys, {'O', hk::ctrl}) == hk::Action::open);
    require(hk::lookup(keys, {VK_RETURN, 0}) == hk::Action::activate);
    require(hk::lookup(keys, {'T', hk::ctrl}) == hk::Action::new_tab);
    require(hk::lookup(keys, {VK_TAB, hk::ctrl}) == hk::Action::next_tab);
    require(hk::lookup(keys, {VK_TAB, hk::ctrl | hk::shift}) == hk::Action::previous_tab);
    require(hk::lookup(keys, {'W', hk::ctrl | hk::shift}) == hk::Action::close_tab);
    require(!hk::valid(hk::Chord{VK_F4, hk::alt}));
    require(!hk::valid(hk::Chord{VK_CONTROL, 0}));
    require(hk::native_edit_key({'C', hk::ctrl}) && !hk::native_edit_key({'O', hk::ctrl}));
    auto keyIndex = [](hk::Action action) { return static_cast<size_t>(action); };
    keys[keyIndex(hk::Action::open)] = {'K', hk::ctrl | hk::shift};
    keys[keyIndex(hk::Action::copy_paths)] = {};
    require(hk::valid(keys) && !hk::lookup(keys, {'O', hk::ctrl}));
    require(hk::parse(hk::serialize(keys)) == keys);
    auto conflicting = keys;
    conflicting[keyIndex(hk::Action::create)] = keys[keyIndex(hk::Action::open)];
    require(!hk::valid(conflicting));
    require(hk::parse("open=78,1\n") == hk::defaults());
    require(hk::parse("open=999,1\n") == hk::defaults());
    namespace ap = chaoszip::appearance;
    auto prefs = ap::Preferences{};
    require(ap::valid(prefs));
    prefs.ui = L"Microsoft YaHei UI";
    prefs.list = L"Segoe UI";
    prefs.mono = L"Consolas";
    prefs.cjk = L"微软雅黑";
    prefs.ui_pt = 12;
    prefs.list_pt = 13;
    prefs.mono_pt = 14;
    prefs.cjk_pt = 15;
    prefs.scale = 125;
    prefs.theme = ap::Theme::dark;
    prefs.mode = ap::Mono::tabular;
    prefs.follow_text_scale = false;
    prefs.ligatures = true;
    require(ap::parse(ap::serialize(prefs)) == prefs);
    require(ap::parse(L"scale=0\n") == ap::Preferences{});
    require(ap::parse(L"future=value\n") == ap::Preferences{});
    auto ranges = ap::runs(L"A1中文e\u0301\U00020000.txt");
    require(ranges.size() == 7);
    require(ranges[0].script == ap::Script::latin && ranges[0].length == 1);
    require(ranges[1].script == ap::Script::digit && ranges[1].start == 1);
    require(ranges[2].script == ap::Script::cjk && ranges[2].length == 2);
    require(ranges[3].script == ap::Script::latin && ranges[3].length == 2);
    require(ranges[4].script == ap::Script::cjk && ranges[4].length == 2);
    namespace cfg = chaoszip::config;
    cfg::Settings settings{prefs, keys, true, si};
    require(cfg::parse("[general]\nsize_base=1000\n").size_units == si);
    require(cfg::parse("[general]\nsize_base=1024\n").size_units == display::UnitSystem::iec);
    require(!cfg::Settings{}.single_instance);
    require(cfg::parse("[general]\nsingle_instance=1\n").single_instance);
    require(!cfg::parse("[general]\nsingle_instance=0\n").single_instance);
    namespace inst = chaoszip::instance;
    inst::Request request{L"7z", {fs::path(L"C:\\sample folder\\中文.7z")}};
    require(inst::decode(inst::encode(request)) == request);
    require(inst::decode(inst::encode({})) == inst::Request{});
    require(!inst::decode(std::array{L'x'}));
    require(!inst::decode(std::array{L'\0', L'x', L'\0'}));
    require(inst::quote(L"a b") == L"\"a b\"");
    require(cfg::parse(cfg::serialize(settings)) == settings);
    require(cfg::parse("\xef\xbb\xbf" + cfg::serialize(settings)) == settings);
    require(cfg::parse(cfg::serialize(settings) + "\n[future]\nui=Other\nopen=78,1\n") == settings);
    require(cfg::parse("[appearance]\nscale=0\n[hotkeys]\n" + hk::serialize(keys)) ==
            cfg::Settings{ap::Preferences{}, keys});
    auto configRoot = fs::temp_directory_path() / (L"chaoszip-config-test-" + std::to_wstring(GetCurrentProcessId()));
    require(fs::create_directory(configRoot));
    struct ConfigCleanup {
        fs::path p;
        ~ConfigCleanup() {
            std::error_code ec;
            fs::remove_all(p, ec);
        }
    } configCleanup{configRoot};
    auto config = configRoot / cfg::filename;
    require(cfg::load(config) == cfg::Settings{} && !fs::exists(config));
    cfg::save(config, settings);
    require(cfg::load(config) == settings);
    auto stale = settings;
    stale.single_instance = false;
    stale.appearance.ui_pt = 19;
    cfg::save_section(config, stale, cfg::Section::appearance);
    require(cfg::load(config).single_instance && cfg::load(config).appearance.ui_pt == 19);
    stale.size_units = display::UnitSystem::iec;
    cfg::save_section(config, stale, cfg::Section::size_units);
    auto merged = cfg::load(config);
    require(merged.single_instance && merged.appearance.ui_pt == 19 && merged.hotkeys == keys &&
            merged.size_units == display::UnitSystem::iec);
    cfg::save(config, settings);
    settings.appearance.ui_pt = 18;
    cfg::save(config, settings);
    require(cfg::load(config).hotkeys == keys);
    settings.hotkeys = hk::defaults();
    cfg::save(config, settings);
    require(cfg::load(config).appearance.ui_pt == 18);
    require(std::distance(fs::directory_iterator(configRoot), fs::directory_iterator{}) == 1);
    fs::remove(config);
    require(cfg::load(config) == cfg::Settings{} && !fs::exists(config));
    cfg::save(config, cfg::Settings{});
    require(cfg::load(config) == cfg::Settings{});
    require(std::distance(fs::directory_iterator(configRoot), fs::directory_iterator{}) == 1);
    // A failed save must not destroy the current configuration.
    auto invalidSettings = settings;
    invalidSettings.appearance.ui_pt = 0;
    bool saveRejected = false;
    try {
        cfg::save(config, invalidSettings);
    } catch (...) {
        saveRejected = true;
    }
    require(saveRejected && cfg::load(config) == cfg::Settings{});
    require(std::distance(fs::directory_iterator(configRoot), fs::directory_iterator{}) == 1);
    cfg::Session first, second;
    first.open(config);
    second.open(config);
    require(!first.load_failed() && first.values() == cfg::Settings{});
    require(first.toggle_single_instance());
    require(second.toggle_size_units());
    require(cfg::load(config).single_instance && cfg::load(config).size_units == si);
    auto newAppearance = prefs;
    newAppearance.ui_pt = 21;
    require(first.set_appearance(newAppearance));
    require(second.set_hotkeys(keys));
    auto combined = cfg::load(config);
    require(combined.appearance == newAppearance && combined.hotkeys == keys && combined.single_instance &&
            combined.size_units == si);
    require(first.set_language(i18n::Preference::zh_hant));
    require(second.toggle_size_units());
    require(cfg::load(config).language == i18n::Preference::zh_hant);
    require(cfg::parse(cfg::serialize(cfg::load(config))).language == i18n::Preference::zh_hant);
    require(cfg::parse("[general]\nlanguage=invalid\n").language == i18n::Preference::system);
    require(!second.toggle_single_instance()); // Read latest disk preference.
    require(!cfg::load(config).single_instance);
    cfg::Session unsaved;
    unsaved.open(configRoot / L"missing" / cfg::filename);
    require(!unsaved.toggle_size_units() && unsaved.values().size_units == si);
    require(!unsaved.set_appearance(newAppearance) && unsaved.values().appearance == newAppearance);
}

}
