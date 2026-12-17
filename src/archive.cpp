#include "archive.hpp"
#include <Windows.h>
#include <propidl.h>
#include <oleauto.h>
#include <wrl/client.h>
#include <Common/MyInitGuid.h>
#include <7zip/Archive/IArchive.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
#include <stdexcept>

namespace chaos {
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT hr, const char* operation) {
    if (hr != S_OK) throw std::runtime_error(std::string(operation)+" (HRESULT "+std::to_string(static_cast<unsigned long>(hr))+")");
}
HRESULT last_error() noexcept { return HRESULT_FROM_WIN32(GetLastError()); }
struct Variant {
    PROPVARIANT v{};
    ~Variant(){ PropVariantClear(&v); }
};
template<class D, class I, const GUID* Id> class Ref : public I {
    std::atomic<ULONG> refs_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) noexcept override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (id==IID_IUnknown || id==*Id) *out=static_cast<I*>(this);
        else if constexpr (std::is_base_of_v<IProgress,I>) {
            if(id==IID_IProgress) *out=static_cast<IProgress*>(this);
        }
        if constexpr (std::is_base_of_v<ISequentialInStream,I>) {
            if(id==IID_ISequentialInStream) *out=static_cast<ISequentialInStream*>(this);
        }
        if constexpr (std::is_base_of_v<ISequentialOutStream,I>) {
            if(id==IID_ISequentialOutStream) *out=static_cast<ISequentialOutStream*>(this);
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
        if(size>static_cast<UInt64>(INT64_MAX))return E_INVALIDARG;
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
    return {std::move(p),size_prop(a,i,kpidSize),bool_prop(a,i,kpidIsDir)};
}
class OpenCallback final:public Ref<OpenCallback,IArchiveOpenCallback,&IID_IArchiveOpenCallback>{
    Progress& p_;
public:
    explicit OpenCallback(Progress& p):p_(p){}
    HRESULT STDMETHODCALLTYPE SetTotal(const UInt64*,const UInt64*) noexcept override{return p_.cancel?E_ABORT:S_OK;}
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64*,const UInt64*) noexcept override{return p_.cancel?E_ABORT:S_OK;}
};
struct Session {
    Library lib;
    ComPtr<IInStream> stream;
    ComPtr<IInArchive> arc;
    Session(const fs::path& path,Progress& progress){
        stream.Attach(new In(path)); UInt32 count{}; check(lib.count(&count),"Enumerate formats");
        ComPtr<IArchiveOpenCallback> cb;cb.Attach(new OpenCallback(progress));
        UInt64 scan=1u<<20;
        for(UInt32 i=0;i<count && !progress.cancel;++i){
            Variant id;
            if(lib.property(i,NArchive::NHandlerPropID::kClassID,&id.v)!=S_OK ||
               id.v.vt!=VT_BSTR || !id.v.bstrVal || SysStringByteLen(id.v.bstrVal)!=sizeof(GUID))continue;
            GUID cls{};std::memcpy(&cls,id.v.bstrVal,sizeof cls);
            ComPtr<IInArchive> candidate;
            if(lib.create(&cls,&IID_IInArchive,reinterpret_cast<void**>(candidate.GetAddressOf()))!=S_OK || !candidate)continue;
            check(stream->Seek(0,FILE_BEGIN,nullptr),"Rewind archive");
            if(candidate->Open(stream.Get(),&scan,cb.Get())==S_OK){arc=std::move(candidate);return;}
            candidate->Close();
        }
        throw std::runtime_error(progress.cancel?"Cancelled":"Unsupported, encrypted-header or damaged archive");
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
class Extract final:public Ref<Extract,IArchiveExtractCallback,&IID_IArchiveExtractCallback>{
    IInArchive& arc_;fs::path root_;Progress& p_;bool testing_;
    ComPtr<ISequentialOutStream> active_;
public:
    bool error=false;
    Extract(IInArchive& a,fs::path root,Progress& p,bool testing):arc_(a),root_(std::move(root)),p_(p),testing_(testing){}
    HRESULT STDMETHODCALLTYPE SetTotal(UInt64 n) noexcept override{return progress_total(p_,n);}
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64* n) noexcept override{return progress_done(p_,n);}
    HRESULT STDMETHODCALLTYPE GetStream(UInt32 i,ISequentialOutStream** out,Int32 mode) noexcept override{
        *out=nullptr;active_.Reset();if(p_.cancel)return E_ABORT;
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
            active_.Attach(new Out(dest));*out=active_.Get();(*out)->AddRef();return S_OK;
        }catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE PrepareOperation(Int32) noexcept override{return p_.cancel?E_ABORT:S_OK;}
    HRESULT STDMETHODCALLTYPE SetOperationResult(Int32 result) noexcept override{
        active_.Reset();if(result!=NArchive::NExtract::NOperationResult::kOK){error=true;return E_FAIL;}return S_OK;
    }
};
struct Input {fs::path disk;std::wstring name;uint64_t size;};
class Update final:public Ref<Update,IArchiveUpdateCallback,&IID_IArchiveUpdateCallback>{
    const std::vector<Input>& files_;Progress& p_;
public:
    Update(const std::vector<Input>& f,Progress& p):files_(f),p_(p){}
    HRESULT STDMETHODCALLTYPE SetTotal(UInt64 n) noexcept override{return progress_total(p_,n);}
    HRESULT STDMETHODCALLTYPE SetCompleted(const UInt64* n) noexcept override{return progress_done(p_,n);}
    HRESULT STDMETHODCALLTYPE GetUpdateItemInfo(UInt32 i,Int32* data,Int32* props,UInt32* old) noexcept override{
        if(i>=files_.size())return E_INVALIDARG;
        if(data)*data=1;if(props)*props=1;if(old)*old=static_cast<UInt32>(-1);return p_.cancel?E_ABORT:S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetProperty(UInt32 i,PROPID id,PROPVARIANT* value) noexcept override{
        if(i>=files_.size())return E_INVALIDARG;PropVariantInit(value);const auto& f=files_[i];
        switch(id){
        case kpidPath:value->vt=VT_BSTR;value->bstrVal=SysAllocStringLen(f.name.data(),static_cast<UINT>(f.name.size()));if(!value->bstrVal)return E_OUTOFMEMORY;break;
        case kpidIsDir:value->vt=VT_BOOL;value->boolVal=VARIANT_FALSE;break;
        case kpidSize:value->vt=VT_UI8;value->uhVal.QuadPart=f.size;break;
        default:break;
        }return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStream(UInt32 i,ISequentialInStream** out) noexcept override{
        *out=nullptr;if(p_.cancel)return E_ABORT;if(i>=files_.size())return E_INVALIDARG;
        try{*out=new In(files_[i].disk);return S_OK;}catch(...){return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE SetOperationResult(Int32 result) noexcept override{return result==0?S_OK:E_FAIL;}
};
void run_extract(const fs::path& path,const fs::path& root,Progress& p,bool testing){
    Session s(path,p);
    if(!testing){
        if(!CreateDirectoryW(root.c_str(),nullptr))throw std::runtime_error("Choose a new extraction directory");
    }
    auto* callback=new Extract(*s.arc.Get(),root,p,testing);
    ComPtr<IArchiveExtractCallback> cb;cb.Attach(callback);
    check(s.arc->Extract(nullptr,static_cast<UInt32>(-1),testing?1:0,cb.Get()),testing?"Test failed":"Extraction failed; partial output may remain");
    if(callback->error)throw std::runtime_error("Archive item failed");
}
}
std::vector<Entry> list(const fs::path& p,Progress& progress){
    Session s(p,progress);UInt32 n{};check(s.arc->GetNumberOfItems(&n),"Count items");
    if(n>1000000)throw std::runtime_error("Archive exceeds the current one-million-item limit");
    std::vector<Entry> result;result.reserve(n);progress.total=n;
    for(UInt32 i=0;i<n;++i){if(progress.cancel)throw std::runtime_error("Cancelled");result.push_back(entry(*s.arc.Get(),i));progress.completed=i+1;}
    return result;
}
void extract(const fs::path& a,const fs::path& root,Progress& p){run_extract(a,root,p,false);}
void test(const fs::path& a,Progress& p){run_extract(a,{},p,true);}
void create(const fs::path& path,const std::vector<fs::path>& paths,Progress& progress){
    if(paths.empty() || paths.size()>1000000)throw std::runtime_error("Select files");
    std::vector<Input> files;
    for(const auto& p:paths){
        auto name=safe_relative(p.filename().wstring()).wstring();
        for(const auto& f:files)if(CompareStringOrdinal(f.name.c_str(),-1,name.c_str(),-1,TRUE)==CSTR_EQUAL)
            throw std::runtime_error("Duplicate file names");
        DWORD attr=GetFileAttributesW(p.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES || (attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))throw std::runtime_error("Select regular files only");
        files.push_back({p,std::move(name),fs::file_size(p)});
    }
    const GUID cls={0x23170F69,0x40C1,0x278A,{0x10,0,0,1,0x10,0x07,0,0}};
    Library lib;ComPtr<IOutArchive> arc;
    check(lib.create(&cls,&IID_IOutArchive,reinterpret_cast<void**>(arc.GetAddressOf())),"Create 7z writer");
    ComPtr<IArchiveUpdateCallback> cb;cb.Attach(new Update(files,progress));
    ComPtr<IOutStream> out;out.Attach(new Out(path));
    try{check(arc->UpdateItems(out.Get(),static_cast<UInt32>(files.size()),cb.Get()),"Create archive");}
    catch(...){out.Reset();arc.Reset();DeleteFileW(path.c_str());throw;}
}
}
