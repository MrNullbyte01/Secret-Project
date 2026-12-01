// SPDX-License-Identifier: GPL-3.0-or-later
#include "nullvi/pe_inspector.hpp"
#include <exception>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
namespace { std::string hx(std::uint64_t v){std::ostringstream s;s<<"0x"<<std::hex<<std::uppercase<<v;return s.str();} }
int main(int argc,char**argv) {
    bool json=false; std::string path;
    for(int i=1;i<argc;++i){std::string arg=argv[i];if(arg=="--json")json=true;
      else if(arg=="--help"||arg=="-h"){std::cout<<"Usage: nullvi-pe-inspect.exe [--json] <game_scarlett_master.exe>\nRead-only PE inspection; does not load or execute the image.\n";return 0;}
      else if(path.empty())path=arg;else{std::cerr<<"Unexpected argument: "<<arg<<"\n";return 2;}}
    if(path.empty()){std::cerr<<"Missing executable path. Use --help.\n";return 2;}
    try{
      const auto im=nullvi::pe::inspect_file(path);
      if(json){std::cout<<nullvi::pe::to_json(im);return 0;}
      std::cout<<"NULL-VI read-only PE inspector\nInput: "<<path<<"\nFormat: "<<(im.pe32Plus?"PE32+":"PE32")
       <<"\nArchitecture: "<<nullvi::pe::architecture_name(im.machine)<<" ("<<hx(im.machine)<<")"
       <<"\nSubsystem: "<<nullvi::pe::subsystem_name(im.subsystem)<<" ("<<im.subsystem<<")"
       <<"\nImage base: "<<hx(im.imageBase)<<"\nEntry RVA: "<<hx(im.entryPointRva)
       <<"\nImage size: "<<im.imageSize<<" bytes\nSections: "<<im.sections.size()<<"\n";
      for(const auto&s:im.sections)std::cout<<"  "<<s.name<<" VA="<<hx(s.virtualAddress)<<" VS="<<s.virtualSize
       <<" RAW="<<s.rawSize<<" flags="<<(s.readable()?"R":"-")<<(s.writable()?"W":"-")<<(s.executable()?"X":"-")<<"\n";
      std::cout<<"Import libraries: "<<im.imports.size()<<"\n";
      for(const auto&l:im.imports){std::cout<<"  "<<l.name<<" ("<<l.symbols.size()<<" symbols"<<(l.symbolsResolved?"":", unresolved")<<")\n";
       for(const auto&s:l.symbols)if(s.byOrdinal)std::cout<<"    ordinal #"<<s.ordinal<<"\n";else std::cout<<"    "<<s.name<<"\n";}
      for(const auto&w:im.warnings)std::cout<<"WARNING: "<<w<<"\n";
      std::cout<<"Inspection only: no code was loaded, decrypted, patched or executed.\n";return 0;
    }catch(const std::exception&e){std::cerr<<"PE inspection failed: "<<e.what()<<"\n";return 1;}
}
