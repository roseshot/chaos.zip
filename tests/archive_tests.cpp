#include "archive.hpp"
#include <Windows.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
using namespace chaos;
void require(bool b){if(!b)throw std::runtime_error("Test assertion failed");}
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
            Progress p;create(arc,{input},p);
            auto entries=list(arc,p);require(entries.size()==1 && entries[0].path==L"hello.txt" && entries[0].size==11);
            test(arc,p);extract(arc,out,p);std::ifstream f(out/L"hello.txt",std::ios::binary);
            std::string result((std::istreambuf_iterator<char>(f)),{});require(result=="hello chaos");
            bool refused=false;try{extract(arc,out,p);}catch(...){refused=true;}require(refused);
        }
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
