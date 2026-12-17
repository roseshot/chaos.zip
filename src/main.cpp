#include "archive.hpp"
#include "browser.hpp"
#include "dialogs.h"
#include <Windows.h>
#include <windowsx.h>
#include <cstring>
#include <CommCtrl.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winternl.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <thread>
#include <mutex>
#include <stdexcept>
#include <format>
#include <array>
#include <utility>
#include <chrono>
#include <limits>
#include <cmath>

using Microsoft::WRL::ComPtr;
using namespace chaoszip;
namespace {
enum {Open=100,Create,Add,Remove,Extract,Test,Cancel,Entries,Status,PreviousPage,NextPage,Up,Address,Search,Refresh,CloseArchive,Rename,NewFolder,ExtractSelected,ExtractAll,SelectAll,CopyPaths,Properties,EnterFolder,ExitApp,OpenEntry,OpenNested};
struct Revision {
    uintmax_t size{};
    fs::file_time_type modified{};
    auto operator==(const Revision&)const -> bool = default;
};
Revision revision(const fs::path& path){return {fs::file_size(path),fs::last_write_time(path)};}
void check_revision(const fs::path& path,const Revision& expected){
    if(revision(path)!=expected)throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
}
struct ParentArchive {fs::path path;std::wstring format,directory,query;};
struct TemporaryDirectory {
    fs::path path;
    explicit TemporaryDirectory(fs::path value):path(std::move(value)){}
    TemporaryDirectory(const TemporaryDirectory&)=delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&)=delete;
    ~TemporaryDirectory(){if(!path.empty()){std::error_code ec;fs::remove_all(path,ec);}}
};
struct State {
    HWND hwnd{},list{},status{},previous{},next{},up{},address{},search{},meter{},metrics{};
    HMENU menu{};
    std::array<HWND,7> buttons{};
    UINT dpi=96;bool dark=false,busy=false,done=false,closing=false;
    fs::path current,pendingPath;
    std::vector<ParentArchive> parents;
    std::vector<std::unique_ptr<TemporaryDirectory>> nestedTemps;
    std::unique_ptr<TemporaryDirectory> pendingTemp;
    fs::path pendingExternal;
    enum class Transition { none, normal, nested, parent } transition=Transition::none;
    std::vector<Entry> entries,pending;
    std::vector<BrowserRow> rows,pendingRows;
    bool pendingView=false;
    std::wstring viewDirectory,viewQuery;
    int viewSort=0;bool viewDescending=false;
    std::chrono::steady_clock::time_point sampled{};
    uint64_t previousRead{},previousWrite{},previousDone{};
    Phase previousPhase=Phase::idle;
    ProgressUnit previousUnit=ProgressUnit::unknown;
    double readRate{},writeRate{},workRate{};
    std::wstring directory,query;
    int sortColumn=0;bool descending=false,resetting=false,pendingReady=false;
    Revision currentRevision{},pendingRevision{};
    std::wstring currentFormat,pendingFormat;
    std::wstring message=L"Open an archive or create a new one.";
    std::wstring error;
    Progress progress;
    std::jthread worker;
    std::mutex lock;
    size_t pageStart=0;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTextFormat> title,subtitle;
    int px(int n)const{return MulDiv(n,dpi,96);}
    COLORREF fg()const{return dark?RGB(238,238,238):RGB(28,28,28);}
    COLORREF bg()const{return dark?RGB(32,32,32):RGB(243,243,243);}
    COLORREF panel()const{return dark?RGB(40,40,40):RGB(255,255,255);}
};
std::wstring wide(const char* s){
    int n=MultiByteToWideChar(CP_UTF8,0,s,-1,nullptr,0);
    if(n<=0)return L"Operation failed";
    std::wstring w(n,L'\0');MultiByteToWideChar(CP_UTF8,0,s,-1,w.data(),n);w.pop_back();return w;
}
bool supported(){
    using Fn=LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    auto fn=reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion"));
    RTL_OSVERSIONINFOW v{};v.dwOSVersionInfoSize=sizeof(v);
    return fn && fn(&v)==0 && v.dwMajorVersion>=10 && v.dwBuildNumber>=26200;
}
void theme(State& s){
    HIGHCONTRASTW hc{sizeof(hc)};SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0);
    try{auto color=winrt::Windows::UI::ViewManagement::UISettings().GetColorValue(winrt::Windows::UI::ViewManagement::UIColorType::Background);s.dark=color.R+color.G+color.B<384;}catch(...){s.dark=false;}
    if(hc.dwFlags&HCF_HIGHCONTRASTON)s.dark=GetRValue(GetSysColor(COLOR_WINDOW))<128;
    BOOL dark=s.dark;DwmSetWindowAttribute(s.hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner=DWMWCP_ROUND;DwmSetWindowAttribute(s.hwnd,DWMWA_WINDOW_CORNER_PREFERENCE,&corner,sizeof(corner));
    DWM_SYSTEMBACKDROP_TYPE mica=DWMSBT_MAINWINDOW;DwmSetWindowAttribute(s.hwnd,DWMWA_SYSTEMBACKDROP_TYPE,&mica,sizeof(mica));
    ListView_SetBkColor(s.list,s.panel());ListView_SetTextBkColor(s.list,s.panel());ListView_SetTextColor(s.list,s.fg());
    InvalidateRect(s.hwnd,nullptr,TRUE);InvalidateRect(s.list,nullptr,TRUE);
}
void layout(State& s){
    RECT r{};GetClientRect(s.hwnd,&r);int w=r.right,h=r.bottom,margin=s.px(20);
    int buttonWidth=std::max(s.px(82),(w-2*margin-6*s.px(8))/7);
    for(int i=0;i<7;++i)MoveWindow(s.buttons[i],margin+i*(buttonWidth+s.px(8)),s.px(86),buttonWidth,s.px(34),TRUE);
    int searchWidth=s.px(220);
    MoveWindow(s.up,margin,s.px(132),s.px(60),s.px(30),TRUE);
    MoveWindow(s.address,margin+s.px(70),s.px(132),std::max(1,w-2*margin-s.px(80)-searchWidth),s.px(30),TRUE);
    MoveWindow(s.search,w-margin-searchWidth,s.px(132),searchWidth,s.px(30),TRUE);
    MoveWindow(s.list,margin,s.px(174),std::max(1,w-2*margin),std::max(1,h-s.px(252)),TRUE);
    MoveWindow(s.meter,margin,std::max(0,h-s.px(71)),std::max(1,w-2*margin),s.px(5),TRUE);
    MoveWindow(s.metrics,margin,std::max(0,h-s.px(62)),std::max(1,w-2*margin),s.px(24),TRUE);
    MoveWindow(s.status,margin,std::max(0,h-s.px(35)),std::max(1,w-2*margin-s.px(144)),s.px(26),TRUE);
    MoveWindow(s.previous,w-margin-s.px(140),std::max(0,h-s.px(35)),s.px(66),s.px(26),TRUE);
    MoveWindow(s.next,w-margin-s.px(70),std::max(0,h-s.px(35)),s.px(66),s.px(26),TRUE);
    ListView_SetColumnWidth(s.list,0,std::max(s.px(150),w-2*margin-s.px(420)));
    ListView_SetColumnWidth(s.list,1,s.px(125));ListView_SetColumnWidth(s.list,2,s.px(75));ListView_SetColumnWidth(s.list,3,s.px(125));ListView_SetColumnWidth(s.list,4,s.px(90));
    if(s.target)s.target->Resize(D2D1::SizeU(std::max(1,w),std::max(1,h)));
    InvalidateRect(s.hwnd,nullptr,FALSE);
}
void paint(State& s){
    PAINTSTRUCT ps{};BeginPaint(s.hwnd,&ps);RECT r{};GetClientRect(s.hwnd,&r);
    if(!s.target && s.factory){
        s.factory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),D2D1::HwndRenderTargetProperties(s.hwnd,D2D1::SizeU(std::max(1L,r.right),std::max(1L,r.bottom))),s.target.GetAddressOf());
        if(s.target)s.target->SetDpi(static_cast<float>(s.dpi),static_cast<float>(s.dpi));
    }
    if(s.target){
        auto t=s.target.Get();t->BeginDraw();
        t->Clear(s.dark?D2D1::ColorF(0x202020):D2D1::ColorF(0xF3F3F3));
        ComPtr<ID2D1SolidColorBrush> brush;
        t->CreateSolidColorBrush(s.dark?D2D1::ColorF(0xEEEEEE):D2D1::ColorF(0x202020),brush.GetAddressOf());
        if(brush && s.title && s.subtitle){
            const auto width=t->GetSize().width;
            t->DrawText(L"chaos.zip",9,s.title.Get(),D2D1::RectF(20,12,width-20,48),brush.Get());
            brush->SetColor(s.dark?D2D1::ColorF(0xB5B5B5):D2D1::ColorF(0x555555));
            auto line=s.current.empty()?std::wstring(L"Native archive manager"):s.current.wstring();
            if(!s.parents.empty())line=std::format(L"{}  >  {}  (nested, read-only)",s.parents.front().path.filename().wstring(),s.current.filename().wstring());
            t->DrawTextW(line.c_str(),static_cast<UINT32>(line.size()),s.subtitle.Get(),D2D1::RectF(20,50,width-20,78),brush.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if(t->EndDraw()==D2DERR_RECREATE_TARGET)s.target.Reset();
    }else FillRect(ps.hdc,&ps.rcPaint,GetSysColorBrush(COLOR_WINDOW));
    EndPaint(s.hwnd,&ps);
}
std::vector<fs::path> select_files(HWND hwnd,bool multi,bool folder=false){
    ComPtr<IFileOpenDialog> d;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(d.GetAddressOf()))))return {};
    FILEOPENDIALOGOPTIONS o{};d->GetOptions(&o);d->SetOptions(o|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|(folder?FOS_PICKFOLDERS:FOS_FILEMUSTEXIST)|(multi?FOS_ALLOWMULTISELECT:0));
    if(FAILED(d->Show(hwnd)))return {};
    ComPtr<IShellItemArray> a;if(FAILED(d->GetResults(a.GetAddressOf())))return {};
    DWORD n{};a->GetCount(&n);std::vector<fs::path> paths;
    for(DWORD i=0;i<n;++i){ComPtr<IShellItem> item;if(FAILED(a->GetItemAt(i,item.GetAddressOf())))continue;PWSTR p=nullptr;if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&p))){paths.emplace_back(p);CoTaskMemFree(p);}}
    return paths;
}
constexpr UINT requestPassword=WM_APP+1;
std::wstring read_edit(HWND dlg,int id){
    HWND edit=GetDlgItem(dlg,id);
    int count=GetWindowTextLengthW(edit);
    std::wstring value(static_cast<size_t>(count)+1,L'\0');
    GetWindowTextW(edit,value.data(),count+1);value.resize(count);
    return value;
}
struct NameDialog {std::wstring title,value;};
INT_PTR CALLBACK name_dialog(HWND dlg,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_INITDIALOG){
        auto* state=reinterpret_cast<NameDialog*>(lp);
        SetWindowLongPtrW(dlg,DWLP_USER,lp);SetWindowTextW(dlg,state->title.c_str());
        SetDlgItemTextW(dlg,IDC_ENTRY_NAME,state->value.c_str());
        SendDlgItemMessageW(dlg,IDC_ENTRY_NAME,EM_SETSEL,0,-1);
        SetFocus(GetDlgItem(dlg,IDC_ENTRY_NAME));return FALSE;
    }
    if(msg==WM_COMMAND){
        if(LOWORD(wp)==IDOK){
            auto* state=reinterpret_cast<NameDialog*>(GetWindowLongPtrW(dlg,DWLP_USER));
            try{
                auto name=read_edit(dlg,IDC_ENTRY_NAME);
                auto part=safe_relative(name);
                if(part.has_parent_path())throw std::invalid_argument("Enter a single name, not a path");
                state->value=std::move(name);EndDialog(dlg,IDOK);
            }catch(const std::exception& e){MessageBoxW(dlg,wide(e.what()).c_str(),L"chaos.zip",MB_ICONINFORMATION);}
            return TRUE;
        }
        if(LOWORD(wp)==IDCANCEL){EndDialog(dlg,IDCANCEL);return TRUE;}
    }
    return FALSE;
}
std::optional<std::wstring> ask_name(HWND owner,std::wstring title,std::wstring value){
    NameDialog state{std::move(title),std::move(value)};
    if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_ENTRY_NAME),owner,name_dialog,reinterpret_cast<LPARAM>(&state))!=IDOK)return std::nullopt;
    return std::move(state.value);
}
INT_PTR CALLBACK password_dialog(HWND dlg,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(dlg,DWLP_USER,lp);return TRUE;}
    if(msg==WM_COMMAND){
        if(LOWORD(wp)==IDOK){
            auto* value=reinterpret_cast<std::optional<std::wstring>*>(GetWindowLongPtrW(dlg,DWLP_USER));
            try{*value=read_edit(dlg,IDC_PASSWORD);}catch(...){EndDialog(dlg,IDCANCEL);return TRUE;}
            SetDlgItemTextW(dlg,IDC_PASSWORD,L"");EndDialog(dlg,IDOK);return TRUE;
        }
        if(LOWORD(wp)==IDCANCEL){SetDlgItemTextW(dlg,IDC_PASSWORD,L"");EndDialog(dlg,IDCANCEL);return TRUE;}
    }return FALSE;
}
std::optional<std::wstring> ask_password(HWND owner){
    std::optional<std::wstring> value;
    if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_PASSWORD),owner,password_dialog,reinterpret_cast<LPARAM>(&value))!=IDOK)
        return std::nullopt;
    return value;
}
PasswordPrompt prompt_for(HWND owner){
    return [owner]{
        std::optional<std::wstring> value;
        SendMessageW(owner,requestPassword,0,reinterpret_cast<LPARAM>(&value));
        return value;
    };
}
struct CreateDialog {
    std::vector<FormatInfo> formats;
    CreateOptions options;
    std::wstring extension;
};
const FormatInfo* selected_format(HWND dlg,const CreateDialog& state){
    auto index=SendDlgItemMessageW(dlg,IDC_FORMAT,CB_GETCURSEL,0,0);
    if(index<0||static_cast<size_t>(index)>=state.formats.size())return nullptr;
    return &state.formats[static_cast<size_t>(index)];
}
void format_controls(HWND dlg,const CreateDialog& state){
    const auto* format=selected_format(dlg,state);
    if(!format)return;
    EnableWindow(GetDlgItem(dlg,IDC_LEVEL),format->compression_level);
    EnableWindow(GetDlgItem(dlg,IDC_METHOD),format->method_options);
    EnableWindow(GetDlgItem(dlg,IDC_SOLID),format->solid_options);
    if(!format->method_options)SetDlgItemTextW(dlg,IDC_METHOD,L"");
    SendDlgItemMessageW(dlg,IDC_SOLID,CB_SETCURSEL,0,0);
    EnableWindow(GetDlgItem(dlg,IDC_PASSWORD),format->password);
    EnableWindow(GetDlgItem(dlg,IDC_HEADERS),format->header_encryption);
    EnableWindow(GetDlgItem(dlg,IDC_THREADS),format->thread_options);
    EnableWindow(GetDlgItem(dlg,IDC_ADAPTIVE),format->memory_options);
    EnableWindow(GetDlgItem(dlg,IDC_MEMORY),format->memory_options && IsDlgButtonChecked(dlg,IDC_ADAPTIVE)!=BST_CHECKED);
    if(!format->memory_options)CheckDlgButton(dlg,IDC_ADAPTIVE,BST_UNCHECKED);
    if(!format->header_encryption)CheckDlgButton(dlg,IDC_HEADERS,BST_UNCHECKED);
    if(!format->password)SetDlgItemTextW(dlg,IDC_PASSWORD,L"");
    SendDlgItemMessageW(dlg,IDC_LEVEL,CB_SETCURSEL,0,0);
}
std::optional<uint64_t> optional_number(HWND dlg,int id){
    auto value=read_edit(dlg,id);
    if(value.empty())return std::nullopt;
    if(!std::ranges::all_of(value,[](wchar_t c){return c>=L'0' && c<=L'9';}))
        throw std::invalid_argument("Enter a positive integer or leave blank for engine default");
    size_t end=0;auto number=std::stoull(value,&end);
    if(!number || end!=value.size())throw std::invalid_argument("Enter a positive integer or leave blank");
    return number;
}
std::optional<uint64_t> volume_size(HWND dlg){
    auto text=read_edit(dlg,IDC_VOLUME);
    if(text.empty())return std::nullopt;
    const auto end=text.find_first_not_of(L"0123456789");
    if(end==0)throw std::invalid_argument("Enter a positive volume size, e.g. 64MiB");
    auto number=std::stoull(text.substr(0,end));
    auto suffix=end==std::wstring::npos?std::wstring{}:text.substr(end);
    std::ranges::transform(suffix,suffix.begin(),[](wchar_t c){return c>=L'A'&&c<=L'Z'?static_cast<wchar_t>(c-L'A'+L'a'):c;});
    uint64_t multiplier=1;
    if(suffix==L"kib")multiplier=1ull<<10;
    else if(suffix==L"mib")multiplier=1ull<<20;
    else if(suffix==L"gib")multiplier=1ull<<30;
    else if(suffix==L"tib")multiplier=1ull<<40;
    else if(!suffix.empty()&&suffix!=L"b")throw std::invalid_argument("Use bytes, KiB, MiB, GiB or TiB");
    if(!number || number>UINT64_MAX/multiplier)throw std::out_of_range("Volume size must be positive and fit 64 bits");
    return number*multiplier;
}
INT_PTR CALLBACK create_dialog(HWND dlg,UINT msg,WPARAM wp,LPARAM lp){
    auto* state=reinterpret_cast<CreateDialog*>(GetWindowLongPtrW(dlg,DWLP_USER));
    if(msg==WM_INITDIALOG){
        state=reinterpret_cast<CreateDialog*>(lp);SetWindowLongPtrW(dlg,DWLP_USER,lp);
        size_t preferred=0;
        for(size_t i=0;i<state->formats.size();++i){
            const auto& format=state->formats[i];
            if(format.name==L"7z")preferred=i;
            auto label=format.name;
            if(!format.extensions.empty())label+=L" (*."+format.extensions.front()+L")";
            SendDlgItemMessageW(dlg,IDC_FORMAT,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendDlgItemMessageW(dlg,IDC_FORMAT,CB_SETCURSEL,preferred,0);
        SendDlgItemMessageW(dlg,IDC_LEVEL,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Engine default"));
        for(unsigned i=0;i<=9;++i){
            auto label=std::to_wstring(i);SendDlgItemMessageW(dlg,IDC_LEVEL,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        }
        for(auto label:{L"Engine default",L"Non-solid",L"Solid"})SendDlgItemMessageW(dlg,IDC_SOLID,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(dlg,IDC_SOLID,CB_SETCURSEL,0,0);
        SendDlgItemMessageW(dlg,IDC_METHOD,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Default or e.g. LZMA2:d=16m"));
        SendDlgItemMessageW(dlg,IDC_VOLUME,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Blank or e.g. 64MiB"));
        const auto resources=system_resources();
        auto hint=std::format(L"System: {:.1f} GiB available RAM / {} logical processors",
            static_cast<double>(resources.available_memory)/(1ull<<30),resources.logical_processors);
        SetDlgItemTextW(dlg,IDC_RESOURCES,hint.c_str());
        format_controls(dlg,*state);return TRUE;
    }
    if(msg==WM_COMMAND && state){
        if(LOWORD(wp)==IDC_FORMAT && HIWORD(wp)==CBN_SELCHANGE){format_controls(dlg,*state);return TRUE;}
        if(LOWORD(wp)==IDC_ADAPTIVE){
            auto* format=selected_format(dlg,*state);
            EnableWindow(GetDlgItem(dlg,IDC_MEMORY),format && format->memory_options && IsDlgButtonChecked(dlg,IDC_ADAPTIVE)!=BST_CHECKED);return TRUE;
        }
        if(LOWORD(wp)==IDOK){
            try{
                const auto* format=selected_format(dlg,*state);if(!format)return TRUE;
                auto& opts=state->options;
                opts.format=format->name;
                state->extension=format->extensions.empty()?std::wstring{}:format->extensions.front();
                auto level=SendDlgItemMessageW(dlg,IDC_LEVEL,CB_GETCURSEL,0,0);
                opts.level=format->compression_level && level>0?std::optional{static_cast<unsigned>(level-1)}:std::nullopt;
                auto password=format->password?read_edit(dlg,IDC_PASSWORD):std::wstring{};
                opts.volume_bytes=volume_size(dlg);
                opts.method=format->method_options?read_edit(dlg,IDC_METHOD):std::wstring{};
                auto solid=SendDlgItemMessageW(dlg,IDC_SOLID,CB_GETCURSEL,0,0);
                opts.solid=format->solid_options && solid>0?std::optional<bool>{solid==2}:std::nullopt;
                opts.resources={};
                if(format->thread_options){
                    auto n=optional_number(dlg,IDC_THREADS);
                    if(n && !std::in_range<unsigned>(*n))throw std::out_of_range("Thread count exceeds engine integer range");
                    if(n)opts.resources.threads=static_cast<unsigned>(*n);
                }
                if(format->memory_options){
                    opts.resources.adaptive_memory=IsDlgButtonChecked(dlg,IDC_ADAPTIVE)==BST_CHECKED;
                    if(!opts.resources.adaptive_memory){
                        auto mib=optional_number(dlg,IDC_MEMORY);
                        if(mib && *mib>(UINT64_MAX>>20))throw std::out_of_range("Memory budget exceeds 64-bit range");
                        if(mib)opts.resources.memory_bytes=*mib<<20;
                    }
                }
                opts.encrypt_headers=format->header_encryption && IsDlgButtonChecked(dlg,IDC_HEADERS)==BST_CHECKED;
                if(opts.encrypt_headers && password.empty()){
                    MessageBoxW(dlg,L"Enter a password to encrypt file names.",L"chaos.zip",MB_ICONINFORMATION);return TRUE;
                }
                if(!password.empty())opts.password=std::move(password);else opts.password.reset();
            }catch(const std::exception& e){MessageBoxW(dlg,wide(e.what()).c_str(),L"chaos.zip",MB_ICONINFORMATION);return TRUE;}
            SetDlgItemTextW(dlg,IDC_PASSWORD,L"");EndDialog(dlg,IDOK);return TRUE;
        }
        if(LOWORD(wp)==IDCANCEL){SetDlgItemTextW(dlg,IDC_PASSWORD,L"");EndDialog(dlg,IDCANCEL);return TRUE;}
    }return FALSE;
}
std::optional<CreateDialog> ask_create_options(HWND owner){
    CreateDialog state;
    state.formats=chaoszip::formats();
    std::erase_if(state.formats,[](const FormatInfo& format){return !format.writable;});
    if(state.formats.empty())throw std::runtime_error("No writable formats in the loaded 7-Zip engine");
    if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_CREATE_OPTIONS),owner,create_dialog,reinterpret_cast<LPARAM>(&state))!=IDOK)return std::nullopt;
    return state;
}
fs::path save_file(HWND hwnd,const std::wstring& format,const std::wstring& extension){
    ComPtr<IFileSaveDialog> d;if(FAILED(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(d.GetAddressOf()))))return {};
    const auto label=format+L" archive";
    const auto pattern=extension.empty()?std::wstring(L"*.*"):L"*."+extension;
    const auto filename=extension.empty()?std::wstring(L"archive"):L"archive."+extension;
    COMDLG_FILTERSPEC filter{label.c_str(),pattern.c_str()};
    d->SetFileTypes(1,&filter);
    if(!extension.empty())d->SetDefaultExtension(extension.c_str());
    d->SetFileName(filename.c_str());
    if(FAILED(d->Show(hwnd)))return {};
    ComPtr<IShellItem> item;if(FAILED(d->GetResult(item.GetAddressOf())))return {};
    PWSTR p=nullptr;if(FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&p)))return {};
    fs::path result(p);CoTaskMemFree(p);return result;
}
// ListView uses signed indices. Page the display, not the archive engine.
constexpr size_t pageSize=100000;
void show_page(State& s){
    s.pageStart=std::min(s.pageStart,s.rows.size());
    size_t count=std::min(pageSize,s.rows.size()-s.pageStart);
    ListView_SetItemCountEx(s.list,static_cast<int>(count),0);
    ListView_SetItemState(s.list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
    if(count)ListView_EnsureVisible(s.list,0,FALSE);
    EnableWindow(s.previous,!s.busy&&s.pageStart>0);
    EnableWindow(s.next,!s.busy&&s.pageStart+count<s.rows.size());
    auto text=std::format(L"{}–{} / {} shown  •  {} archive items",count?s.pageStart+1:0,s.pageStart+count,s.rows.size(),s.entries.size());
    SetWindowTextW(s.status,text.c_str());InvalidateRect(s.list,nullptr,TRUE);
}
using Job=std::move_only_function<void()>;
void start(State&,std::wstring,Job);
void publish_view(State& s){
    s.rows=std::move(s.pendingRows);
    s.directory=std::move(s.viewDirectory);s.query=std::move(s.viewQuery);
    s.sortColumn=s.viewSort;s.descending=s.viewDescending;
    s.resetting=true;SetWindowTextW(s.search,s.query.c_str());s.resetting=false;
    s.pageStart=0;
    auto address=s.directory.empty()?std::wstring(L"\\"):L"\\"+s.directory;
    SetWindowTextW(s.address,address.c_str());
    EnableWindow(s.up,!s.busy&&(!s.directory.empty()||!s.parents.empty()));
    show_page(s);
}
void rebuild(State& s,std::wstring directory,std::wstring query,int column,bool descending){
    if(s.busy)return;
    start(s,L"Building view",[&s,directory=std::move(directory),query=std::move(query),column,descending]{
        auto rows=browse(s.entries,BrowserOptions{.directory=directory,.query=query,.sort_column=column,.descending=descending,.progress=&s.progress});
        if(s.progress.cancel)throw std::runtime_error("Cancelled");
        s.pendingRows=std::move(rows);s.viewDirectory=directory;s.viewQuery=query;s.viewSort=column;s.viewDescending=descending;s.pendingView=true;
    });
}
void navigate(State& s,std::wstring path){rebuild(s,std::move(path),{},s.sortColumn,s.descending);}
std::vector<BrowserRow> selected_rows(State& s){
    std::vector<BrowserRow> rows;
    for(int i=-1;(i=ListView_GetNextItem(s.list,i,LVNI_SELECTED))!=-1;){
        auto index=s.pageStart+static_cast<size_t>(i);
        if(index<s.rows.size())rows.push_back(s.rows[index]);
    }
    return rows;
}
std::vector<uint32_t> selection(State& s){return selected_indices(s.entries,selected_rows(s));}
void open_entry(State&,const BrowserRow&,bool nested);
void open_folder(State& s,int item){
    if(s.busy||item<0)return;
    const auto index=s.pageStart+static_cast<size_t>(item);
    if(index<s.rows.size()){
        if(s.rows[index].directory)navigate(s,s.rows[index].path);
        else try{open_entry(s,s.rows[index],false);}catch(const std::exception& e){MessageBoxW(s.hwnd,wide(e.what()).c_str(),L"chaos.zip",MB_ICONERROR);}
    }
}
void controls(State& s){
    const bool opened=!s.current.empty();
    EnableWindow(s.buttons[Open-Open],!s.busy);
    EnableWindow(s.buttons[Create-Open],!s.busy);
    for(int id:{Extract,Test})EnableWindow(s.buttons[id-Open],!s.busy&&opened);
    for(int id:{Add,Remove})EnableWindow(s.buttons[id-Open],!s.busy&&opened&&s.parents.empty());
    EnableWindow(s.buttons[Cancel-Open],s.busy);
    EnableWindow(s.search,!s.busy&&opened);
    EnableWindow(s.list,!s.busy);
    EnableWindow(s.up,!s.busy&&(!s.directory.empty()||!s.parents.empty()));
    EnableWindow(s.previous,!s.busy&&s.pageStart>0);
    EnableWindow(s.next,!s.busy&&s.pageStart+pageSize<s.rows.size());
    if(s.menu){
        for(int id:{Open,Create})EnableMenuItem(s.menu,id,MF_BYCOMMAND|(!s.busy?MF_ENABLED:MF_GRAYED));
        for(int id:{Extract,Test,Refresh,CloseArchive,ExtractSelected,ExtractAll,SelectAll,CopyPaths,Properties,EnterFolder,Up,OpenEntry,OpenNested})
            EnableMenuItem(s.menu,id,MF_BYCOMMAND|(!s.busy&&opened?MF_ENABLED:MF_GRAYED));
        for(int id:{Add,Remove,Rename,NewFolder})EnableMenuItem(s.menu,id,MF_BYCOMMAND|(!s.busy&&opened&&s.parents.empty()?MF_ENABLED:MF_GRAYED));
        EnableMenuItem(s.menu,Cancel,MF_BYCOMMAND|(s.busy?MF_ENABLED:MF_GRAYED));
        DrawMenuBar(s.hwnd);
    }
}
void load_pending(State& s,const fs::path& path,const ReadOptions& options={},const ParentArchive* parent=nullptr){
    auto stamp=revision(path);
    auto listing=chaoszip::inspect(path,s.progress,options);
    check_revision(path,stamp);
    const bool keep=(s.message==L"Updating archive" || s.message==L"Refreshing archive") && s.current==path;
    auto directory=parent?parent->directory:keep?s.directory:std::wstring{};
    auto query=parent?parent->query:keep?s.query:std::wstring{};
    auto rows=browse(listing.entries,BrowserOptions{.directory=directory,.query=query,.sort_column=s.sortColumn,.descending=s.descending,.progress=&s.progress});
    if(s.progress.cancel)throw std::runtime_error("Cancelled");
    s.pendingRows=std::move(rows);s.viewDirectory=std::move(directory);s.viewQuery=std::move(query);
    s.viewSort=s.sortColumn;s.viewDescending=s.descending;s.pendingView=true;
    s.pending=std::move(listing.entries);s.pendingFormat=std::move(listing.format);
    s.pendingPath=path;s.pendingRevision=stamp;s.pendingReady=true;
}
void start(State& s,std::wstring text,Job job){
    if(s.busy)return;
    KillTimer(s.hwnd,2);
    s.progress.reset();s.error.clear();s.done=false;s.pendingReady=false;s.pendingView=false;s.pendingTemp.reset();s.pendingExternal.clear();s.transition=State::Transition::none;s.busy=true;s.message=std::move(text);
    s.sampled=std::chrono::steady_clock::now();s.previousRead=s.previousWrite=s.previousDone=0;
    s.previousPhase=Phase::idle;s.previousUnit=ProgressUnit::unknown;s.readRate=s.writeRate=s.workRate=0;
    SendMessageW(s.meter,PBM_SETPOS,0,0);SetWindowTextW(s.metrics,L"");controls(s);
    s.worker=std::jthread([&s,job=std::move(job)]() mutable {
        try{job();}catch(const std::exception& e){s.error=wide(e.what());}catch(...){s.error=L"Unknown error";}
        std::lock_guard guard(s.lock);s.done=true;
    });
    SetTimer(s.hwnd,1,100,nullptr);
}
struct OpenSelection {fs::path path;std::wstring format;};
std::optional<OpenSelection> choose_archive(HWND hwnd){
    auto available=chaoszip::formats();
    std::erase_if(available,[](const FormatInfo& f){return !f.readable;});
    std::vector<std::wstring> labels{L"All files (automatic detection)"},patterns{L"*.*"};
    for(const auto& format:available){
        labels.push_back(format.name);
        std::wstring pattern;
        for(const auto& ext:format.extensions){
            if(!pattern.empty())pattern+=L';';
            pattern+=L"*."+ext;
        }
        patterns.push_back(pattern.empty()?L"*.*":std::move(pattern));
    }
    std::vector<COMDLG_FILTERSPEC> filters;
    for(size_t i=0;i<labels.size();++i)filters.push_back({labels[i].c_str(),patterns[i].c_str()});
    ComPtr<IFileOpenDialog> dialog;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(dialog.GetAddressOf()))))return std::nullopt;
    FILEOPENDIALOGOPTIONS flags{};dialog->GetOptions(&flags);
    dialog->SetOptions(flags|FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST);
    dialog->SetFileTypes(static_cast<UINT>(filters.size()),filters.data());
    dialog->SetFileTypeIndex(1);
    if(FAILED(dialog->Show(hwnd)))return std::nullopt;
    ComPtr<IShellItem> item;if(FAILED(dialog->GetResult(item.GetAddressOf())))return std::nullopt;
    PWSTR raw=nullptr;if(FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&raw)))return std::nullopt;
    struct Free {PWSTR p;~Free(){CoTaskMemFree(p);}} free{raw};
    UINT index=1;dialog->GetFileTypeIndex(&index);
    std::wstring format;
    if(index>=2 && index-2<available.size())format=available[index-2].name;
    return OpenSelection{fs::path(raw),std::move(format)};
}
void open_archive(State& s,fs::path path,std::wstring format={}){
    start(s,L"Reading archive",[&s,path=std::move(path),format=std::move(format)]{
        load_pending(s,path,ReadOptions{.password=prompt_for(s.hwnd),.format=format});s.transition=State::Transition::normal;
    });
}
std::unique_ptr<TemporaryDirectory> temporary_directory(){
    GUID id{};if(FAILED(CoCreateGuid(&id)))throw std::runtime_error("Cannot generate temporary directory name");
    wchar_t name[40]{};if(!StringFromGUID2(id,name,40))throw std::runtime_error("Cannot name temporary directory");
    auto path=fs::temp_directory_path()/(std::wstring(L"chaoszip-")+name);
    auto result=std::make_unique<TemporaryDirectory>(fs::path{});
    if(!CreateDirectoryW(path.c_str(),nullptr))throw std::runtime_error("Cannot create temporary directory");
    result->path=std::move(path);
    return result;
}
bool mark_internet_zone(const fs::path& path){
    // Conservative provenance for files extracted from an arbitrary archive.
    // Never disable the shell's own attachment/security checks.
    auto stream=path.wstring()+L":Zone.Identifier";
    HANDLE file=CreateFileW(stream.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    constexpr char zone[]="[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD written{};
    bool ok=WriteFile(file,zone,sizeof(zone)-1,&written,nullptr) && written==sizeof(zone)-1;
    CloseHandle(file);return ok;
}
void open_entry(State& s,const BrowserRow& row,bool nested){
    if(s.busy||row.directory||!row.index||*row.index>=s.entries.size())return;
    if(!nested && MessageBoxW(s.hwnd,L"Open a temporary copy using the Windows associated application? Files from an untrusted archive may be unsafe. Changes are not written back.",L"Open archive entry",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return;
    auto relative=safe_relative(s.entries[*row.index].path);
    auto source=s.current;auto stamp=s.currentRevision;auto format=s.currentFormat;auto index=*row.index;
    start(s,nested?L"Opening nested archive":L"Preparing file",[&s,source,stamp,format,index,relative=std::move(relative),nested]{
        check_revision(source,stamp);
        auto temp=temporary_directory();const std::array chosen{index};
        chaoszip::extract(source,temp->path,s.progress,Conflict::fail,ReadOptions{
            .password=prompt_for(s.hwnd),.indices=chosen,.format=format,.restore_metadata=false});
        auto file=temp->path/relative;
        if(!fs::is_regular_file(file))throw std::runtime_error("Archive entry did not produce a regular file");
        if(s.progress.cancel)throw std::runtime_error("Cancelled");
        if(nested){load_pending(s,file,ReadOptions{.password=prompt_for(s.hwnd)});s.transition=State::Transition::nested;}
        else s.pendingExternal=std::move(file);
        s.pendingTemp=std::move(temp);
    });
}
void open_parent(State& s){
    if(s.busy||s.parents.empty())return;
    auto parent=s.parents.back();
    start(s,L"Returning to parent archive",[&s,parent=std::move(parent)]{
        load_pending(s,parent.path,ReadOptions{.password=prompt_for(s.hwnd),.format=parent.format},&parent);
        s.transition=State::Transition::parent;
    });
}
void create_from(State& s,std::vector<fs::path> files){
    if(s.busy||files.empty())return;
        auto options=ask_create_options(s.hwnd);if(!options)return;
        auto dest=save_file(s.hwnd,options->options.format,options->extension);if(dest.empty())return;
        auto conflict=Conflict::fail;
        if(fs::exists(dest)){
            if(options->options.volume_bytes){MessageBoxW(s.hwnd,L"Choose an unused base name for numbered volumes.",L"Create archive",MB_ICONINFORMATION);return;}
            if(MessageBoxW(s.hwnd,L"Replace the existing archive after creation succeeds?",L"Create archive",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
            conflict=Conflict::replace;
        }
        start(s,L"Creating archive",[&s,files=std::move(files),dest=std::move(dest),conflict,options=std::move(options->options)]() mutable {
            struct Wipe {
                std::optional<std::wstring>& value;
                ~Wipe(){if(value && !value->empty())SecureZeroMemory(value->data(),value->size()*sizeof(wchar_t));}
            } wipe{options.password};
            auto actual=chaoszip::create(dest,files,s.progress,conflict,options);
            load_pending(s,actual,ReadOptions{.password=[&options]{return options.password;},.format=options.format});s.transition=State::Transition::normal;
        });
}
void add_from(State& s,std::vector<fs::path> files){
    if(s.busy||s.current.empty()||files.empty()||!s.parents.empty())return;
        int replace=MessageBoxW(s.hwnd,L"Replace existing files with the same archive path? Choose No to skip conflicts.",L"Add to archive",MB_YESNOCANCEL|MB_ICONQUESTION);
        if(replace==IDCANCEL)return;
        auto source=s.current;auto stamp=s.currentRevision;auto directory=s.directory;auto format=s.currentFormat;
        auto conflict=replace==IDYES?Conflict::replace:Conflict::skip;
        start(s,L"Updating archive",[&s,source,stamp,directory=std::move(directory),files=std::move(files),conflict,format=std::move(format)]{
            check_revision(source,stamp);
            chaoszip::edit(source,files,s.progress,EditOptions{.directory=directory,.conflict=conflict,.format=format});
            load_pending(s,source,ReadOptions{.format=format});
        });
}
std::wstring display_time(uint64_t ticks){
    FILETIME ft{static_cast<DWORD>(ticks),static_cast<DWORD>(ticks>>32)};
    SYSTEMTIME utc{},local{};
    if(!FileTimeToSystemTime(&ft,&utc)||!SystemTimeToTzSpecificLocalTime(nullptr,&utc,&local))return L"Unavailable";
    return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}",local.wYear,local.wMonth,local.wDay,local.wHour,local.wMinute,local.wSecond);
}
void command(State& s,int id){
    if(id==Cancel){s.progress.cancel=true;return;}
    if(id==ExitApp){SendMessageW(s.hwnd,WM_CLOSE,0,0);return;}
    if(s.busy)return;
    if(!s.parents.empty() && (id==Add||id==Remove||id==Rename||id==NewFolder))return;
    if(id==OpenEntry||id==OpenNested){auto rows=selected_rows(s);if(rows.size()==1)open_entry(s,rows.front(),id==OpenNested);return;}
    if(id==CloseArchive){
        if(!s.parents.empty()){open_parent(s);return;}
        KillTimer(s.hwnd,2);
        s.current.clear();s.currentFormat.clear();s.entries.clear();s.rows.clear();s.directory.clear();s.query.clear();s.pageStart=0;
        s.resetting=true;SetWindowTextW(s.search,L"");s.resetting=false;SetWindowTextW(s.address,L"\\");
        show_page(s);SetWindowTextW(s.status,L"Open an archive or create a new one.");
        controls(s);InvalidateRect(s.hwnd,nullptr,FALSE);return;
    }
    if(id==Refresh&&!s.current.empty()){
        auto source=s.current;auto format=s.currentFormat;
        start(s,L"Refreshing archive",[&s,source,format]{load_pending(s,source,ReadOptions{.password=prompt_for(s.hwnd),.format=format});});return;
    }
    if(id==SelectAll&&!s.current.empty()){ListView_SetItemState(s.list,-1,LVIS_SELECTED,LVIS_SELECTED);return;}
    if(id==EnterFolder&&!s.current.empty()){auto rows=selected_rows(s);if(rows.size()==1&&rows.front().directory)navigate(s,rows.front().path);return;}
    if(id==Rename&&!s.current.empty()){
        auto rows=selected_rows(s);
        if(rows.size()!=1){MessageBoxW(s.hwnd,L"Select one file or folder to rename.",L"chaos.zip",MB_ICONINFORMATION);return;}
        auto leaf=fs::path(rows.front().path).filename().wstring();
        auto name=ask_name(s.hwnd,L"Rename",leaf);if(!name||*name==leaf)return;
        auto row=std::move(rows.front());auto source=s.current;auto stamp=s.currentRevision;auto format=s.currentFormat;
        start(s,L"Updating archive",[&s,source,stamp,format,row=std::move(row),name=std::move(*name)]{
            check_revision(source,stamp);
            auto renames=rename_entries(s.entries,row,name);
            chaoszip::edit(source,{},s.progress,EditOptions{.format=format,.rename=renames});
            load_pending(s,source,ReadOptions{.format=format});
        });return;
    }
    if(id==NewFolder&&!s.current.empty()){
        auto name=ask_name(s.hwnd,L"New folder",L"New folder");if(!name)return;
        auto path=(fs::path(s.directory)/safe_relative(*name)).wstring();
        auto source=s.current;auto stamp=s.currentRevision;auto format=s.currentFormat;
        start(s,L"Updating archive",[&s,source,stamp,format,path=std::move(path)]{
            check_revision(source,stamp);const std::array folders{path};
            chaoszip::edit(source,{},s.progress,EditOptions{.format=format,.folders=folders});
            load_pending(s,source,ReadOptions{.format=format});
        });return;
    }
    if(id==CopyPaths&&!s.current.empty()){
        auto rows=selected_rows(s);if(rows.empty())return;
        std::wstring text;for(const auto& row:rows){if(!text.empty())text+=L"\r\n";text+=row.path;}
        HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE,(text.size()+1)*sizeof(wchar_t));
        if(!data)throw std::bad_alloc();
        auto* ptr=GlobalLock(data);if(!ptr){GlobalFree(data);throw std::runtime_error("Cannot allocate clipboard text");}
        memcpy(ptr,text.c_str(),(text.size()+1)*sizeof(wchar_t));GlobalUnlock(data);
        if(!OpenClipboard(s.hwnd)){GlobalFree(data);throw std::runtime_error("Cannot open clipboard");}
        EmptyClipboard();
        if(!SetClipboardData(CF_UNICODETEXT,data)){GlobalFree(data);CloseClipboard();throw std::runtime_error("Cannot write clipboard");}
        CloseClipboard();return;
    }
    if(id==Properties&&!s.current.empty()){
        auto rows=selected_rows(s);
        auto text=std::format(L"Archive: {}\nFormat: {}\nArchive size: {} bytes\nEntries: {}",s.current.wstring(),s.currentFormat,s.currentRevision.size,s.entries.size());
        if(rows.size()==1){
            const auto& row=rows.front();text+=L"\n\nEntry: "+row.path;
            if(row.index){const auto& entry=s.entries[*row.index];text+=std::format(L"\nSize: {} bytes\nPacked: {} bytes\nEncrypted: {}",entry.size,entry.packed,entry.encrypted?L"Yes":L"No");
                if(entry.modified_time)text+=L"\nModified (local): "+display_time(*entry.modified_time);}
            else text+=L"\nFolder (implicit)";
        }else if(!rows.empty())text+=std::format(L"\n\nSelected rows: {}",rows.size());
        MessageBoxW(s.hwnd,text.c_str(),L"Properties",MB_OK|MB_ICONINFORMATION);return;
    }
    if(id==PreviousPage && s.pageStart>=pageSize){s.pageStart-=pageSize;show_page(s);return;}
    if(id==NextPage && s.pageStart+pageSize<s.rows.size()){s.pageStart+=pageSize;show_page(s);return;}
    if(id==Up){if(!s.directory.empty())navigate(s,parent_directory(s.directory));else open_parent(s);return;}
    if(id==Open){if(auto chosen=choose_archive(s.hwnd))open_archive(s,std::move(chosen->path),std::move(chosen->format));}
    if(id==Create || (id==Add && !s.current.empty())){
        int choice=MessageBoxW(s.hwnd,L"Select folders? Choose No to select files.",id==Create?L"Create archive":L"Add to archive",MB_YESNOCANCEL|MB_ICONQUESTION);
        if(choice==IDCANCEL)return;
        auto files=select_files(s.hwnd,true,choice==IDYES);if(files.empty())return;
        if(id==Create)create_from(s,std::move(files));else add_from(s,std::move(files));
        return;
    }
    if(id==Remove && !s.current.empty()){
        auto indices=selection(s);
        if(indices.empty()){MessageBoxW(s.hwnd,L"Select entries to remove.",L"chaos.zip",MB_ICONINFORMATION);return;}
        auto question=std::format(L"Remove {} selected archive entries, including selected folders' contents?",indices.size());
        if(MessageBoxW(s.hwnd,question.c_str(),L"Remove from archive",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return;
        auto source=s.current;auto stamp=s.currentRevision;auto format=s.currentFormat;
        start(s,L"Updating archive",[&s,source,stamp,indices=std::move(indices),format=std::move(format)]{
            check_revision(source,stamp);
            chaoszip::edit(source,{},s.progress,EditOptions{.remove=indices,.format=format});
            load_pending(s,source,ReadOptions{.format=format});
        });
    }
    if((id==Extract || id==ExtractSelected || id==ExtractAll) && !s.current.empty()){
        auto indices=id==ExtractAll?std::vector<uint32_t>{}:selection(s);
        if(id==ExtractSelected && indices.empty()){MessageBoxW(s.hwnd,L"Select entries to extract.",L"chaos.zip",MB_ICONINFORMATION);return;}
        if(id==Extract && !indices.empty()){
            int scope=MessageBoxW(s.hwnd,L"Extract selected entries? Choose No to extract the entire archive.",L"Extract archive",MB_YESNOCANCEL|MB_ICONQUESTION);
            if(scope==IDCANCEL)return;
            if(scope==IDNO)indices.clear();
        }
        auto dirs=select_files(s.hwnd,false,true);if(dirs.empty())return;
        auto source=s.current;auto stamp=s.currentRevision;auto dest=dirs.front();auto format=s.currentFormat;
        const TASKDIALOG_BUTTON options[]={{201,L"Replace existing files"},{202,L"Skip existing files"},{203,L"Rename extracted files"}};
        TASKDIALOGCONFIG config{};config.cbSize=sizeof(config);config.hwndParent=s.hwnd;
        config.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION;config.dwCommonButtons=TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle=L"chaos.zip";config.pszMainInstruction=L"Choose how to handle existing files";
        config.pButtons=options;config.cButtons=3;config.nDefaultButton=202;
        int choice=IDCANCEL;
        if(FAILED(TaskDialogIndirect(&config,&choice,nullptr,nullptr)) || choice==IDCANCEL)return;
        auto conflict=choice==201?Conflict::replace:choice==203?Conflict::rename:Conflict::skip;
        start(s,L"Extracting",[&s,source,stamp,dest,conflict,indices=std::move(indices),format=std::move(format)]{check_revision(source,stamp);chaoszip::extract(source,dest,s.progress,conflict,ReadOptions{.password=prompt_for(s.hwnd),.indices=indices,.format=format});});
    }
    if(id==Test && !s.current.empty()){auto path=s.current;auto stamp=s.currentRevision;auto format=s.currentFormat;start(s,L"Testing integrity",[&s,path,stamp,format=std::move(format)]{check_revision(path,stamp);chaoszip::test(path,s.progress,ReadOptions{.password=prompt_for(s.hwnd),.format=format});});}
}
void dropped(State& s,std::vector<fs::path> paths){
    if(s.busy||paths.empty())return;
    const bool singleFile=paths.size()==1 && fs::is_regular_file(paths.front());
    if(singleFile && s.current.empty()){
        const TASKDIALOG_BUTTON buttons[]={{401,L"Open as archive"},{402,L"Create a new archive"}};
        TASKDIALOGCONFIG cfg{};cfg.cbSize=sizeof(cfg);cfg.hwndParent=s.hwnd;
        cfg.pszWindowTitle=L"chaos.zip";cfg.pszMainInstruction=L"Open or compress the dropped file?";
        cfg.pButtons=buttons;cfg.cButtons=2;cfg.dwCommonButtons=TDCBF_CANCEL_BUTTON;cfg.nDefaultButton=401;
        int choice=IDCANCEL;if(FAILED(TaskDialogIndirect(&cfg,&choice,nullptr,nullptr)))return;
        if(choice==401)open_archive(s,std::move(paths.front()));else if(choice==402)create_from(s,std::move(paths));return;
    }
    if(s.current.empty()){create_from(s,std::move(paths));return;}
    std::vector<TASKDIALOG_BUTTON> buttons;
    if(singleFile)buttons.push_back({401,L"Open as archive"});
    buttons.push_back({402,L"Create a new archive"});if(s.parents.empty())buttons.push_back({403,L"Add to current archive"});
    TASKDIALOGCONFIG cfg{};cfg.cbSize=sizeof(cfg);cfg.hwndParent=s.hwnd;cfg.pszWindowTitle=L"chaos.zip";
    cfg.pszMainInstruction=L"What should happen to the dropped files?";
    cfg.pButtons=buttons.data();cfg.cButtons=static_cast<UINT>(buttons.size());cfg.dwCommonButtons=TDCBF_CANCEL_BUTTON;cfg.nDefaultButton=singleFile?401:s.parents.empty()?403:402;
    int choice=IDCANCEL;if(FAILED(TaskDialogIndirect(&cfg,&choice,nullptr,nullptr)))return;
    if(choice==401)open_archive(s,std::move(paths.front()));
    else if(choice==402)create_from(s,std::move(paths));
    else if(choice==403)add_from(s,std::move(paths));
}
HMENU make_menu(){
    auto root=CreateMenu();auto file=CreatePopupMenu();auto edit=CreatePopupMenu();auto view=CreatePopupMenu();
    AppendMenuW(file,MF_STRING,Open,L"&Open archive...\tCtrl+O");
    AppendMenuW(file,MF_STRING,Create,L"&Create archive...\tCtrl+N");
    AppendMenuW(file,MF_STRING,CloseArchive,L"&Close archive\tCtrl+W");
    AppendMenuW(file,MF_SEPARATOR,0,nullptr);AppendMenuW(file,MF_STRING,Test,L"&Test archive");
    AppendMenuW(file,MF_STRING,Cancel,L"Cancel operation\tEsc");
    AppendMenuW(file,MF_SEPARATOR,0,nullptr);AppendMenuW(file,MF_STRING,ExitApp,L"E&xit");
    AppendMenuW(edit,MF_STRING,OpenEntry,L"Open entry in associated app...");
    AppendMenuW(edit,MF_STRING,OpenNested,L"Open entry as archive");
    AppendMenuW(edit,MF_SEPARATOR,0,nullptr);
    AppendMenuW(edit,MF_STRING,Add,L"&Add files or folders...");
    AppendMenuW(edit,MF_STRING,NewFolder,L"New &folder...\tCtrl+Shift+N");
    AppendMenuW(edit,MF_STRING,Rename,L"&Rename...\tF2");
    AppendMenuW(edit,MF_STRING,Remove,L"&Remove\tDel");
    AppendMenuW(edit,MF_SEPARATOR,0,nullptr);AppendMenuW(edit,MF_STRING,ExtractSelected,L"Extract selected...");
    AppendMenuW(edit,MF_STRING,ExtractAll,L"Extract all...");
    AppendMenuW(edit,MF_SEPARATOR,0,nullptr);AppendMenuW(edit,MF_STRING,SelectAll,L"Select visible page\tCtrl+A");
    AppendMenuW(edit,MF_STRING,CopyPaths,L"Copy archive paths\tCtrl+C");
    AppendMenuW(edit,MF_STRING,Properties,L"Properties\tAlt+Enter");
    AppendMenuW(view,MF_STRING,Refresh,L"&Refresh\tF5");
    AppendMenuW(view,MF_STRING,Up,L"&Up\tBackspace");
    AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(file),L"&File");
    AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(edit),L"&Edit");
    AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(view),L"&View");
    return root;
}
void context_menu(State& s,LPARAM lp){
    if(s.busy||s.current.empty())return;
    POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    if(pt.x==-1&&pt.y==-1){
        RECT item{};int focused=ListView_GetNextItem(s.list,-1,LVNI_FOCUSED);
        if(focused>=0&&ListView_GetItemRect(s.list,focused,&item,LVIR_BOUNDS)){pt={item.left,item.bottom};ClientToScreen(s.list,&pt);}
        else GetCursorPos(&pt);
    }else{
        POINT client=pt;ScreenToClient(s.list,&client);
        LVHITTESTINFO hit{};hit.pt=client;int item=ListView_HitTest(s.list,&hit);
        if(item>=0 && !(ListView_GetItemState(s.list,item,LVIS_SELECTED)&LVIS_SELECTED)){
            ListView_SetItemState(s.list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemState(s.list,item,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        }
    }
    auto rows=selected_rows(s);auto menu=CreatePopupMenu();if(!menu)return;
    auto add=[&](int id,const wchar_t* label,bool enabled=true){AppendMenuW(menu,MF_STRING|(enabled?MF_ENABLED:MF_GRAYED),id,label);};
    add(EnterFolder,L"Open folder",rows.size()==1&&rows.front().directory);
    add(OpenEntry,L"Open in associated app...",rows.size()==1&&!rows.front().directory);
    add(OpenNested,L"Open as nested archive",rows.size()==1&&!rows.front().directory);
    add(ExtractSelected,L"Extract selected...",!rows.empty());add(ExtractAll,L"Extract all...");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(Add,L"Add files or folders...",s.parents.empty());add(NewFolder,L"New folder...",s.parents.empty());
    add(Rename,L"Rename...",s.parents.empty()&&rows.size()==1);add(Remove,L"Remove",s.parents.empty()&&!rows.empty());
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(CopyPaths,L"Copy archive paths",!rows.empty());add(Properties,L"Properties");add(Refresh,L"Refresh");
    auto id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,s.hwnd,nullptr);
    DestroyMenu(menu);if(id)SendMessageW(s.hwnd,WM_COMMAND,id,0);
}
std::wstring bytes_text(double bytes){
    constexpr std::array units{L"B",L"KiB",L"MiB",L"GiB",L"TiB",L"PiB",L"EiB"};
    size_t unit=0;
    while(bytes>=1024.0 && unit+1<units.size()){bytes/=1024.0;++unit;}
    return std::format(L"{:.1f} {}",bytes,units[unit]);
}
std::wstring eta_text(double seconds){
    if(!std::isfinite(seconds) || seconds<0 || seconds>static_cast<double>(INT64_MAX)/2)return L"";
    auto n=static_cast<uint64_t>(seconds);
    return std::format(L"  ETA ~{}:{:02}:{:02}",n/3600,(n/60)%60,n%60);
}
void update_progress(State& s){
    auto phase=s.progress.phase.load();auto unit=s.progress.unit.load();
    auto total=s.progress.total.load(),done=s.progress.completed.load();
    auto read=s.progress.read_bytes.load(),written=s.progress.written_bytes.load();
    auto now=std::chrono::steady_clock::now();
    auto elapsed=std::chrono::duration<double>(now-s.sampled).count();
    if(elapsed>=0.5){
        auto smooth=[](double old,double sample){return old==0?sample:0.7*old+0.3*sample;};
        s.readRate=smooth(s.readRate,static_cast<double>(read-s.previousRead)/elapsed);
        s.writeRate=smooth(s.writeRate,static_cast<double>(written-s.previousWrite)/elapsed);
        if(phase==s.previousPhase && unit==s.previousUnit && done>=s.previousDone)
            s.workRate=smooth(s.workRate,static_cast<double>(done-s.previousDone)/elapsed);
        else s.workRate=0;
        s.previousRead=read;s.previousWrite=written;s.previousDone=done;
        s.previousPhase=phase;s.previousUnit=unit;s.sampled=now;
    }
    const wchar_t* label=L"Preparing";
    switch(phase){
        case Phase::scanning:label=L"Detecting archive";break;
        case Phase::collecting:label=L"Collecting files";break;
        case Phase::listing:label=L"Indexing / sorting";break;
        case Phase::coding:label=s.message.c_str();break;
        case Phase::publishing:label=L"Publishing output";break;
        default:break;
    }
    std::wstring status=s.progress.cancel?L"Cancelling…":label;
    double fraction=total?std::min(1.0,static_cast<double>(done)/static_cast<double>(total)):0;
    if(total && unit!=ProgressUnit::unknown){
        status+=std::format(L"  {:.1f}%",100*fraction);
        if(unit==ProgressUnit::items)status+=std::format(L"  {}/{} items",done,total);
        if(s.workRate>0 && done<total && phase==s.previousPhase && unit==s.previousUnit)
            status+=eta_text(static_cast<double>(total-done)/s.workRate);
    }else if(unit==ProgressUnit::items)status+=std::format(L"  {} items",done);
    SendMessageW(s.meter,PBM_SETPOS,static_cast<WPARAM>(1000*fraction),0);
    SetWindowTextW(s.status,status.c_str());
    auto free=s.progress.free_space.load();
    auto resources=system_resources();
    auto info=std::format(L"Read {} ({} /s)  •  Write {} ({} /s)",
        bytes_text(static_cast<double>(read)),bytes_text(s.readRate),
        bytes_text(static_cast<double>(written)),bytes_text(s.writeRate));
    if(free!=Progress::unknown_space)info+=L"  •  Free "+bytes_text(static_cast<double>(free));
    if(resources.total_memory)info+=L"  •  RAM available "+bytes_text(static_cast<double>(resources.available_memory));
    SetWindowTextW(s.metrics,info.c_str());
}
LRESULT CALLBACK wnd(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    auto* s=reinterpret_cast<State*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){s=static_cast<State*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);s->hwnd=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));}
    if(!s)return DefWindowProcW(hwnd,msg,wp,lp);
    switch(msg){
    case requestPassword:{
        auto* value=reinterpret_cast<std::optional<std::wstring>*>(lp);
        if(value && !s->progress.cancel) *value=ask_password(hwnd);
        if(value && !*value)s->progress.cancel=true;
        return 0;
    }
    case WM_CREATE:{
        s->dpi=GetDpiForWindow(hwnd);
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,s->factory.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),reinterpret_cast<IUnknown**>(s->write.GetAddressOf()));
        if(s->write){
            s->write->CreateTextFormat(L"Segoe UI Variable",nullptr,DWRITE_FONT_WEIGHT_SEMI_BOLD,DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,26,L"en-US",s->title.GetAddressOf());
            s->write->CreateTextFormat(L"Segoe UI Variable",nullptr,DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,13,L"en-US",s->subtitle.GetAddressOf());
        }
        constexpr std::array names{L"Open",L"Create",L"Add",L"Remove",L"Extract",L"Test",L"Cancel"};
        for(int i=0;i<std::ssize(names);++i){s->buttons[i]=CreateWindowW(L"BUTTON",names[i],WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,0,0,hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(Open+i)),nullptr,nullptr);}
        s->up=CreateWindowW(L"BUTTON",L"Up",WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,0,0,hwnd,reinterpret_cast<HMENU>(Up),nullptr,nullptr);
        s->address=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"\\",WS_CHILD|WS_VISIBLE|ES_READONLY|ES_AUTOHSCROLL,0,0,0,0,hwnd,reinterpret_cast<HMENU>(Address),nullptr,nullptr);
        s->search=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,0,0,0,0,hwnd,reinterpret_cast<HMENU>(Search),nullptr,nullptr);
        SendMessageW(s->search,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Search this folder"));
        s->list=CreateWindowExW(0,WC_LISTVIEWW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|LVS_REPORT|LVS_OWNERDATA|LVS_SHOWSELALWAYS,0,0,0,0,hwnd,reinterpret_cast<HMENU>(Entries),nullptr,nullptr);
        ListView_SetExtendedListViewStyle(s->list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        constexpr std::array cols{L"Name",L"Size (bytes)",L"Type",L"Packed (bytes)",L"Encrypted"};
        for(int i=0;i<std::ssize(cols);++i){LVCOLUMNW c{};c.mask=LVCF_TEXT|LVCF_WIDTH;c.pszText=const_cast<wchar_t*>(cols[i]);c.cx=100;ListView_InsertColumn(s->list,i,&c);}
        s->status=CreateWindowW(L"STATIC",s->message.c_str(),WS_CHILD|WS_VISIBLE|SS_LEFT,0,0,0,0,hwnd,reinterpret_cast<HMENU>(Status),nullptr,nullptr);
        s->meter=CreateWindowW(PROGRESS_CLASSW,L"",WS_CHILD|WS_VISIBLE|PBS_SMOOTH,0,0,0,0,hwnd,nullptr,nullptr,nullptr);
        SendMessageW(s->meter,PBM_SETRANGE32,0,1000);
        s->metrics=CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_LEFT|SS_ENDELLIPSIS,0,0,0,0,hwnd,nullptr,nullptr,nullptr);
        SendMessageW(s->metrics,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        s->previous=CreateWindowW(L"BUTTON",L"Previous",WS_CHILD|WS_VISIBLE|WS_TABSTOP,0,0,0,0,hwnd,reinterpret_cast<HMENU>(PreviousPage),nullptr,nullptr);
        s->next=CreateWindowW(L"BUTTON",L"Next",WS_CHILD|WS_VISIBLE|WS_TABSTOP,0,0,0,0,hwnd,reinterpret_cast<HMENU>(NextPage),nullptr,nullptr);
        EnableWindow(s->previous,FALSE);EnableWindow(s->next,FALSE);
        for(auto c:s->buttons)SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        for(auto c:{s->up,s->address,s->search,s->previous,s->next})SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        SendMessageW(s->list,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        SendMessageW(s->status,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        s->menu=make_menu();SetMenu(hwnd,s->menu);
        DragAcceptFiles(hwnd,TRUE);theme(*s);controls(*s);layout(*s);return 0;}
    case WM_SIZE:layout(*s);return 0;
    case WM_DPICHANGED:{s->dpi=HIWORD(wp);s->target.Reset();auto* r=reinterpret_cast<RECT*>(lp);SetWindowPos(hwnd,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);layout(*s);return 0;}
    case WM_GETMINMAXINFO:{auto* m=reinterpret_cast<MINMAXINFO*>(lp);m->ptMinTrackSize={s->px(780),s->px(420)};return 0;}
    case WM_PAINT:paint(*s);return 0;
    case WM_ERASEBKGND:return 1;
    case WM_SETTINGCHANGE:case WM_THEMECHANGED:theme(*s);return 0;
    case WM_CTLCOLORSTATIC:{auto dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,s->fg());SetBkMode(dc,TRANSPARENT);return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));}
    case WM_DRAWITEM:{
        auto* d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);if(d->CtlType!=ODT_BUTTON)break;
        auto r=d->rcItem;bool disabled=(d->itemState&ODS_DISABLED)!=0;
        COLORREF fill=disabled?s->panel():(d->CtlID==Extract?(s->dark?RGB(153,197,255):RGB(0,95,184)):(d->itemState&ODS_SELECTED?RGB(125,125,125):s->panel()));
        HBRUSH b=CreateSolidBrush(fill);HPEN p=CreatePen(PS_SOLID,1,s->dark?RGB(85,85,85):RGB(205,205,205));
        auto oldb=SelectObject(d->hDC,b),oldp=SelectObject(d->hDC,p);RoundRect(d->hDC,r.left,r.top,r.right,r.bottom,s->px(8),s->px(8));SelectObject(d->hDC,oldb);SelectObject(d->hDC,oldp);DeleteObject(b);DeleteObject(p);
        SetBkMode(d->hDC,TRANSPARENT);SetTextColor(d->hDC,disabled?RGB(125,125,125):(d->CtlID==Extract?(s->dark?RGB(20,44,71):RGB(255,255,255)):s->fg()));
        wchar_t text[64]{};GetWindowTextW(d->hwndItem,text,64);DrawTextW(d->hDC,text,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        if(d->itemState&ODS_FOCUS){InflateRect(&r,-3,-3);DrawFocusRect(d->hDC,&r);}return TRUE;}
    case WM_COMMAND:try{
        if(LOWORD(wp)==Search){
            if(HIWORD(wp)==EN_CHANGE && !s->resetting && !s->busy && s->search){SetTimer(hwnd,2,250,nullptr);}
            return 0;
        }
        command(*s,LOWORD(wp));
    }catch(const std::exception& e){MessageBoxW(hwnd,wide(e.what()).c_str(),L"chaos.zip",MB_ICONERROR);}return 0;
    case WM_CONTEXTMENU:if(reinterpret_cast<HWND>(wp)==s->list){try{context_menu(*s,lp);}catch(const std::exception& e){MessageBoxW(hwnd,wide(e.what()).c_str(),L"chaos.zip",MB_ICONERROR);}return 0;}break;
    case WM_DROPFILES:{
        auto drop=reinterpret_cast<HDROP>(wp);struct Finish{HDROP h;~Finish(){DragFinish(h);}} finish{drop};
        try{std::vector<fs::path> paths;UINT count=DragQueryFileW(drop,0xFFFFFFFF,nullptr,0);
            paths.reserve(count);for(UINT i=0;i<count;++i){UINT n=DragQueryFileW(drop,i,nullptr,0);std::wstring path(n+1,L'\0');DragQueryFileW(drop,i,path.data(),n+1);path.resize(n);if(!path.empty())paths.emplace_back(std::move(path));}
            dropped(*s,std::move(paths));
        }catch(const std::exception& e){MessageBoxW(hwnd,wide(e.what()).c_str(),L"chaos.zip",MB_ICONERROR);}return 0;}
    case WM_NOTIFY:{
        auto* h=reinterpret_cast<NMHDR*>(lp);
        if(h->idFrom==Entries && h->code==LVN_COLUMNCLICK && !s->busy){
            auto column=reinterpret_cast<NMLISTVIEW*>(lp)->iSubItem;
            rebuild(*s,s->directory,read_edit(hwnd,Search),column,s->sortColumn==column?!s->descending:false);return 0;
        }
        if(h->idFrom==Entries && h->code==NM_DBLCLK){
            open_folder(*s,reinterpret_cast<NMITEMACTIVATE*>(lp)->iItem);return 0;
        }
        if(h->idFrom==Entries && h->code==LVN_KEYDOWN && !s->busy){
            auto key=reinterpret_cast<NMLVKEYDOWN*>(lp)->wVKey;
            if(key==VK_RETURN)open_folder(*s,ListView_GetNextItem(s->list,-1,LVNI_FOCUSED));
            if(key==VK_BACK)SendMessageW(hwnd,WM_COMMAND,Up,0);
            if(key==VK_DELETE)SendMessageW(hwnd,WM_COMMAND,Remove,0);
            if(key=='A' && (GetKeyState(VK_CONTROL)&0x8000))ListView_SetItemState(s->list,-1,LVIS_SELECTED,LVIS_SELECTED);
            return 0;
        }
        if(h->idFrom==Entries && h->code==LVN_GETDISPINFOW){
            auto* d=reinterpret_cast<NMLVDISPINFOW*>(lp);auto i=d->item.iItem;
            if((d->item.mask&LVIF_TEXT)&&i>=0&&s->pageStart+static_cast<size_t>(i)<s->rows.size()){
                auto& row=s->rows[s->pageStart+static_cast<size_t>(i)];
                const Entry* e=row.index?&s->entries[*row.index]:nullptr;
                std::wstring text;
                switch(d->item.iSubItem){
                    case 0:text=row.name;break;
                    case 1:if(e&&!row.directory)text=std::to_wstring(e->size);break;
                    case 2:text=row.directory?L"Folder":L"File";break;
                    case 3:if(e&&!row.directory)text=std::to_wstring(e->packed);break;
                    case 4:if(e&&e->encrypted)text=L"Yes";break;
                }
                if(d->item.pszText&&d->item.cchTextMax>0)lstrcpynW(d->item.pszText,text.c_str(),d->item.cchTextMax);
            }return 0;
        }break;}
    case WM_TIMER:{
        if(wp==2){KillTimer(hwnd,2);if(!s->busy)rebuild(*s,s->directory,read_edit(hwnd,Search),s->sortColumn,s->descending);return 0;}
        if(wp!=1)break;
        bool done;{std::lock_guard guard(s->lock);done=s->done;}
        if(done){
            KillTimer(hwnd,1);if(s->worker.joinable())s->worker.join();s->busy=false;
            if(s->closing){DestroyWindow(hwnd);return 0;}
            if(s->error.empty()){
                if(s->pendingReady){
                    if(s->transition==State::Transition::nested){
                        s->parents.push_back({s->current,s->currentFormat,s->directory,s->query});
                        s->nestedTemps.push_back(std::move(s->pendingTemp));
                    }else if(s->transition==State::Transition::parent){
                        s->parents.pop_back();
                        s->nestedTemps.pop_back();
                    }else if(s->transition==State::Transition::normal){
                        s->parents.clear();s->nestedTemps.clear();
                    }
                    s->current=std::move(s->pendingPath);s->currentRevision=s->pendingRevision;s->currentFormat=std::move(s->pendingFormat);s->entries=std::move(s->pending);
                }
                if(s->pendingView)publish_view(*s);else SetWindowTextW(s->status,L"Completed");
                if(!s->pendingExternal.empty()){
                    bool marked=mark_internet_zone(s->pendingExternal);
                    if(marked || MessageBoxW(hwnd,L"The temporary file could not be marked with Windows Internet-zone information. Open anyway?",L"Open archive entry",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES){
                        SHELLEXECUTEINFOW launch{};launch.cbSize=sizeof(launch);launch.hwnd=hwnd;launch.lpVerb=L"open";
                        launch.lpFile=s->pendingExternal.c_str();launch.nShow=SW_SHOWNORMAL;
                        if(ShellExecuteExW(&launch)){
                            auto message=L"Temporary copy retained at "+s->pendingTemp->path.wstring();
                            s->pendingTemp->path.clear();SetWindowTextW(s->status,message.c_str());
                        }else MessageBoxW(hwnd,L"Windows could not open the extracted file.",L"chaos.zip",MB_ICONERROR);
                    }
                }
                if(auto warnings=s->progress.metadata_warnings.load();warnings){auto msg=std::format(L"Completed with {} metadata restoration warnings.",warnings);SetWindowTextW(s->status,msg.c_str());}
                s->pendingTemp.reset();s->pendingExternal.clear();
            }else{
                s->pending.clear();s->pendingRows.clear();s->pendingTemp.reset();s->pendingExternal.clear();
                s->resetting=true;SetWindowTextW(s->search,s->query.c_str());s->resetting=false;
                SetWindowTextW(s->status,s->progress.cancel?L"Cancelled":L"Operation failed");
                if(!s->progress.cancel)MessageBoxW(hwnd,s->error.c_str(),L"chaos.zip",MB_ICONERROR);
            }
            SendMessageW(s->meter,PBM_SETPOS,0,0);
            SetWindowTextW(s->metrics,L"");
            controls(*s);InvalidateRect(hwnd,nullptr,FALSE);
        }else update_progress(*s);return 0;}
    case WM_CLOSE:if(s->busy){s->closing=true;s->progress.cancel=true;return 0;}DestroyWindow(hwnd);return 0;
    case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    if(!supported()){MessageBoxW(nullptr,L"Windows 11 25H2 (build 26200) or newer is required.",L"chaos.zip",MB_ICONERROR);return 1;}
    try{winrt::init_apartment(winrt::apartment_type::single_threaded);}catch(...){return 1;}
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_LISTVIEW_CLASSES|ICC_STANDARD_CLASSES|ICC_PROGRESS_CLASS};InitCommonControlsEx(&cc);
    State s;
    WNDCLASSW wc{};wc.hInstance=instance;wc.lpfnWndProc=wnd;wc.lpszClassName=L"chaoszip.Main";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
    if(!RegisterClassW(&wc))return 1;
    HWND hwnd=CreateWindowW(wc.lpszClassName,L"chaos.zip",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,900,620,nullptr,nullptr,instance,&s);
    if(!hwnd)return 1;ShowWindow(hwnd,show);UpdateWindow(hwnd);
    int argc{};auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);if(argv){
        try{
            if(argc==2 && fs::is_regular_file(argv[1]))open_archive(s,argv[1]);
            else if(argc>1){std::vector<fs::path> paths;for(int i=1;i<argc;++i)paths.emplace_back(argv[i]);dropped(s,std::move(paths));}
        }catch(const std::exception& e){MessageBoxW(hwnd,wide(e.what()).c_str(),L"chaos.zip",MB_ICONERROR);}
        LocalFree(argv);
    }
    ACCEL keys[]={{FVIRTKEY|FCONTROL,'O',Open},{FVIRTKEY|FCONTROL,'N',Create},{FVIRTKEY|FCONTROL,'W',CloseArchive},
        {FVIRTKEY|FCONTROL|FSHIFT,'N',NewFolder},{FVIRTKEY,VK_F2,Rename},{FVIRTKEY,VK_F5,Refresh},{FVIRTKEY,VK_ESCAPE,Cancel},
        {FVIRTKEY|FALT,VK_RETURN,Properties}};
    HACCEL accel=CreateAcceleratorTableW(keys,static_cast<int>(std::size(keys)));
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){
        if(msg.message==WM_KEYDOWN&&GetFocus()==s.list&&!s.busy){
            if((GetKeyState(VK_CONTROL)&0x8000)&&msg.wParam=='C'){SendMessageW(hwnd,WM_COMMAND,CopyPaths,0);continue;}
            if((GetKeyState(VK_CONTROL)&0x8000)&&msg.wParam=='A'){SendMessageW(hwnd,WM_COMMAND,SelectAll,0);continue;}
        }
        if(accel&&TranslateAcceleratorW(hwnd,accel,&msg))continue;
        if(!IsDialogMessageW(hwnd,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }
    if(accel)DestroyAcceleratorTable(accel);
    return static_cast<int>(msg.wParam);
}
