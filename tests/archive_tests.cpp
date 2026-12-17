#include "archive.hpp"
#include <Windows.h>
#include <fstream>
#include <print>
#include <cstdio>
#include <array>
#include <format>
#include <source_location>
#include <stdexcept>
#include <string_view>
using namespace chaos;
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
            auto root=fs::temp_directory_path()/(L"chaos-test-"+std::to_wstring(GetCurrentProcessId()));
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
        }
        return 0;
    }catch(const std::exception& e){std::println(stderr,"{}",e.what());return 1;}
}
