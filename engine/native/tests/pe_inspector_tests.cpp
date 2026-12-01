// SPDX-License-Identifier: GPL-3.0-or-later
#include "nullvi/pe_inspector.hpp"
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
void p16(std::vector<std::uint8_t>&b,std::size_t o,std::uint16_t v){b.at(o)=std::uint8_t(v);b.at(o+1)=std::uint8_t(v>>8);}
void p32(std::vector<std::uint8_t>&b,std::size_t o,std::uint32_t v){for(int i=0;i<4;++i)b.at(o+i)=std::uint8_t(v>>(8*i));}
void p64(std::vector<std::uint8_t>&b,std::size_t o,std::uint64_t v){for(int i=0;i<8;++i)b.at(o+i)=std::uint8_t(v>>(8*i));}
void str(std::vector<std::uint8_t>&b,std::size_t o,const std::string&s){for(std::size_t i=0;i<s.size();++i)b.at(o+i)=std::uint8_t(s[i]);b.at(o+s.size())=0;}
std::vector<std::uint8_t> fixture(){
 std::vector<std::uint8_t>b(0x600,0);p16(b,0,0x5a4d);p32(b,0x3c,0x80);p32(b,0x80,0x4550);
 p16(b,0x84,0x8664);p16(b,0x86,1);p16(b,0x94,0xf0);p16(b,0x96,0x22);
 constexpr std::size_t o=0x98;p16(b,o,0x20b);p32(b,o+16,0x1000);p64(b,o+24,0x140000000ull);
 p32(b,o+32,0x1000);p32(b,o+36,0x200);p32(b,o+56,0x2000);p32(b,o+60,0x200);
 p16(b,o+68,14);p32(b,o+108,16);p32(b,o+112,0x1220);p32(b,o+116,40);p32(b,o+120,0x1100);p32(b,o+124,40);p32(b,o+144,0x5f0);p32(b,o+148,0x10);p32(b,o+152,0x1200);p32(b,o+156,12);
 constexpr std::size_t s=o+0xf0;str(b,s,".rdata");p32(b,s+8,0x200);p32(b,s+12,0x1000);
 p32(b,s+16,0x400);p32(b,s+20,0x200);p32(b,s+36,0x40000040);
 p32(b,0x300,0x1160);p32(b,0x30c,0x1140);p32(b,0x310,0x1180);str(b,0x340,"kernel32.dll");
 p64(b,0x360,0x11a0);p64(b,0x368,0x8000000000000010ull);p64(b,0x370,0);
 p16(b,0x3a0,7);str(b,0x3a2,"ExitProcess");p32(b,0x400,0x1000);p32(b,0x404,12);p16(b,0x408,0xa020);p16(b,0x40a,0);
 p32(b,0x42c,0x1250);p32(b,0x430,5);p32(b,0x434,2);p32(b,0x438,1);
 p32(b,0x43c,0x1260);p32(b,0x440,0x1268);p32(b,0x444,0x1270);
 str(b,0x450,"nullvi.dll");p32(b,0x460,0x1300);p32(b,0x464,0x1310);
 p32(b,0x468,0x1290);p16(b,0x470,0);str(b,0x490,"NullViInit");
 return b;
}
template<class F>void rejects(F&&f,const char*name){try{f();}catch(const nullvi::pe::ParseError&){return;}throw std::runtime_error(std::string("Expected parser rejection: ")+name);}
void valid(){auto b=fixture();auto im=nullvi::pe::inspect(b);
 if(!im.pe32Plus||im.machine!=0x8664||im.subsystem!=14||im.imageBase!=0x140000000ull)throw std::runtime_error("PE header parse mismatch");
 if(im.sections.size()!=1||im.sections[0].name!=".rdata")throw std::runtime_error("section parse mismatch");
 if(im.directories.size()!=4||im.directories[0].name!="export"||im.directories[0].address!=0x1220||im.directories[0].size!=40||im.directories[1].name!="import")throw std::runtime_error("data-directory parse mismatch");
 if(im.directories[2].name!="security"||!im.directories[2].fileOffset||im.directories[2].address!=0x5f0)throw std::runtime_error("security directory file-offset handling mismatch");
 if(im.exports.size()!=2||im.exports[0].ordinal!=5||im.exports[0].name!="NullViInit"||im.exports[0].rva!=0x1300||im.exports[1].ordinal!=6||!im.exports[1].name.empty())throw std::runtime_error("export table parse mismatch");\n if(im.relocations.size()!=1||im.relocations[0].pageRva!=0x1000||im.relocations[0].targetRva!=0x1020||im.relocations[0].type!=10)throw std::runtime_error("base-relocation parse mismatch");
 if(im.imports.size()!=1||im.imports[0].name!="kernel32.dll"||im.imports[0].symbols.size()!=2)throw std::runtime_error("import parse mismatch");
 if(im.imports[0].symbols[0].name!="ExitProcess"||!im.imports[0].symbols[1].byOrdinal||im.imports[0].symbols[1].ordinal!=16)throw std::runtime_error("import thunk parse mismatch");
 const auto json=nullvi::pe::to_json(im);
 if(json.find("ExitProcess")==std::string::npos)throw std::runtime_error("JSON output missing import");
 if(json.find("exports")==std::string::npos)throw std::runtime_error("JSON output missing export metadata");\n if(json.find("base_relocations")==std::string::npos)throw std::runtime_error("JSON output missing relocation metadata");
 if(json.find("data_directories")==std::string::npos)throw std::runtime_error("JSON output missing directory metadata");
}
void malformed(){std::vector<std::uint8_t>tiny(8);rejects([&]{(void)nullvi::pe::inspect(tiny);},"short DOS");
 auto b=fixture();b[0]=0;rejects([&]{(void)nullvi::pe::inspect(b);},"bad MZ");
 b=fixture();p32(b,0x188+20,0x3f0);p32(b,0x188+16,0x100);rejects([&]{(void)nullvi::pe::inspect(b);},"raw bounds");
 b=fixture();p32(b,0x30c,0x1fffffff);rejects([&]{(void)nullvi::pe::inspect(b);},"bad import RVA");
 b=fixture();p32(b,0x404,7);rejects([&]{(void)nullvi::pe::inspect(b);},"malformed relocation block");\n b=fixture();p16(b,0x470,9);rejects([&]{(void)nullvi::pe::inspect(b);},"export ordinal index outside function table");
}
}
int main(){try{valid();malformed();std::cout<<"All PE inspector tests passed.\n";return 0;}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}}
