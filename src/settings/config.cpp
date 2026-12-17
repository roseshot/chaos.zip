#include "settings/config.hpp"
#include "platform/instance.hpp"
#include <Windows.h>
#include <objbase.h>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>
namespace chaoszip::config {
namespace fs = std::filesystem;
namespace {
std::string read_bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("Cannot read configuration");
    std::string data(std::istreambuf_iterator<char>(file), {});
    if (file.bad())
        throw std::runtime_error("Cannot read configuration");
    return data;
}
std::wstring from_utf8(std::string_view text) {
    if (text.empty())
        return {};
    if (!std::in_range<int>(text.size()))
        throw std::length_error("Configuration exceeds Windows text API capacity");
    auto size = static_cast<int>(text.size());
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (!length)
        throw std::runtime_error("Invalid UTF-8 configuration");
    std::wstring result(length, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, result.data(), length) != length)
        throw std::runtime_error("Cannot decode configuration");
    return result;
}
std::string to_utf8(std::wstring_view text) {
    if (text.empty())
        return {};
    if (!std::in_range<int>(text.size()))
        throw std::length_error("Configuration exceeds Windows text API capacity");
    auto size = static_cast<int>(text.size());
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size, nullptr, 0, nullptr, nullptr);
    if (!length)
        throw std::runtime_error("Invalid Unicode configuration");
    std::string result(length, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size, result.data(), length, nullptr,
                            nullptr) != length)
        throw std::runtime_error("Cannot encode configuration");
    return result;
}
}
std::string serialize(const Settings& settings) {
    return std::string("[general]\nsingle_instance=") + (settings.single_instance ? "1\n" : "0\n") +
           "size_base=" + (settings.size_units == display::UnitSystem::si ? "1000\n" : "1024\n") +
           "language=" + std::string(i18n::tag(settings.language)) + "\n\n[appearance]\n" +
           to_utf8(appearance::serialize(settings.appearance)) + "\n[hotkeys]\n" + hotkeys::serialize(settings.hotkeys);
}
Settings parse(std::string_view text) {
    if (text.starts_with("\xef\xbb\xbf"))
        text.remove_prefix(3);
    // Validate the entire file, including sections not understood by this build.
    (void)from_utf8(text);
    enum class Section { unknown, general, appearance, hotkeys } section = Section::unknown;
    std::string appearanceText, hotkeyText;
    bool singleInstance = false;
    auto sizeUnits = display::UnitSystem::iec;
    auto language = i18n::Preference::system;
    while (!text.empty()) {
        auto end = text.find('\n');
        auto line = text.substr(0, end);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.starts_with('[')) {
            section = line == "[general]"      ? Section::general
                      : line == "[appearance]" ? Section::appearance
                      : line == "[hotkeys]"    ? Section::hotkeys
                                               : Section::unknown;
        } else if (!line.empty() && !line.starts_with(';') && !line.starts_with('#')) {
            if (section == Section::general) {
                if (line == "single_instance=1")
                    singleInstance = true;
                else if (line == "single_instance=0")
                    singleInstance = false;
                else if (line == "size_base=1000")
                    sizeUnits = display::UnitSystem::si;
                else if (line == "size_base=1024")
                    sizeUnits = display::UnitSystem::iec;
                else if (line.starts_with("language="))
                    language = i18n::parse_preference(line.substr(9));
            }
            auto* destination = section == Section::appearance ? &appearanceText
                                : section == Section::hotkeys  ? &hotkeyText
                                                               : nullptr;
            if (destination) {
                destination->append(line);
                destination->push_back('\n');
            }
        }
        if (end == text.npos)
            break;
        text.remove_prefix(end + 1);
    }
    return {appearance::parse(from_utf8(appearanceText)), hotkeys::parse(hotkeyText), singleInstance, sizeUnits,
            language};
}
Settings load(const fs::path& path) {
    if (!fs::exists(path))
        return {};
    return parse(read_bytes(path));
}
void save(const fs::path& path, const Settings& settings) {
    auto data = serialize(settings);
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))
        throw std::runtime_error("Cannot name configuration temporary file");
    wchar_t name[40]{};
    if (!StringFromGUID2(id, name, 40))
        throw std::runtime_error("Cannot name configuration temporary file");
    auto temp = path.parent_path() / (std::wstring(L".chaoszip-config-") + name + L".tmp");
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            DeleteFileW(path.c_str());
        }
    } cleanup{temp};
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    if (!file)
        throw std::runtime_error("Cannot write portable configuration");
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    file.close();
    if (!file)
        throw std::runtime_error("Cannot save portable configuration");
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING))
        throw std::runtime_error("Cannot publish portable configuration");
}
namespace {
template <class Change> Settings update_config(const fs::path& path, Change change) {
    auto name = L"Local\\" + instance::scope(fs::absolute(path).parent_path()) + L".config";
    struct Lock {
        HANDLE mutex{};
        bool owned{};
        ~Lock() {
            if (owned)
                ReleaseMutex(mutex);
            if (mutex)
                CloseHandle(mutex);
        }
    } lock{CreateMutexW(nullptr, FALSE, name.c_str())};
    if (!lock.mutex)
        throw std::runtime_error("Cannot synchronize configuration");
    auto status = WaitForSingleObject(lock.mutex, 5000);
    if (status != WAIT_OBJECT_0 && status != WAIT_ABANDONED)
        throw std::runtime_error("Configuration is busy");
    lock.owned = true;
    auto current = load(path);
    change(current);
    save(path, current);
    return current;
}
}
void save_section(const fs::path& path, const Settings& settings, Section section) {
    (void)update_config(path, [&](Settings& current) {
        switch (section) {
        case Section::general:
            current.single_instance = settings.single_instance;
            break;
        case Section::appearance:
            current.appearance = settings.appearance;
            break;
        case Section::hotkeys:
            current.hotkeys = settings.hotkeys;
            break;
        case Section::size_units:
            current.size_units = settings.size_units;
            break;
        case Section::language:
            current.language = settings.language;
            break;
        }
    });
}
bool toggle_single_instance(const fs::path& path) {
    return update_config(path, [](Settings& current) { current.single_instance = !current.single_instance; })
        .single_instance;
}

}
