#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
namespace chaoszip::appearance {
enum class Theme { system, light, dark };
enum class Mono { proportional, tabular, latin };
struct Preferences {
    std::wstring ui=L"Segoe UI Variable", list=L"", mono=L"Cascadia Mono", cjk=L"";
    unsigned ui_pt=10,list_pt=10,mono_pt=10,cjk_pt=10,scale=100;
    Theme theme=Theme::system;
    Mono mode=Mono::latin;
    bool follow_text_scale=true,ligatures=false;
    bool operator==(const Preferences&)const=default;
};
enum class Script { base, digit, latin, cjk };
struct Run {uint32_t start,length;Script script;};
[[nodiscard]] std::vector<Run> runs(std::wstring_view);
[[nodiscard]] bool valid(const Preferences&) noexcept;
[[nodiscard]] std::wstring serialize(const Preferences&);
[[nodiscard]] Preferences parse(std::wstring_view);
[[nodiscard]] Preferences load(const std::filesystem::path&);
void save(const std::filesystem::path&,const Preferences&);
}
