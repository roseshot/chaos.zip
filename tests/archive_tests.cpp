#include "archive.hpp"
#include "browser.hpp"
#include <Windows.h>
#include <fstream>
#include <print>
#include <cstdio>
#include <array>
#include <format>
#include <source_location>
#include <algorithm>
#include <stdexcept>
#include <string_view>
using namespace chaoszip;
void require(bool b,std::source_location where=std::source_location::current()){
    if(!b)throw std::runtime_error(std::format("Test assertion failed at {}:{}",where.file_name(),where.line()));
}
int main(int argc,char** argv){
    try{
        require(safe_relative(L"folder/a.txt")==fs::path(L"folder\\a.txt"));
        for(const auto* p:{L"..\\escape",L"C:\\escape",L"\\root",L"a//b",L"a:stream",L"aux.txt",L"dir\\COM1",L"trailing.",L"dot\\..",L"NUL .txt",L"COM\u00b9.txt"}){
            bool rejected=false;try{(void)safe_relative(p);}catch(...){rejected=true;}require(rejected);
        }
        const std::array model{
            Entry{L"src/a.txt",8,false,4,false},
            Entry{L"src/sub/b.txt",20,false,9,true},
            Entry{L"src/empty/",0,true},
            Entry{L"README.txt",10,false,5,false},
            Entry{L"other/a.txt",3,false,2,false}
        };
        auto rootRows=browse(model);
        require(rootRows.size()==3 && rootRows[0].name==L"other" && rootRows[1].name==L"src" && rootRows[1].directory);
        auto selected=selected_indices(model,std::span<const BrowserRow>{rootRows}.subspan(1,1));
        require(selected==std::vector<uint32_t>{0,1,2});
        auto children=browse(model,BrowserOptions{.directory=L"src"});
        require(children.size()==3 && children[0].name==L"empty" && children[1].name==L"sub");
        auto found=browse(model,BrowserOptions{.query=L"A.TXT",.sort_column=1,.descending=true});
        require(found.size()==2 && found[0].index==0 && found[1].index==4);
        require(parent_directory(L"src\\sub")==L"src");
        if(argc>1 && std::string_view(argv[1])=="roundtrip"){
            auto root=fs::temp_directory_path()/(L"chaoszip-test-"+std::to_wstring(GetCurrentProcessId()));
            require(fs::create_directory(root));
            struct Cleanup{fs::path p;~Cleanup(){std::error_code ec;fs::remove_all(p,ec);}} cleanup{root};
            auto input=root/L"hello.txt",arc=root/L"sample.7z",out=root/L"output";
            {std::ofstream f(input,std::ios::binary);f<<"hello chaos";}
            Progress p;
            const auto available=formats();
            require(!available.empty());
            require(std::ranges::any_of(available,[](const FormatInfo& f){return f.name==L"7z" && f.readable && f.writable;}));
            require(std::ranges::any_of(available,[](const FormatInfo& f){return f.readable && !f.writable;}));
            for(const auto& format:available){
                if(!format.writable)continue;
                std::println("Testing writable format: {}",fs::path(format.name).string());
                auto file=root/(format.name+(format.extensions.empty()?L"":L"."+format.extensions.front()));
                auto dest=root/(format.name+L"-decoded");
                create(file,std::array{input},p,Conflict::fail,CreateOptions{.format=format.name});
                auto decoded=inspect(file,p,ReadOptions{.format=format.name});
                require(decoded.format==format.name && !decoded.entries.empty());
                test(file,p,ReadOptions{.format=format.name});
                extract(file,dest,p,Conflict::fail,ReadOptions{.format=format.name});
                bool matching=false;
                for(const auto& item:fs::recursive_directory_iterator(dest)){
                    if(!item.is_regular_file())continue;
                    std::ifstream data(item.path(),std::ios::binary);
                    if(std::string(std::istreambuf_iterator<char>(data),{})=="hello chaos")matching=true;
                }
                require(matching);
            }
            create(arc,std::array{input},p);
            // Detection is driven by content, not the extension.
            auto disguised=root/L"renamed.zip",extensionless=root/L"extensionless";
            fs::copy_file(arc,disguised);fs::copy_file(arc,extensionless);
            require(inspect(disguised,p).format==L"7z");
            require(inspect(extensionless,p).format==L"7z");
            auto decoded=inspect(disguised,p);
            test(disguised,p,ReadOptions{.format=decoded.format});
            extract(disguised,root/L"disguised-out",p,Conflict::fail,ReadOptions{.format=decoded.format});
            require(fs::exists(root/L"disguised-out"/L"hello.txt"));
            auto zipPlain=root/L"plain.zip";
            create(zipPlain,std::array{input},p,Conflict::fail,CreateOptions{.format=L"zip"});
            auto misleading=root/L"zip-as-7z.7z";
            fs::copy_file(zipPlain,misleading);
            require(inspect(misleading,p).format==L"zip");
            auto zipNoExt=root/L"zip-without-extension";
            fs::copy_file(zipPlain,zipNoExt);
            require(inspect(zipNoExt,p).format==L"zip");
            auto tar=root/L"offset.tar";
            create(tar,std::array{input},p,Conflict::fail,CreateOptions{.format=L"tar"});
            auto tarRenamed=root/L"tar-as-zip.zip";fs::copy_file(tar,tarRenamed);
            require(inspect(tarRenamed,p).format==L"tar");
            auto text=root/L"not-an-archive.7z";
            {std::ofstream plain(text,std::ios::binary);plain<<"ordinary text, not a 7z archive";}
            bool rejected=false;
            try{(void)inspect(text,p,ReadOptions{.format=L"7z"});}catch(...){rejected=true;}
            require(rejected);
            // An embedded archive beyond the formerly hard-coded 1 MiB search limit.
            auto embedded=root/L"embedded.bin";
            {
                std::ofstream host(embedded,std::ios::binary);
                const std::string prefix(2*1024*1024,'Q');
                host.write(prefix.data(),static_cast<std::streamsize>(prefix.size()));
                std::ifstream content(arc,std::ios::binary);host<<content.rdbuf();
            }
            require(inspect(embedded,p).format==L"7z");
            test(embedded,p,ReadOptions{.format=L"7z"});
            auto entries=list(arc,p);require(entries.size()==1 && entries[0].path==L"hello.txt" && entries[0].size==11);
            test(arc,p);extract(arc,out,p);std::ifstream f(out/L"hello.txt",std::ios::binary);
            std::string result((std::istreambuf_iterator<char>(f)),{});require(result=="hello chaos");
            f.close();
            bool refused=false;try{extract(arc,out,p);}catch(...){refused=true;}require(refused);
            {std::ofstream old(out/L"hello.txt",std::ios::binary|std::ios::trunc);old<<"existing";}
            extract(arc,out,p,Conflict::skip);
            {std::ifstream old(out/L"hello.txt",std::ios::binary);std::string content((std::istreambuf_iterator<char>(old)),{});require(content=="existing");}
            extract(arc,out,p,Conflict::rename);
            require(fs::exists(out/L"hello (1).txt"));
            extract(arc,out,p,Conflict::replace);
            {std::ifstream replaced(out/L"hello.txt",std::ios::binary);std::string content((std::istreambuf_iterator<char>(replaced)),{});require(content=="hello chaos");}
            auto folder=root/L"folder";fs::create_directories(folder/L"empty");
            {std::ofstream child(folder/L"child.txt");child<<"child";}
            create(arc,std::array{folder},p,Conflict::replace);
            auto tree=list(arc,p);require(tree.size()==3);
            auto treeOut=root/L"tree";
            extract(arc,treeOut,p);
            require(fs::is_directory(treeOut/L"folder"/L"empty") && fs::exists(treeOut/L"folder"/L"child.txt"));
            auto childIndex=std::ranges::find_if(tree,[](const Entry& e){return e.path.ends_with(L"child.txt");});
            require(childIndex!=tree.end());
            const std::array chosen{static_cast<uint32_t>(childIndex-tree.begin())};
            auto selectedOut=root/L"selected";
            extract(arc,selectedOut,p,Conflict::fail,ReadOptions{.indices=chosen});
            require(fs::exists(selectedOut/L"folder"/L"child.txt")&&!fs::exists(selectedOut/L"folder"/L"empty"));
            const auto password=std::wstring(L"test-password");
            const ReadOptions read{.password=[&]{return std::optional{password};}};
            auto encrypted=root/L"encrypted.7z";
            create(encrypted,std::array{input},p,Conflict::fail,CreateOptions{.password=password,.encrypt_headers=true});
            require(list(encrypted,p,read).size()==1);
            bool missing=false;try{(void)list(encrypted,p);}catch(...){missing=true;}require(missing);
            test(encrypted,p,read);
            auto decrypted=root/L"decrypted";
            extract(encrypted,decrypted,p,Conflict::fail,read);
            require(fs::exists(decrypted/L"hello.txt"));
            auto zip=root/L"encrypted.zip";
            create(zip,std::array{input},p,Conflict::fail,CreateOptions{.format=L"zip",.level=7,.password=password});
            auto zipped=list(zip,p);
            require(zipped.size()==1 && zipped.front().encrypted);
            test(zip,p,read);
            bool wrong=false;try{test(zip,p,ReadOptions{.password=[]{return std::optional{std::wstring(L"wrong")};}});}catch(...){wrong=true;}require(wrong);
            // Editing is staged: retain old data, add new files, replace conflicts, remove selected entries.
            auto added=root/L"added.txt";
            {std::ofstream content(added,std::ios::binary);content<<"added";}
            auto read_bytes=[](const fs::path& path){
                std::ifstream f(path,std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(f),{});
            };
            for(auto format:{L"7z",L"zip"}){
                {std::ofstream content(input,std::ios::binary|std::ios::trunc);content<<"hello chaos";}
                auto editable=root/(std::wstring_view(format)==L"zip"?L"edit.zip":L"edit.7z");
                create(editable,std::array{input},p,Conflict::fail,CreateOptions{.format=format});
                edit(editable,std::array{added},p,EditOptions{.directory=L"nested"});
                auto contents=list(editable,p);
                require(contents.size()==2);
                auto original=std::ranges::find_if(contents,[](const Entry& e){return e.path==L"hello.txt";});
                require(original!=contents.end());
                auto verify=root/(std::wstring_view(format)==L"zip"?L"zip-edit-out":L"7z-edit-out");
                extract(editable,verify,p);
                require(read_bytes(verify/L"nested"/L"added.txt")=="added");
                require(read_bytes(verify/L"hello.txt")=="hello chaos");
                const auto before=read_bytes(editable);
                bool refused=false;
                try{edit(editable,std::array{input},p);}catch(...){refused=true;}
                require(refused && read_bytes(editable)==before);
                const std::array invalid{uint32_t{999}};
                refused=false;try{edit(editable,{},p,EditOptions{.remove=invalid});}catch(...){refused=true;}
                require(refused && read_bytes(editable)==before);
                p.cancel=true;
                refused=false;try{edit(editable,std::array{added},p);}catch(...){refused=true;}
                p.cancel=false;
                require(refused && read_bytes(editable)==before);
                {std::ofstream content(input,std::ios::binary|std::ios::trunc);content<<"changed";}
                edit(editable,std::array{input},p,EditOptions{.conflict=Conflict::skip});
                contents=list(editable,p);
                original=std::ranges::find_if(contents,[](const Entry& e){return e.path==L"hello.txt";});
                require(original!=contents.end());
                const auto previousSize=original->size;
                edit(editable,std::array{input},p,EditOptions{.conflict=Conflict::replace});
                contents=list(editable,p);
                original=std::ranges::find_if(contents,[](const Entry& e){return e.path==L"hello.txt";});
                require(original!=contents.end() && original->size==7);
                require(previousSize==11);
                extract(editable,verify,p,Conflict::replace);
                require(read_bytes(verify/L"hello.txt")=="changed");
                const std::array remove{static_cast<uint32_t>(original-contents.begin())};
                edit(editable,{},p,EditOptions{.remove=remove});
                auto remaining=list(editable,p);
                require(remaining.size()==1 && remaining.front().path.ends_with(L"added.txt"));
                test(editable,p);
                const std::array last{uint32_t{0}};
                edit(editable,{},p,EditOptions{.remove=last});
                require(list(editable,p).empty());
            }
            bool refusedEdit=false;
            try{edit(zip,std::array{added},p);}catch(...){refusedEdit=true;}
            require(refusedEdit);test(zip,p,read);
        }
        return 0;
    }catch(const std::exception& e){std::println(stderr,"{}",e.what());return 1;}
}
