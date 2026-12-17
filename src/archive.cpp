#include "archive.hpp"
#include <Windows.h>
#include <propidl.h>
#include <oleauto.h>
#include <wrl/client.h>
#include <Common/MyInitGuid.h>
#include <7zip/Archive/IArchive.h>
#include <7zip/IPassword.h>
#include <mutex>
#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
#include <memory>
#include <set>
#include <stdexcept>
#include <format>
#include <concepts>
#include <source_location>
#include <bit>
#include <array>
#include <string_view>

namespace chaoszip {
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT hr, std::string_view operation,
           std::source_location where = std::source_location::current()) {
    if (hr != S_OK) throw std::runtime_error(std::format("{} (HRESULT 0x{:08X}, line {})",
        operation, static_cast<uint32_t>(hr), where.line()));
}
HRESULT last_error() noexcept { return HRESULT_FROM_WIN32(GetLastError()); }
struct Variant {
    PROPVARIANT v{};
    ~Variant(){ PropVariantClear(&v); }
};
template<class D, std::derived_from<IUnknown> I, const GUID* Id, class... Extra> class Ref : public I, public Extra... {
    std::atomic<ULONG> refs_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) noexcept override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (id==IID_IUnknown || id==*Id) *out=static_cast<I*>(this);
        else if constexpr (std::derived_from<I,IProgress>) {
            if(id==IID_IProgress) *out=static_cast<IProgress*>(this);
        }
        if constexpr (std::derived_from<I,ISequentialInStream>) {
            if(id==IID_ISequentialInStream) *out=static_cast<ISequentialInStream*>(this);
        }
        if constexpr (std::derived_from<I,ISequentialOutStream>) {
            if(id==IID_ISequentialOutStream) *out=static_cast<ISequentialOutStream*>(this);
        }
        if constexpr ((std::same_as<Extra,ICryptoGetTextPassword> || ...)) {
            if(id==IID_ICryptoGetTextPassword) *out=static_cast<ICryptoGetTextPassword*>(this);
        }
        if constexpr ((std::same_as<Extra,ICryptoGetTextPassword2> || ...)) {
            if(id==IID_ICryptoGetTextPassword2) *out=static_cast<ICryptoGetTextPassword2*>(this);
        }
        if(!*out) return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        auto n=--refs_; if(!n) delete static_cast<D*>(this); return n;
    }
};
struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE value):h(value){}
    ~Handle(){if(h!=INVALID_HANDLE_VALUE) CloseHandle(h);}
    Handle(const Handle&)=delete;
};
HRESULT seek(HANDLE h, Int64 offset, UInt32 origin, UInt64* pos) noexcept {
    if(origin>FILE_END) return E_INVALIDARG;
    LARGE_INTEGER d{},p{}; d.QuadPart=offset;
    if(!SetFilePointerEx(h,d,&p,origin)) return last_error();
    if(pos) *pos=static_cast<UInt64>(p.QuadPart);
    return S_OK;
}
class In final:public Ref<In,IInStream,&IID_IInStream> {
    Handle file_;
public:
    explicit In(const fs::path& p):file_(CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr)){
        if(file_.h==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open input");
        BY_HANDLE_FILE_INFORMATION i{};
        if(!GetFileInformationByHandle(file_.h,&i) || (i.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
            throw std::runtime_error("Input is not a regular file");
    }
    HRESULT STDMETHODCALLTYPE Read(void* data,UInt32 size,UInt32* done) noexcept override {
        DWORD n=0; BOOL ok=ReadFile(file_.h,data,size,&n,nullptr); if(done)*done=n; return ok?S_OK:last_error();
    }
    HRESULT STDMETHODCALLTYPE Seek(Int64 offset,UInt32 origin,UInt64* pos) noexcept override {return seek(file_.h,offset,origin,pos);}
};
class Out final:public Ref<Out,IOutStream,&IID_IOutStream> {
    Handle file_;
public:
    explicit Out(const fs::path& p):file_(CreateFileW(p.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr)){
        if(file_.h==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create output (existing files are never overwritten)");
    }
    HRESULT STDMETHODCALLTYPE Write(const void* data,UInt32 size,UInt32* done) noexcept override {
        DWORD n=0; BOOL ok=WriteFile(file_.h,data,size,&n,nullptr); if(done)*done=n; return ok?S_OK:last_error();
    }
    HRESULT STDMETHODCALLTYPE Seek(Int64 offset,UInt32 origin,UInt64* pos) noexcept override {return seek(file_.h,offset,origin,pos);}
    HRESULT STDMETHODCALLTYPE SetSize(UInt64 size) noexcept override {
        if(!std::in_range<Int64>(size))return E_INVALIDARG;
        UInt64 old{}; auto hr=seek(file_.h,0,FILE_CURRENT,&old); if(FAILED(hr))return hr;
        hr=seek(file_.h,static_cast<Int64>(size),FILE_BEGIN,nullptr); if(FAILED(hr))return hr;
        if(!SetEndOfFile(file_.h))return last_error();
        return seek(file_.h,static_cast<Int64>(old),FILE_BEGIN,nullptr);
    }
};
struct Library {
    HMODULE module{};
    using CreateFn=HRESULT(WINAPI*)(const GUID*,const GUID*,void**);
    using CountFn=HRESULT(WINAPI*)(UInt32*);
    using PropertyFn=HRESULT(WINAPI*)(UInt32,PROPID,PROPVARIANT*);
    CreateFn create{}; CountFn count{}; PropertyFn property{};
    Library(){
        std::wstring path(32768,L'\0');
        DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
        if(!n || n>=path.size())throw std::runtime_error("Cannot locate executable");
        path.resize(n);
        auto dll=fs::path(path).parent_path()/L"7z.dll";
        module=LoadLibraryExW(dll.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!module)throw std::runtime_error("Place the matching official 7z.dll beside the executable");
        create=reinterpret_cast<CreateFn>(GetProcAddress(module,"CreateObject"));
        count=reinterpret_cast<CountFn>(GetProcAddress(module,"GetNumberOfFormats"));
        property=reinterpret_cast<PropertyFn>(GetProcAddress(module,"GetHandlerProperty2"));
        if(!create || !count || !property){FreeLibrary(module);throw std::runtime_error("Invalid 7-Zip engine");}
    }
    ~Library(){FreeLibrary(module);}
    Library(const Library&)=delete;
};
std::wstring string_prop(IInArchive& a,UInt32 i,PROPID id){
    Variant p; check(a.GetProperty(i,id,&p.v),"Get property");
    return p.v.vt==VT_BSTR && p.v.bstrVal ? std::wstring(p.v.bstrVal,SysStringLen(p.v.bstrVal)):L"";
}
bool bool_prop(IInArchive& a,UInt32 i,PROPID id){
    Variant p;check(a.GetProperty(i,id,&p.v),"Get property");return p.v.vt==VT_BOOL && p.v.boolVal!=VARIANT_FALSE;
}
bool present(IInArchive& a,UInt32 i,PROPID id){
    Variant p;check(a.GetProperty(i,id,&p.v),"Get property");
    return p.v.vt!=VT_EMPTY && p.v.vt!=VT_NULL &&
        !(p.v.vt==VT_BSTR && (!p.v.bstrVal || !SysStringLen(p.v.bstrVal))) &&
        !(p.v.vt==VT_BOOL && p.v.boolVal==VARIANT_FALSE);
}
uint64_t size_prop(IInArchive& a,UInt32 i,PROPID id){
    Variant p;check(a.GetProperty(i,id,&p.v),"Get property");
    if(p.v.vt==VT_UI8)return p.v.uhVal.QuadPart;
    if(p.v.vt==VT_UI4)return p.v.ulVal;
    return 0;
}
Entry entry(IInArchive& a,UInt32 i){
    auto p=string_prop(a,i,kpidPath);if(p.empty())p=string_prop(a,i,kpidName);
    if(p.empty())p=L"content";
    return {std::move(p),size_prop(a,i,kpidSize),bool_prop(a,i,kpidIsDir),size_prop(a,i,kpidPackSize),bool_prop(a,i,kpidEncrypted)};
}
// The supplied password is scoped to one operation, never persisted by the application.
struct PasswordContext {
    const PasswordPrompt& prompt;
    Progress& progress;
    std::mutex mutex;
    std::optional<std::wstring> value;
    bool requested=false;
    PasswordContext(const PasswordPrompt& p, Progress& job):prompt(p),progress(job){}
    ~PasswordContext(){if(value && !value->empty())SecureZeroMemory(value->data(),value->size()*sizeof(wchar_t));}
    HRESULT get(BSTR* out) noexcept {
        if(!out)return E_POINTER;
        *out=nullptr;
        try {
            std::lock_guard guard(mutex);
            if(progress.cancel)return E_ABORT;
            if(!requested){requested=true;if(prompt)value=prompt();}
            if(!value)return E_ABORT;
            if(!std::in_range<UINT>(value->size()))return E_INVALIDARG;
            *out=SysAllocStringLen(value->data(),static_cast<UINT>(value->size()));
            return *out?S_OK:E_OUTOFMEMORY;
        } catch(...) {return E_FAIL;}
    }
};
class OpenCallback final:public Ref<OpenCallback,IArchiveOpenCallback,&IID_IArchiveOpenCallback,ICryptoGetTextPassword>{
    Progress& p_;PasswordContext& password_;
public:
    OpenCallback(Progress& p,PasswordContext& password):p_(p),password_(password){}
    HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* out) noexcept override{return password_.get(out);}
    HRESULT STDMETHODCALLTYPE SetTotal(const UInt64*,const UInt64*) noexcept override{return p_.cancel?E_ABORT:S_OK;}
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64*,const UInt64*) noexcept override{return p_.cancel?E_ABORT:S_OK;}
};
struct Session {
    Library lib;
    ComPtr<IInStream> stream;
    ComPtr<IInArchive> arc;
    Session(const fs::path& path,Progress& progress,PasswordContext& password){
        stream.Attach(new In(path)); UInt32 count{}; check(lib.count(&count),"Enumerate formats");
        ComPtr<IArchiveOpenCallback> cb;cb.Attach(new OpenCallback(progress,password));
        for(UInt32 i=0;i<count && !progress.cancel;++i){
            Variant id;
            if(lib.property(i,NArchive::NHandlerPropID::kClassID,&id.v)!=S_OK ||
               id.v.vt!=VT_BSTR || !id.v.bstrVal || SysStringByteLen(id.v.bstrVal)!=sizeof(GUID))continue;
            std::array<std::byte,sizeof(GUID)> bytes{};
            std::memcpy(bytes.data(),id.v.bstrVal,bytes.size());
            const auto cls=std::bit_cast<GUID>(bytes);
            ComPtr<IInArchive> candidate;
            if(lib.create(&cls,&IID_IInArchive,reinterpret_cast<void**>(candidate.GetAddressOf()))!=S_OK || !candidate)continue;
            check(stream->Seek(0,FILE_BEGIN,nullptr),"Rewind archive");
            if(candidate->Open(stream.Get(),nullptr,cb.Get())==S_OK){arc=std::move(candidate);return;}
            candidate->Close();
            if(password.requested)throw std::runtime_error(password.value?"Cannot open encrypted archive; check password or archive integrity":"Password required or cancelled");
        }
        throw std::runtime_error(progress.cancel?"Cancelled":"Unsupported or damaged archive");
    }
    ~Session(){if(arc)arc->Close();}
};
HRESULT progress_total(Progress& p,UInt64 n) noexcept{p.total=n;return p.cancel?E_ABORT:S_OK;}
HRESULT progress_done(Progress& p,const UInt64* n) noexcept{if(n)p.completed=*n;return p.cancel?E_ABORT:S_OK;}
void directory(const fs::path& p){
    if(!CreateDirectoryW(p.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)
        throw std::runtime_error("Cannot create directory");
    DWORD attr=GetFileAttributesW(p.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_DIRECTORY) || (attr&FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("Unsafe extraction directory");
}
// Check every existing ancestor. This is not a race-proof handle-relative sandbox.
void directory_tree(const fs::path& path){
    auto full=fs::absolute(path).lexically_normal();
    auto p=full.root_path();
    for(const auto& part:full.relative_path()){p/=part;directory(p);}
}
DWORD attributes(const fs::path& p){
    auto attr=GetFileAttributesW(p.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES){
        auto error=GetLastError();
        if(error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)
            throw std::runtime_error("Cannot inspect output path");
    }else if(attr&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE)){
        throw std::runtime_error("Unsafe output path");
    }
    return attr;
}
fs::path temporary_sibling(const fs::path& path){
    GUID id{};check(CoCreateGuid(&id),"Create temporary name");
    wchar_t name[40]{};if(!StringFromGUID2(id,name,40))throw std::runtime_error("Cannot name temporary file");
    return path.parent_path()/(std::format(L".chaoszip-{}.tmp",name));
}
struct StagedFile {
    fs::path temporary;
    fs::path destination;
    ComPtr<IOutStream> stream;
    StagedFile(const fs::path& dest):temporary(temporary_sibling(dest)),destination(dest){
        stream.Attach(new Out(temporary));
    }
    ~StagedFile(){stream.Reset();if(!temporary.empty())DeleteFileW(temporary.c_str());}
    void commit(Conflict conflict){
        stream.Reset();
        auto attr=attributes(destination);
        if(attr!=INVALID_FILE_ATTRIBUTES){
            if(attr&FILE_ATTRIBUTE_DIRECTORY)throw std::runtime_error("Output conflicts with a directory");
            if(conflict==Conflict::skip)return;
            if(conflict==Conflict::fail)throw std::runtime_error("Output already exists");
        }
        if(conflict==Conflict::rename && attr!=INVALID_FILE_ATTRIBUTES){
            auto original=destination;
            uint64_t suffix=1;
            for(;;){
                destination=original.parent_path()/(std::format(L"{} ({}){}",original.stem().wstring(),suffix++,original.extension().wstring()));
                if(MoveFileExW(temporary.c_str(),destination.c_str(),MOVEFILE_WRITE_THROUGH)){
                    temporary.clear();return;
                }
                auto error=GetLastError();
                if(error!=ERROR_ALREADY_EXISTS && error!=ERROR_FILE_EXISTS)throw std::runtime_error("Cannot publish renamed output");
            }
        }
        DWORD flags=MOVEFILE_WRITE_THROUGH;
        if(conflict==Conflict::replace)flags|=MOVEFILE_REPLACE_EXISTING;
        if(!MoveFileExW(temporary.c_str(),destination.c_str(),flags)){
            auto err=GetLastError();
            if(conflict==Conflict::skip && (err==ERROR_ALREADY_EXISTS || err==ERROR_FILE_EXISTS))return;
            throw std::runtime_error("Cannot publish output file");
        }
        temporary.clear();
    }
};
class Extract final:public Ref<Extract,IArchiveExtractCallback,&IID_IArchiveExtractCallback,ICryptoGetTextPassword>{
    IInArchive& arc_;fs::path root_;Progress& p_;bool testing_;
    Conflict conflict_;PasswordContext& password_;
    std::unique_ptr<StagedFile> active_;
public:
    bool error=false;
    Extract(IInArchive& a,fs::path root,Progress& p,bool testing,Conflict conflict,PasswordContext& password):arc_(a),root_(std::move(root)),p_(p),testing_(testing),conflict_(conflict),password_(password){}
    HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* out) noexcept override{return password_.get(out);}
    HRESULT STDMETHODCALLTYPE SetTotal(UInt64 n) noexcept override{return progress_total(p_,n);}
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64* n) noexcept override{return progress_done(p_,n);}
    HRESULT STDMETHODCALLTYPE GetStream(UInt32 i,ISequentialOutStream** out,Int32 mode) noexcept override{
        *out=nullptr;active_.reset();if(p_.cancel)return E_ABORT;
        if(testing_ || mode!=NArchive::NExtract::NAskMode::kExtract)return S_OK;
        try{
            if(present(arc_,i,kpidSymLink)||present(arc_,i,kpidHardLink)||present(arc_,i,kpidNtReparse)||
               bool_prop(arc_,i,kpidIsAltStream)||bool_prop(arc_,i,kpidIsAnti)||
               (size_prop(arc_,i,kpidAttrib)&FILE_ATTRIBUTE_REPARSE_POINT))return E_ACCESSDENIED;
            auto e=entry(arc_,i);
            if(e.directory)while(!e.path.empty()&&(e.path.back()==L'/'||e.path.back()==L'\\'))e.path.pop_back();
            auto rel=safe_relative(e.path);auto parent=root_;
            for(const auto& component:rel.parent_path()){parent/=component;directory(parent);}
            auto dest=root_/rel;
            if(e.directory){directory(dest);return S_OK;}
            auto attr=attributes(dest);
            if(attr!=INVALID_FILE_ATTRIBUTES){
                if(attr&FILE_ATTRIBUTE_DIRECTORY)return E_ACCESSDENIED;
                if(conflict_==Conflict::skip)return S_OK;
                if(conflict_==Conflict::fail)return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            }
            active_=std::make_unique<StagedFile>(dest);
            *out=active_->stream.Get();(*out)->AddRef();return S_OK;
        }catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE PrepareOperation(Int32) noexcept override{return p_.cancel?E_ABORT:S_OK;}
    HRESULT STDMETHODCALLTYPE SetOperationResult(Int32 result) noexcept override{
        if(result!=NArchive::NExtract::NOperationResult::kOK){active_.reset();error=true;return E_FAIL;}
        try{if(active_){active_->commit(conflict_);active_.reset();}return S_OK;}
        catch(...){active_.reset();error=true;return E_FAIL;}
    }
};
struct Input {fs::path disk;std::wstring name;uint64_t size;bool directory;};
class Update final:public Ref<Update,IArchiveUpdateCallback,&IID_IArchiveUpdateCallback,ICryptoGetTextPassword2>{
    std::span<const Input> files_;Progress& p_;const CreateOptions& options_;
public:
    Update(std::span<const Input> f,Progress& p,const CreateOptions& options):files_(f),p_(p),options_(options){}
    HRESULT STDMETHODCALLTYPE CryptoGetTextPassword2(Int32* defined,BSTR* out) noexcept override{
        if(!defined || !out)return E_POINTER;
        *defined=options_.password.has_value();*out=nullptr;
        if(p_.cancel)return E_ABORT;
        if(!options_.password)return S_OK;
        if(!std::in_range<UINT>(options_.password->size()))return E_INVALIDARG;
        *out=SysAllocStringLen(options_.password->data(),static_cast<UINT>(options_.password->size()));
        return *out?S_OK:E_OUTOFMEMORY;
    }
private:
    // The ABI-facing methods check the index before calling this accessor.
    [[nodiscard]] const Input& item(UInt32 i) const noexcept {
#if defined(__cpp_lib_span) && __cpp_lib_span >= 202311L
        return files_.at(i); // C++26 checked access when available.
#else
        return files_[i];
#endif
    }
public:
    HRESULT STDMETHODCALLTYPE SetTotal(UInt64 n) noexcept override{return progress_total(p_,n);}
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64* n) noexcept override{return progress_done(p_,n);}
    HRESULT STDMETHODCALLTYPE GetUpdateItemInfo(UInt32 i,Int32* data,Int32* props,UInt32* old) noexcept override{
        if(i>=files_.size())return E_INVALIDARG;
        if(data)*data=1;if(props)*props=1;if(old)*old=static_cast<UInt32>(-1);return p_.cancel?E_ABORT:S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetProperty(UInt32 i,PROPID id,PROPVARIANT* value) noexcept override{
        if(i>=files_.size())return E_INVALIDARG;PropVariantInit(value);const auto& f=item(i);
        switch(id){
        case kpidPath:value->vt=VT_BSTR;value->bstrVal=SysAllocStringLen(f.name.data(),static_cast<UINT>(f.name.size()));if(!value->bstrVal)return E_OUTOFMEMORY;break;
        case kpidIsDir:value->vt=VT_BOOL;value->boolVal=f.directory?VARIANT_TRUE:VARIANT_FALSE;break;
        case kpidSize:value->vt=VT_UI8;value->uhVal.QuadPart=f.size;break;
        default:break;
        }return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStream(UInt32 i,ISequentialInStream** out) noexcept override{
        *out=nullptr;if(p_.cancel)return E_ABORT;if(i>=files_.size())return E_INVALIDARG;
        if(item(i).directory)return S_OK;
        try{*out=new In(item(i).disk);return S_OK;}catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE SetOperationResult(Int32 result) noexcept override{return result==0?S_OK:E_FAIL;}
};
void run_extract(const fs::path& path,const fs::path& root,Progress& p,bool testing,Conflict conflict,const ReadOptions& options){
    PasswordContext password(options.password,p);
    Session s(path,p,password);
    std::vector<UInt32> indices;
    if(!options.indices.empty())indices.assign(options.indices.begin(),options.indices.end());
    if(!indices.empty()){
        std::ranges::sort(indices);
        auto duplicates=std::ranges::unique(indices);indices.erase(duplicates.begin(),duplicates.end());
        UInt32 count{};check(s.arc->GetNumberOfItems(&count),"Count items");
        if(indices.back()>=count)throw std::runtime_error("Selected archive entry no longer exists");
    }
    if(!testing)directory_tree(root);
    auto* callback=new Extract(*s.arc.Get(),testing?root:fs::absolute(root).lexically_normal(),p,testing,conflict,password);
    ComPtr<IArchiveExtractCallback> cb;cb.Attach(callback);
    check(s.arc->Extract(indices.empty()?nullptr:indices.data(),indices.empty()?static_cast<UInt32>(-1):static_cast<UInt32>(indices.size()),testing?1:0,cb.Get()),testing?"Test failed":"Extraction failed; partial output may remain");
    if(callback->error)throw std::runtime_error("Archive item failed");
}
}
std::vector<Entry> list(const fs::path& p,Progress& progress,const ReadOptions& options){
    PasswordContext password(options.password,progress);
    Session s(p,progress,password);UInt32 n{};check(s.arc->GetNumberOfItems(&n),"Count items");
    std::vector<Entry> result;result.reserve(n);progress.total=n;
    for(UInt32 i=0;i<n;++i){if(progress.cancel)throw std::runtime_error("Cancelled");result.push_back(entry(*s.arc.Get(),i));progress.completed=i+1;}
    return result;
}
void extract(const fs::path& a,const fs::path& root,Progress& p,Conflict conflict,const ReadOptions& options){run_extract(a,root,p,false,conflict,options);}
void test(const fs::path& a,Progress& p,const ReadOptions& options){run_extract(a,{},p,true,Conflict::fail,options);}
void create(const fs::path& path,std::span<const fs::path> paths,Progress& progress,Conflict conflict,const CreateOptions& options){
    if(paths.empty())throw std::runtime_error("Select files or folders");
    auto dest=fs::absolute(path).lexically_normal();
    auto destAttr=attributes(dest);
    if(destAttr!=INVALID_FILE_ATTRIBUTES){
        if(destAttr&FILE_ATTRIBUTE_DIRECTORY)throw std::runtime_error("Archive output is a directory");
        if(conflict==Conflict::skip)return;
        if(conflict==Conflict::fail)throw std::runtime_error("Archive already exists");
    }
    std::vector<Input> files;
    struct Less {
        bool operator()(const std::wstring& a,const std::wstring& b)const{
            return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
        }
    };
    std::set<std::wstring,Less> names;
    auto add=[&](const fs::path& p,const fs::path& relative){
        if(progress.cancel)throw std::runtime_error("Cancelled");
        auto name=safe_relative(relative.wstring()).wstring();
        auto attr=attributes(p);
        if(attr==INVALID_FILE_ATTRIBUTES)throw std::runtime_error("Input no longer exists");
        if(CompareStringOrdinal(fs::absolute(p).lexically_normal().c_str(),-1,dest.c_str(),-1,TRUE)==CSTR_EQUAL)
            throw std::runtime_error("Cannot include the output archive in itself");
        if(!names.insert(name).second)throw std::runtime_error("Duplicate archive path");
        if(files.size()==(std::numeric_limits<UInt32>::max)())throw std::runtime_error("7-Zip item index capacity exceeded");
        bool dir=(attr&FILE_ATTRIBUTE_DIRECTORY)!=0;
        files.push_back({p,std::move(name),dir?0:fs::file_size(p),dir});
        return dir;
    };
    for(const auto& selected:paths){
        auto p=fs::absolute(selected).lexically_normal();
        auto root=p.filename();
        if(root.empty())root=p.parent_path().filename();
        if(root.empty())throw std::runtime_error("Select a named folder rather than a volume root");
        if(add(p,root)){
            for(const auto& item:fs::recursive_directory_iterator(p)){
                auto relative=root/item.path().lexically_relative(p);
                add(item.path(),relative);
            }
        }
    }
    if(options.level>9)throw std::invalid_argument("7-Zip compression level must be 0–9");
    if(options.encrypt_headers && (options.format!=Format::seven_zip || !options.password))
        throw std::invalid_argument("Header encryption requires a 7z password");
    constexpr GUID sevenZip={0x23170F69,0x40C1,0x278A,{0x10,0,0,1,0x10,0x07,0,0}};
    constexpr GUID zip={0x23170F69,0x40C1,0x278A,{0x10,0,0,1,0x10,0x01,0,0}};
    const auto& cls=options.format==Format::zip?zip:sevenZip;
    Library lib;ComPtr<IOutArchive> arc;
    check(lib.create(&cls,&IID_IOutArchive,reinterpret_cast<void**>(arc.GetAddressOf())),"Create archive writer");
    ComPtr<ISetProperties> props;
    check(arc->QueryInterface(IID_ISetProperties,reinterpret_cast<void**>(props.GetAddressOf())),"Get compression properties");
    std::array<const wchar_t*,2> propertyNames{L"x",nullptr};
    std::array<PROPVARIANT,2> values{};
    values[0].vt=VT_UI4;values[0].ulVal=options.level;
    UInt32 count=1;
    Variant encryption;
    if(options.format==Format::seven_zip){
        propertyNames[1]=L"he";values[1].vt=VT_BOOL;values[1].boolVal=options.encrypt_headers?VARIANT_TRUE:VARIANT_FALSE;count=2;
    }else if(options.password){
        propertyNames[1]=L"em";encryption.v.vt=VT_BSTR;encryption.v.bstrVal=SysAllocString(L"AES256");
        if(!encryption.v.bstrVal)throw std::bad_alloc();
        values[1]=encryption.v;count=2;
    }
    check(props->SetProperties(propertyNames.data(),values.data(),count),"Set compression properties");
    props.Reset();
    ComPtr<IArchiveUpdateCallback> cb;cb.Attach(new Update(files,progress,options));
    StagedFile out(dest);
    check(arc->UpdateItems(out.stream.Get(),static_cast<UInt32>(files.size()),cb.Get()),"Create archive");
    arc.Reset();
    if(progress.cancel)throw std::runtime_error("Cancelled");
    out.commit(conflict);
}
}
