#include "archive.hpp"
#include "browser.hpp"
#include "dialogs.h"
#include <Windows.h>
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

using Microsoft::WRL::ComPtr;
using namespace chaoszip;
namespace {
enum {Open=100,Create,Add,Remove,Extract,Test,Cancel,Entries,Status,PreviousPage,NextPage,Up,Address,Search};
struct Revision {
    uintmax_t size{};
    fs::file_time_type modified{};
    auto operator==(const Revision&)const -> bool = default;
};
Revision revision(const fs::path& path){return {fs::file_size(path),fs::last_write_time(path)};}
void check_revision(const fs::path& path,const Revision& expected){
    if(revision(path)!=expected)throw std::runtime_error("The archive changed on disk. Reopen it before continuing.");
}
struct State {
    HWND hwnd{},list{},status{},previous{},next{},up{},address{},search{};
    std::array<HWND,7> buttons{};
    UINT dpi=96;bool dark=false,busy=false,done=false,closing=false;
    fs::path current,pendingPath;
    std::vector<Entry> entries,pending;
    std::vector<BrowserRow> rows;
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
    MoveWindow(s.list,margin,s.px(174),std::max(1,w-2*margin),std::max(1,h-s.px(218)),TRUE);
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
    EnableWindow(GetDlgItem(dlg,IDC_PASSWORD),format->password);
    EnableWindow(GetDlgItem(dlg,IDC_HEADERS),format->header_encryption);
    if(!format->header_encryption)CheckDlgButton(dlg,IDC_HEADERS,BST_UNCHECKED);
    if(!format->password)SetDlgItemTextW(dlg,IDC_PASSWORD,L"");
    SendDlgItemMessageW(dlg,IDC_LEVEL,CB_SETCURSEL,0,0);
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
        format_controls(dlg,*state);return TRUE;
    }
    if(msg==WM_COMMAND && state){
        if(LOWORD(wp)==IDC_FORMAT && HIWORD(wp)==CBN_SELCHANGE){format_controls(dlg,*state);return TRUE;}
        if(LOWORD(wp)==IDOK){
            try{
                const auto* format=selected_format(dlg,*state);if(!format)return TRUE;
                auto& opts=state->options;
                opts.format=format->name;
                state->extension=format->extensions.empty()?std::wstring{}:format->extensions.front();
                auto level=SendDlgItemMessageW(dlg,IDC_LEVEL,CB_GETCURSEL,0,0);
                opts.level=format->compression_level && level>0?std::optional{static_cast<unsigned>(level-1)}:std::nullopt;
                auto password=format->password?read_edit(dlg,IDC_PASSWORD):std::wstring{};
                opts.encrypt_headers=format->header_encryption && IsDlgButtonChecked(dlg,IDC_HEADERS)==BST_CHECKED;
                if(opts.encrypt_headers && password.empty()){
                    MessageBoxW(dlg,L"Enter a password to encrypt file names.",L"chaos.zip",MB_ICONINFORMATION);return TRUE;
                }
                if(!password.empty())opts.password=std::move(password);else opts.password.reset();
            }catch(...){EndDialog(dlg,IDCANCEL);return TRUE;}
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
void rebuild(State& s){
    s.rows=browse(s.entries,BrowserOptions{.directory=s.directory,.query=s.query,.sort_column=s.sortColumn,.descending=s.descending});
    s.pageStart=0;
    auto address=s.directory.empty()?std::wstring(L"\\"):L"\\"+s.directory;
    SetWindowTextW(s.address,address.c_str());
    EnableWindow(s.up,!s.busy&&!s.directory.empty());
    show_page(s);
}
void navigate(State& s,std::wstring path){
    s.directory=std::move(path);s.query.clear();s.resetting=true;
    SetWindowTextW(s.search,L"");s.resetting=false;rebuild(s);
}
std::vector<uint32_t> selection(State& s){
    std::vector<BrowserRow> rows;
    for(int i=-1;(i=ListView_GetNextItem(s.list,i,LVNI_SELECTED))!=-1;){
        auto index=s.pageStart+static_cast<size_t>(i);
        if(index<s.rows.size())rows.push_back(s.rows[index]);
    }
    return selected_indices(s.entries,rows);
}
void open_folder(State& s,int item){
    if(s.busy||item<0)return;
    const auto index=s.pageStart+static_cast<size_t>(item);
    if(index<s.rows.size()&&s.rows[index].directory)navigate(s,s.rows[index].path);
}
void controls(State& s){
    const bool opened=!s.current.empty();
    EnableWindow(s.buttons[Open-Open],!s.busy);
    EnableWindow(s.buttons[Create-Open],!s.busy);
    for(int id:{Add,Remove,Extract,Test})EnableWindow(s.buttons[id-Open],!s.busy&&opened);
    EnableWindow(s.buttons[Cancel-Open],s.busy);
    EnableWindow(s.search,!s.busy&&opened);
    EnableWindow(s.up,!s.busy&&!s.directory.empty());
    EnableWindow(s.previous,!s.busy&&s.pageStart>0);
    EnableWindow(s.next,!s.busy&&s.pageStart+pageSize<s.rows.size());
}
void load_pending(State& s,const fs::path& path,const ReadOptions& options={}){
    auto stamp=revision(path);
    auto listing=chaoszip::inspect(path,s.progress,options);
    check_revision(path,stamp);
    s.pending=std::move(listing.entries);s.pendingFormat=std::move(listing.format);
    s.pendingPath=path;s.pendingRevision=stamp;s.pendingReady=true;
}
using Job=std::move_only_function<void()>;
void start(State& s,std::wstring text,Job job){
    if(s.busy)return;
    s.progress.total=0;s.progress.completed=0;s.progress.cancel=false;s.error.clear();s.done=false;s.pendingReady=false;s.busy=true;s.message=std::move(text);controls(s);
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
        load_pending(s,path,ReadOptions{.password=prompt_for(s.hwnd),.format=format});
    });
}
void command(State& s,int id){
    if(id==Cancel){s.progress.cancel=true;return;}
    if(s.busy)return;
    if(id==PreviousPage && s.pageStart>=pageSize){s.pageStart-=pageSize;show_page(s);return;}
    if(id==NextPage && s.pageStart+pageSize<s.rows.size()){s.pageStart+=pageSize;show_page(s);return;}
    if(id==Up){navigate(s,parent_directory(s.directory));return;}
    if(id==Open){if(auto chosen=choose_archive(s.hwnd))open_archive(s,std::move(chosen->path),std::move(chosen->format));}
    if(id==Create){
        int choice=MessageBoxW(s.hwnd,L"Select folders? Choose No to select files.",L"Create archive",MB_YESNOCANCEL|MB_ICONQUESTION);
        if(choice==IDCANCEL)return;
        auto files=select_files(s.hwnd,true,choice==IDYES);if(files.empty())return;
        auto options=ask_create_options(s.hwnd);if(!options)return;
        auto dest=save_file(s.hwnd,options->options.format,options->extension);if(dest.empty())return;
        auto conflict=Conflict::fail;
        if(fs::exists(dest)){
            if(MessageBoxW(s.hwnd,L"Replace the existing archive after creation succeeds?",L"Create archive",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
            conflict=Conflict::replace;
        }
        start(s,L"Creating archive",[&s,files=std::move(files),dest=std::move(dest),conflict,options=std::move(options->options)]() mutable {
            struct Wipe {
                std::optional<std::wstring>& value;
                ~Wipe(){if(value && !value->empty())SecureZeroMemory(value->data(),value->size()*sizeof(wchar_t));}
            } wipe{options.password};
            chaoszip::create(dest,files,s.progress,conflict,options);
            load_pending(s,dest,ReadOptions{.password=[&options]{return options.password;},.format=options.format});
        });
    }
    if(id==Add && !s.current.empty()){
        int choice=MessageBoxW(s.hwnd,L"Add folders? Choose No to add files.",L"Add to archive",MB_YESNOCANCEL|MB_ICONQUESTION);
        if(choice==IDCANCEL)return;
        auto files=select_files(s.hwnd,true,choice==IDYES);if(files.empty())return;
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
    if(id==Extract && !s.current.empty()){
        auto indices=selection(s);
        if(!indices.empty()){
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
        s->previous=CreateWindowW(L"BUTTON",L"Previous",WS_CHILD|WS_VISIBLE|WS_TABSTOP,0,0,0,0,hwnd,reinterpret_cast<HMENU>(PreviousPage),nullptr,nullptr);
        s->next=CreateWindowW(L"BUTTON",L"Next",WS_CHILD|WS_VISIBLE|WS_TABSTOP,0,0,0,0,hwnd,reinterpret_cast<HMENU>(NextPage),nullptr,nullptr);
        EnableWindow(s->previous,FALSE);EnableWindow(s->next,FALSE);
        for(auto c:s->buttons)SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        for(auto c:{s->up,s->address,s->search,s->previous,s->next})SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        SendMessageW(s->list,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        SendMessageW(s->status,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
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
            if(HIWORD(wp)==EN_CHANGE && !s->resetting && !s->busy && s->search){s->query=read_edit(hwnd,Search);rebuild(*s);}
            return 0;
        }
        command(*s,LOWORD(wp));
    }catch(const std::exception& e){MessageBoxW(hwnd,wide(e.what()).c_str(),L"chaos.zip",MB_ICONERROR);}return 0;
    case WM_DROPFILES:{auto drop=reinterpret_cast<HDROP>(wp);UINT n=DragQueryFileW(drop,0,nullptr,0);std::wstring path(n+1,L'\0');DragQueryFileW(drop,0,path.data(),n+1);DragFinish(drop);path.resize(n);if(!s->busy&&!path.empty())open_archive(*s,path);return 0;}
    case WM_NOTIFY:{
        auto* h=reinterpret_cast<NMHDR*>(lp);
        if(h->idFrom==Entries && h->code==LVN_COLUMNCLICK && !s->busy){
            auto column=reinterpret_cast<NMLISTVIEW*>(lp)->iSubItem;
            if(s->sortColumn==column)s->descending=!s->descending;else{s->sortColumn=column;s->descending=false;}
            rebuild(*s);return 0;
        }
        if(h->idFrom==Entries && h->code==NM_DBLCLK){
            open_folder(*s,reinterpret_cast<NMITEMACTIVATE*>(lp)->iItem);return 0;
        }
        if(h->idFrom==Entries && h->code==LVN_KEYDOWN && !s->busy){
            auto key=reinterpret_cast<NMLVKEYDOWN*>(lp)->wVKey;
            if(key==VK_RETURN)open_folder(*s,ListView_GetNextItem(s->list,-1,LVNI_FOCUSED));
            if(key==VK_BACK)navigate(*s,parent_directory(s->directory));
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
        if(wp!=1)break;
        bool done;{std::lock_guard guard(s->lock);done=s->done;}
        if(done){
            KillTimer(hwnd,1);if(s->worker.joinable())s->worker.join();s->busy=false;
            if(s->closing){DestroyWindow(hwnd);return 0;}
            if(s->error.empty()){
                if(s->pendingReady){
                    bool keep=s->message==L"Updating archive" && s->current==s->pendingPath;
                    s->current=std::move(s->pendingPath);s->currentRevision=s->pendingRevision;s->currentFormat=std::move(s->pendingFormat);s->entries=std::move(s->pending);
                    if(keep)rebuild(*s);else navigate(*s,{});
                }else SetWindowTextW(s->status,L"Completed");
            }else{SetWindowTextW(s->status,s->progress.cancel?L"Cancelled":L"Operation failed");MessageBoxW(hwnd,s->error.c_str(),L"chaos.zip",MB_ICONERROR);}
            controls(*s);InvalidateRect(hwnd,nullptr,FALSE);
        }else{
            auto total=s->progress.total.load(),n=s->progress.completed.load();
            auto text=s->progress.cancel?std::wstring(L"Cancelling…"):s->message+(total?L"  "+std::to_wstring(static_cast<int>(std::min(100.0,100.0*static_cast<double>(n)/static_cast<double>(total))))+L"%":L"…");
            SetWindowTextW(s->status,text.c_str());
        }return 0;}
    case WM_CLOSE:if(s->busy){s->closing=true;s->progress.cancel=true;return 0;}DestroyWindow(hwnd);return 0;
    case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    if(!supported()){MessageBoxW(nullptr,L"Windows 11 25H2 (build 26200) or newer is required.",L"chaos.zip",MB_ICONERROR);return 1;}
    try{winrt::init_apartment(winrt::apartment_type::single_threaded);}catch(...){return 1;}
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_LISTVIEW_CLASSES|ICC_STANDARD_CLASSES};InitCommonControlsEx(&cc);
    State s;
    WNDCLASSW wc{};wc.hInstance=instance;wc.lpfnWndProc=wnd;wc.lpszClassName=L"chaoszip.Main";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
    if(!RegisterClassW(&wc))return 1;
    HWND hwnd=CreateWindowW(wc.lpszClassName,L"chaos.zip",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,900,620,nullptr,nullptr,instance,&s);
    if(!hwnd)return 1;ShowWindow(hwnd,show);UpdateWindow(hwnd);
    int argc{};auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);if(argv){if(argc>1)open_archive(s,argv[1]);LocalFree(argv);}
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){if(!IsDialogMessageW(hwnd,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}
    return static_cast<int>(msg.wParam);
}
