#include "config.hpp"
#include <Windows.h>
#include <objbase.h>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>
namespace chaoszip::config {
namespace fs=std::filesystem;
namespace {
std::string read_bytes(const fs::path& path){
    std::ifstream file(path,std::ios::binary);
    if(!file)throw std::runtime_error("Cannot read configuration");
    std::string data(std::istreambuf_iterator<char>(file),{});
    if(file.bad())throw std::runtime_error("Cannot read configuration");
    return data;
}
std::wstring from_utf8(std::string_view text){
    if(text.empty())return {};
    if(!std::in_range<int>(text.size()))throw std::length_error("Configuration exceeds Windows text API capacity");
    auto size=static_cast<int>(text.size());
    int length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),size,nullptr,0);
    if(!length)throw std::runtime_error("Invalid UTF-8 configuration");
    std::wstring result(length,L'\0');
    if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),size,result.data(),length)!=length)
        throw std::runtime_error("Cannot decode configuration");
    return result;
}
std::string to_utf8(std::wstring_view text){
    if(text.empty())return {};
    if(!std::in_range<int>(text.size()))throw std::length_error("Configuration exceeds Windows text API capacity");
    auto size=static_cast<int>(text.size());
    int length=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),size,nullptr,0,nullptr,nullptr);
    if(!length)throw std::runtime_error("Invalid Unicode configuration");
    std::string result(length,'\0');
    if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),size,result.data(),length,nullptr,nullptr)!=length)
        throw std::runtime_error("Cannot encode configuration");
    return result;
}
std::wstring legacy_utf16(std::string_view bytes){
    if(bytes.size()<2||bytes.size()%2||static_cast<unsigned char>(bytes[0])!=0xff||static_cast<unsigned char>(bytes[1])!=0xfe)
        throw std::runtime_error("Invalid legacy appearance configuration");
    std::wstring text;
    text.reserve(bytes.size()/2-1);
    for(size_t i=2;i<bytes.size();i+=2)
        text+=static_cast<wchar_t>(static_cast<unsigned char>(bytes[i])|(static_cast<unsigned>(static_cast<unsigned char>(bytes[i+1]))<<8));
    return text;
}
template<class String> String normalized_lines(std::basic_string_view<typename String::value_type> input){
    String result;
    for(size_t i=0;i<input.size();++i){
        if(input[i]=='\r'&&i+1<input.size()&&input[i+1]=='\n')continue;
        result+=input[i];
    }
    return result;
}
}
std::string serialize(const Settings& settings){
    return "[appearance]\n"+to_utf8(appearance::serialize(settings.appearance))+
        "\n[hotkeys]\n"+hotkeys::serialize(settings.hotkeys);
}
Settings parse(std::string_view text){
    if(text.starts_with("\xef\xbb\xbf"))text.remove_prefix(3);
    // Validate the entire file, including sections not understood by this build.
    (void)from_utf8(text);
    enum class Section { unknown,appearance,hotkeys } section=Section::unknown;
    std::string appearanceText,hotkeyText;
    while(!text.empty()){
        auto end=text.find('\n');auto line=text.substr(0,end);
        if(!line.empty()&&line.back()=='\r')line.remove_suffix(1);
        if(line.starts_with('[')){
            section=line=="[appearance]"?Section::appearance:line=="[hotkeys]"?Section::hotkeys:Section::unknown;
        }else if(!line.empty()&&!line.starts_with(';')&&!line.starts_with('#')){
            auto* destination=section==Section::appearance?&appearanceText:section==Section::hotkeys?&hotkeyText:nullptr;
            if(destination){destination->append(line);destination->push_back('\n');}
        }
        if(end==text.npos)break;
        text.remove_prefix(end+1);
    }
    return {appearance::parse(from_utf8(appearanceText)),hotkeys::parse(hotkeyText)};
}
Settings load(const fs::path& path){
    if(!fs::exists(path))return {};
    return parse(read_bytes(path));
}
namespace {
void publish(const fs::path& path,const Settings& settings,bool replace){
    auto data=serialize(settings);
    GUID id{};if(FAILED(CoCreateGuid(&id)))throw std::runtime_error("Cannot name configuration temporary file");
    wchar_t name[40]{};if(!StringFromGUID2(id,name,40))throw std::runtime_error("Cannot name configuration temporary file");
    auto temp=path.parent_path()/(std::wstring(L".chaoszip-config-")+name+L".tmp");
    struct Cleanup{fs::path path;~Cleanup(){DeleteFileW(path.c_str());}} cleanup{temp};
    std::ofstream file(temp,std::ios::binary|std::ios::trunc);
    if(!file)throw std::runtime_error("Cannot write portable configuration");
    file.write(data.data(),static_cast<std::streamsize>(data.size()));file.close();
    if(!file)throw std::runtime_error("Cannot save portable configuration");
    if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0)))
        throw std::runtime_error("Cannot publish portable configuration");
}
}
void save(const fs::path& path,const Settings& settings){publish(path,settings,true);}
LoadResult load_or_migrate(const fs::path& path){
    if(fs::exists(path))return {load(path),false};
    LoadResult result;
    auto oldAppearance=path.parent_path()/L"chaoszip.appearance.ini";
    auto oldHotkeys=path.parent_path()/L"chaoszip.hotkeys.ini";
    bool appearanceExists=fs::exists(oldAppearance),hotkeysExist=fs::exists(oldHotkeys);
    if(!appearanceExists&&!hotkeysExist)return result;
    bool appearanceRecognized=false,hotkeysRecognized=false;
    bool imported=false;
    std::string appearanceBytes,hotkeyBytes;
    // Keep altered or malformed legacy files, even if some known settings can
    // be imported. Remove only canonical files generated by older versions.
    if(appearanceExists)try{
        appearanceBytes=read_bytes(oldAppearance);
        auto text=legacy_utf16(appearanceBytes);
        result.settings.appearance=appearance::parse(text);
        appearanceRecognized=normalized_lines<std::wstring>(text)==appearance::serialize(result.settings.appearance);
        imported=true;
    }catch(...){result.migration_incomplete=true;}
    if(hotkeysExist)try{
        hotkeyBytes=read_bytes(oldHotkeys);
        const auto& text=hotkeyBytes;
        result.settings.hotkeys=hotkeys::parse(text);
        hotkeysRecognized=normalized_lines<std::string>(text)==hotkeys::serialize(result.settings.hotkeys);
        imported=true;
    }catch(...){result.migration_incomplete=true;}
    result.migration_incomplete|=(appearanceExists&&!appearanceRecognized)||(hotkeysExist&&!hotkeysRecognized);
    if(!imported)return result;
    try{
        // A second launch could have created the unified config during migration.
        // Never intentionally overwrite a config that has appeared since loading.
        if(fs::exists(path))return {load(path),true};
        publish(path,result.settings,false);
        if(load(path)!=result.settings)throw std::runtime_error("Migration verification failed");
    }catch(...){
        result.migration_incomplete=true;
        try{if(fs::exists(path))result.settings=load(path);}catch(...){}
        return result;
    }
    auto cleanup=[&](bool recognized,const fs::path& legacy,const std::string& original){
        if(!recognized)return;
        try{
            if(read_bytes(legacy)!=original || !DeleteFileW(legacy.c_str()))result.migration_incomplete=true;
        }catch(...){result.migration_incomplete=true;}
    };
    cleanup(appearanceRecognized,oldAppearance,appearanceBytes);
    cleanup(hotkeysRecognized,oldHotkeys,hotkeyBytes);
    return result;
}
}
