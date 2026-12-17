#include "appearance.hpp"
#include <Windows.h>
#include <objbase.h>
#include <algorithm>
#include <climits>
#include <format>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>
namespace chaoszip::appearance {
namespace {
Script script(uint32_t c){
    if(c>=L'0'&&c<=L'9')return Script::digit;
    if((c>=L'A'&&c<=L'Z')||(c>=L'a'&&c<=L'z')||(c>=0x00c0&&c<=0x024f&&c!=0xd7&&c!=0xf7)||(c>=0x1e00&&c<=0x1eff))return Script::latin;
    if((c>=0x2e80&&c<=0x9fff)||(c>=0xac00&&c<=0xd7af)||(c>=0x1100&&c<=0x11ff)||(c>=0xf900&&c<=0xfaff)||(c>=0x20000&&c<=0x323af))return Script::cjk;
    return Script::base;
}
bool clean(std::wstring_view s){return s.find_first_of(L"\r\n")==s.npos && s.find(L'\0')==s.npos;}
unsigned number(std::wstring_view s,unsigned fallback){
    if(s.empty()||s.size()>10)return fallback;
    unsigned long long result=0;
    for(auto c:s){if(c<L'0'||c>L'9')return fallback;result=result*10+(c-L'0');}
    return result<=UINT_MAX?static_cast<unsigned>(result):fallback;
}
}
std::vector<Run> runs(std::wstring_view s){
    std::vector<Run> result;
    if(s.size()>UINT32_MAX)throw std::length_error("Text exceeds DirectWrite range");
    for(uint32_t i=0;i<s.size();){
        uint32_t code=s[i],length=1;
        if(code>=0xd800&&code<=0xdbff&&i+1<s.size()&&s[i+1]>=0xdc00&&s[i+1]<=0xdfff){
            code=0x10000+((code-0xd800)<<10)+(s[i+1]-0xdc00);length=2;
        }
        auto kind=script(code);
        // Keep combining marks and variation selectors attached to their base.
        if(!result.empty()&&((code>=0x0300&&code<=0x036f)||(code>=0xfe00&&code<=0xfe0f)||(code>=0xe0100&&code<=0xe01ef)))kind=result.back().script;
        if(!result.empty()&&result.back().script==kind)result.back().length+=length;
        else result.push_back({i,length,kind});
        i+=length;
    }
    return result;
}
bool valid(const Preferences& p) noexcept{
    // Layout guardrails for usable native controls, not archive resource limits.
    auto pt=[](unsigned n){return n>=6&&n<=72;};
    return !p.ui.empty()&&!p.mono.empty()&&clean(p.ui)&&clean(p.list)&&clean(p.mono)&&clean(p.cjk)&&
        pt(p.ui_pt)&&pt(p.list_pt)&&pt(p.mono_pt)&&pt(p.cjk_pt)&&p.scale>=50&&p.scale<=300&&
        static_cast<unsigned>(p.theme)<=2&&static_cast<unsigned>(p.mode)<=2;
}
std::wstring serialize(const Preferences& p){
    if(!valid(p))throw std::invalid_argument("Invalid appearance preferences");
    return std::format(L"ui={}\nlist={}\nmono={}\ncjk={}\nui_pt={}\nlist_pt={}\nmono_pt={}\ncjk_pt={}\nscale={}\ntheme={}\nmode={}\nfollow={}\nligatures={}\n",
        p.ui,p.list,p.mono,p.cjk,p.ui_pt,p.list_pt,p.mono_pt,p.cjk_pt,p.scale,static_cast<unsigned>(p.theme),static_cast<unsigned>(p.mode),p.follow_text_scale?1:0,p.ligatures?1:0);
}
Preferences parse(std::wstring_view text){
    Preferences p;
    while(!text.empty()){
        auto end=text.find(L'\n');auto line=text.substr(0,end);
        if(!line.empty()&&line.back()==L'\r')line.remove_suffix(1);
        auto equal=line.find(L'=');
        if(equal!=line.npos){
            auto key=line.substr(0,equal),value=line.substr(equal+1);
            if(key==L"ui")p.ui=value;else if(key==L"list")p.list=value;
            else if(key==L"mono")p.mono=value;else if(key==L"cjk")p.cjk=value;
            else if(key==L"ui_pt")p.ui_pt=number(value,p.ui_pt);else if(key==L"list_pt")p.list_pt=number(value,p.list_pt);
            else if(key==L"mono_pt")p.mono_pt=number(value,p.mono_pt);else if(key==L"cjk_pt")p.cjk_pt=number(value,p.cjk_pt);
            else if(key==L"scale")p.scale=number(value,p.scale);
            else if(key==L"theme")p.theme=static_cast<Theme>(number(value,0));
            else if(key==L"mode")p.mode=static_cast<Mono>(number(value,2));
            else if(key==L"follow")p.follow_text_scale=number(value,1)!=0;
            else if(key==L"ligatures")p.ligatures=number(value,0)!=0;
        }
        if(end==text.npos)break;text.remove_prefix(end+1);
    }
    return valid(p)?p:Preferences{};
}
Preferences load(const std::filesystem::path& path){
    std::ifstream file(path,std::ios::binary);
    if(!file)return {};
    std::string bytes(std::istreambuf_iterator<char>(file),{});
    if(bytes.size()<2||bytes.size()%2||static_cast<unsigned char>(bytes[0])!=0xff||static_cast<unsigned char>(bytes[1])!=0xfe)return {};
    std::wstring text;
    for(size_t i=2;i<bytes.size();i+=2)text+=static_cast<wchar_t>(static_cast<unsigned char>(bytes[i])|(static_cast<unsigned>(static_cast<unsigned char>(bytes[i+1]))<<8));
    return parse(text);
}
void save(const std::filesystem::path& path,const Preferences& p){
    auto text=serialize(p);
    GUID id{};if(FAILED(CoCreateGuid(&id)))throw std::runtime_error("Cannot name settings temporary file");
    wchar_t name[40]{};if(!StringFromGUID2(id,name,40))throw std::runtime_error("Cannot name settings temporary file");
    auto temp=path.parent_path()/(std::wstring(L".chaoszip-settings-")+name+L".tmp");
    struct Cleanup{std::filesystem::path path;~Cleanup(){DeleteFileW(path.c_str());}} cleanup{temp};
    std::ofstream file(temp,std::ios::binary|std::ios::trunc);
    if(!file)throw std::runtime_error("Cannot write portable appearance settings");
    constexpr char bom[]={static_cast<char>(0xff),static_cast<char>(0xfe)};
    file.write(bom,2);
    for(auto c:text){const char pair[]={static_cast<char>(c&255),static_cast<char>((c>>8)&255)};file.write(pair,2);}
    file.close();if(!file)throw std::runtime_error("Cannot save appearance settings");
    if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot publish appearance settings");
}
}
