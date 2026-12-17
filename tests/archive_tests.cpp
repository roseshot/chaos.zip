#include "archive.hpp"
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
        if(argc>1 && std::string_view(argv[1])=="roundtrip"){
            auto root=fs::temp_directory_path()/(L"chaoszip-test-"+std::to_wstring(GetCurrentProcessId()));
            require(fs::create_directory(root));
            struct Cleanup{fs::path p;~Cleanup(){std::error_code ec;fs::remove_all(p,ec);}} cleanup{root};
            auto input=root/L"hello.txt",arc=root/L"sample.7z",out=root/L"output";
            {std::ofstream f(input,std::ios::binary);f<<"hello chaos";}
            Progress p;create(arc,std::array{input},p);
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
            create(zip,std::array{input},p,Conflict::fail,CreateOptions{.format=Format::zip,.level=7,.password=password});
            auto zipped=list(zip,p);
            require(zipped.size()==1 && zipped.front().encrypted);
            test(zip,p,read);
            bool wrong=false;try{test(zip,p,ReadOptions{.password=[]{return std::optional{std::wstring(L"wrong")};}});}catch(...){wrong=true;}require(wrong);
        }
        return 0;
    }catch(const std::exception& e){std::println(stderr,"{}",e.what());return 1;}
}
