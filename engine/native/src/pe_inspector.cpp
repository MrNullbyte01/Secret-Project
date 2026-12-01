// SPDX-License-Identifier: GPL-3.0-or-later
#include "nullvi/pe_inspector.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>

namespace nullvi::pe {
namespace {
constexpr std::uint16_t kDosMagic=0x5A4D, kPe32=0x10B, kPe32Plus=0x20B;
constexpr std::uint32_t kPeMagic=0x4550, kExec=0x20000000, kRead=0x40000000, kWrite=0x80000000;
constexpr std::uint64_t kOrdinal64=0x8000000000000000ull;
constexpr std::uint32_t kMaxSections=96;
constexpr std::size_t kMaxLibraries=4096, kMaxSymbols=65536, kMaxString=4096;
constexpr std::uint64_t kMaxFileSize=1024ull*1024ull*1024ull;

void bounds(std::span<const std::uint8_t> b,std::uint64_t o,std::uint64_t n,std::string_view what) {
    if(o>b.size() || n>b.size()-o) throw ParseError(std::string(what)+" is outside file bounds");
}
std::uint16_t u16(std::span<const std::uint8_t>b,std::uint64_t o,std::string_view w) {
    bounds(b,o,2,w);
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(b[o]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(b[o+1])<<8));
}
std::uint32_t u32(std::span<const std::uint8_t>b,std::uint64_t o,std::string_view w) {
    bounds(b,o,4,w);
    return std::uint32_t(b[o])|(std::uint32_t(b[o+1])<<8)|(std::uint32_t(b[o+2])<<16)|(std::uint32_t(b[o+3])<<24);
}
std::uint64_t u64(std::span<const std::uint8_t>b,std::uint64_t o,std::string_view w) {
    return std::uint64_t(u32(b,o,w))|(std::uint64_t(u32(b,o+4,w))<<32);
}
std::string fixed(std::span<const std::uint8_t>b,std::uint64_t o,std::size_t n) {
    bounds(b,o,n,"fixed string");
    std::string s;
    for(std::size_t i=0;i<n && b[static_cast<std::size_t>(o)+i]!=0;++i)
        s.push_back(static_cast<char>(b[static_cast<std::size_t>(o)+i]));
    return s;
}
std::string hex(std::uint64_t v) {
    std::ostringstream s; s<<"0x"<<std::hex<<std::uppercase<<v; return s.str();
}
std::string escape(std::string_view s) {
    std::ostringstream o;
    for(unsigned char c:s) {
        switch(c) {
        case '"': o<<"\\\""; break;
        case '\\': o<<"\\\\"; break;
        case '\n': o<<"\\n"; break;
        case '\r': o<<"\\r"; break;
        case '\t': o<<"\\t"; break;
        default: if(c<0x20) o<<"?"; else o<<static_cast<char>(c);
        }
    }
    return o.str();
}
struct Mapping { std::uint64_t offset{}, available{}; };
Mapping map_rva(const ImageInfo& im,std::span<const std::uint8_t>b,std::uint32_t rva,std::uint64_t n,std::string_view what) {
    const auto headerLimit=std::min<std::uint64_t>(im.headersSize,b.size());
    if(rva<headerLimit) {
        const auto avail=headerLimit-rva;
        if(n>avail) throw ParseError(std::string(what)+" crosses PE headers");
        return {rva,avail};
    }
    if(rva<im.headersSize) throw ParseError(std::string(what)+" points beyond file-backed headers");
    for(const auto&s:im.sections) {
        const std::uint64_t span=std::max(s.virtualSize,s.rawSize), begin=s.virtualAddress;
        if(rva<begin || std::uint64_t(rva)>=begin+span) continue;
        const auto delta=std::uint64_t(rva)-begin;
        if(delta>=s.rawSize) throw ParseError(std::string(what)+" points into zero-filled section data");
        const auto avail=std::uint64_t(s.rawSize)-delta;
        if(n>avail) throw ParseError(std::string(what)+" crosses section raw data");
        const auto file=std::uint64_t(s.rawOffset)+delta; bounds(b,file,n,what);
        return {file,avail};
    }
    throw ParseError(std::string(what)+" RVA is not mapped by a section");
}
std::string rva_string(const ImageInfo& im,std::span<const std::uint8_t>b,std::uint32_t rva,std::string_view what) {
    const auto m=map_rva(im,b,rva,1,what);
    const auto n=std::size_t(std::min<std::uint64_t>(m.available,kMaxString));
    auto first=b.begin()+std::ptrdiff_t(m.offset), last=first+std::ptrdiff_t(n);
    auto end=std::find(first,last,std::uint8_t(0));
    if(end==last) throw ParseError(std::string(what)+" is not NUL-terminated");
    std::string out; out.reserve(std::size_t(end-first));
    for(auto it=first;it!=end;++it) out.push_back(static_cast<char>(*it));
    return out;
}
} // namespace

bool Section::executable()const noexcept{return (characteristics&kExec)!=0;}
bool Section::readable()const noexcept{return (characteristics&kRead)!=0;}
bool Section::writable()const noexcept{return (characteristics&kWrite)!=0;}

std::string architecture_name(std::uint16_t m) {
    switch(m){case 0x14c:return "x86";case 0x8664:return "AMD64";case 0xaa64:return "ARM64";case 0xa641:return "ARM64EC";default:return "unknown";}
}
std::string subsystem_name(std::uint16_t s) {
    switch(s){case 0:return "Unknown";case 1:return "Native";case 2:return "Windows GUI";case 3:return "Windows Console";case 7:return "POSIX Console";case 10:return "EFI Application";case 14:return "Xbox";case 16:return "Windows Boot Application";default:return "Other";}
}

ImageInfo inspect(std::span<const std::uint8_t>b) {
    if(b.size()<0x40) throw ParseError("file is too small for DOS header");
    if(u16(b,0,"DOS magic")!=kDosMagic) throw ParseError("MZ signature not found; input is not a plain PE image");
    const auto pe=u32(b,0x3c,"e_lfanew");
    if(u32(b,pe,"PE signature")!=kPeMagic) throw ParseError("PE signature not found at e_lfanew");
    const std::uint64_t coff=std::uint64_t(pe)+4;
    ImageInfo im;
    im.machine=u16(b,coff,"COFF machine");
    im.sectionCount=u16(b,coff+2,"section count");
    const auto optSize=u16(b,coff+16,"optional-header size");
    im.fileCharacteristics=u16(b,coff+18,"file characteristics");
    im.isExecutable=(im.fileCharacteristics&2)!=0;
    im.isDll=(im.fileCharacteristics&0x2000)!=0;
    if(im.sectionCount==0||im.sectionCount>kMaxSections) throw ParseError("section count is zero or exceeds 96");
    if(optSize<2) throw ParseError("PE optional header is missing");
    const std::uint64_t opt=coff+20; bounds(b,opt,optSize,"optional header");
    const auto magic=u16(b,opt,"optional-header magic");
    if(magic!=kPe32 && magic!=kPe32Plus) throw ParseError("unsupported optional-header magic");
    im.pe32Plus=magic==kPe32Plus;
    const std::uint64_t dirOff=im.pe32Plus?112:96, countOff=im.pe32Plus?108:92;
    if(optSize<dirOff) throw ParseError("optional header is too small");
    im.entryPointRva=u32(b,opt+16,"entry point");
    im.imageBase=im.pe32Plus?u64(b,opt+24,"image base"):u32(b,opt+28,"image base");
    im.sectionAlignment=u32(b,opt+32,"section alignment");
    im.fileAlignment=u32(b,opt+36,"file alignment");
    im.imageSize=u32(b,opt+56,"image size");
    im.headersSize=u32(b,opt+60,"headers size");
    im.subsystem=u16(b,opt+68,"subsystem");
    im.dllCharacteristics=u16(b,opt+70,"DLL characteristics");
    const auto declared=u32(b,opt+countOff,"data-directory count");
    const auto actual=(std::uint64_t(optSize)-dirOff)/8;
    if(declared>actual) im.warnings.emplace_back("Data-directory count exceeds optional-header bytes; count was clamped.");
    const auto dirCount=std::min<std::uint64_t>(declared,actual);
    static constexpr const char* directoryNames[] = {
        "export", "import", "resource", "exception", "security", "base_relocation",
        "debug", "architecture", "global_ptr", "tls", "load_config", "bound_import",
        "iat", "delay_import", "clr", "reserved"
    };
    im.directories.reserve(static_cast<std::size_t>(dirCount));
    for (std::uint64_t i=0; i<dirCount; ++i) {
        const auto entry=opt+dirOff+i*8;
        const auto rva=u32(b,entry,"data-directory RVA");
        const auto size=u32(b,entry+4,"data-directory size");
        if (!rva && !size) continue;
        if (!rva || !size) throw ParseError(std::string("incomplete ")+directoryNames[i]+" data directory");
        const bool fileOffset = i == 4; // Security directory is a file range, not an RVA.
        if (fileOffset) bounds(b, rva, size, "certificate table");
        im.directories.push_back({directoryNames[i],rva,size,fileOffset});
    }
    const std::uint64_t sectionTable=opt+optSize;
    bounds(b,sectionTable,std::uint64_t(im.sectionCount)*40,"section table");
    im.sections.reserve(im.sectionCount);
    for(std::uint16_t i=0;i<im.sectionCount;++i) {
        const auto o=sectionTable+std::uint64_t(i)*40;
        Section s;
        s.name=fixed(b,o,8);
        s.virtualSize=u32(b,o+8,"section virtual size");
        s.virtualAddress=u32(b,o+12,"section virtual address");
        s.rawSize=u32(b,o+16,"section raw size");
        s.rawOffset=u32(b,o+20,"section raw offset");
        s.characteristics=u32(b,o+36,"section characteristics");
        if(s.rawSize) bounds(b,s.rawOffset,s.rawSize,"section raw data");
        const auto span=std::max(s.virtualSize,s.rawSize);
        if(im.imageSize && std::uint64_t(s.virtualAddress)+span>im.imageSize)
            throw ParseError("section "+s.name+" extends beyond SizeOfImage");
        im.sections.push_back(std::move(s));
    }
    if(im.entryPointRva) (void)map_rva(im,b,im.entryPointRva,1,"entry point");
    else im.warnings.emplace_back("Entry point RVA is zero.");
    if(im.machine==0x8664&&!im.pe32Plus) im.warnings.emplace_back("AMD64 machine is paired with PE32 optional header.");
    if(im.machine==0x14c&&im.pe32Plus) im.warnings.emplace_back("I386 machine is paired with PE32+ optional header.");
    if(im.machine!=0x8664) im.warnings.emplace_back("Image is not AMD64; the current Windows x64 host cannot execute it directly.");
    if(im.subsystem==14) im.warnings.emplace_back("Xbox subsystem marker does not imply Xbox kernel/import compatibility.");
    else im.warnings.emplace_back("Subsystem is not marked Xbox; verify the selected executable.");
    if(im.sectionAlignment==0||im.fileAlignment==0) im.warnings.emplace_back("SectionAlignment or FileAlignment is zero.");

    // IMAGE_DIRECTORY_ENTRY_EXPORT is data-directory index 0.
    if (dirCount > 0) {
        const auto exportRva=u32(b,opt+dirOff,"export directory RVA");
        const auto exportSize=u32(b,opt+dirOff+4,"export directory size");
        if (exportRva || exportSize) {
            if (!exportRva || exportSize < 40) throw ParseError("invalid export directory RVA/size");
            const auto dm=map_rva(im,b,exportRva,40,"export directory");
            const auto dllNameRva=u32(b,dm.offset+12,"export DLL name RVA");
            const auto ordinalBase=u32(b,dm.offset+16,"export ordinal base");
            const auto functionCount=u32(b,dm.offset+20,"export function count");
            const auto nameCount=u32(b,dm.offset+24,"export name count");
            const auto functionsRva=u32(b,dm.offset+28,"export address table RVA");
            const auto namesRva=u32(b,dm.offset+32,"export name pointer table RVA");
            const auto ordinalsRva=u32(b,dm.offset+36,"export ordinal table RVA");
            constexpr std::uint32_t kMaxExports=65536;
            if (functionCount>kMaxExports || nameCount>functionCount)
                throw ParseError("export table count exceeds safety limits or is inconsistent");
            if (functionCount && !functionsRva) throw ParseError("export address table RVA is zero");
            if (nameCount && (!namesRva || !ordinalsRva))
                throw ParseError("export name/ordinal table RVA is zero");
            if (dllNameRva) (void)rva_string(im,b,dllNameRva,"export DLL name");
            std::vector<std::string> exportNames(functionCount);
            for (std::uint32_t i=0;i<nameCount;++i) {
                const auto nameSlot=std::uint64_t(namesRva)+std::uint64_t(i)*4;
                const auto ordinalSlot=std::uint64_t(ordinalsRva)+std::uint64_t(i)*2;
                if (nameSlot>std::numeric_limits<std::uint32_t>::max() ||
                    ordinalSlot>std::numeric_limits<std::uint32_t>::max())
                    throw ParseError("export name/ordinal table RVA overflow");
                const auto nm=map_rva(im,b,std::uint32_t(nameSlot),4,"export name pointer");
                const auto om=map_rva(im,b,std::uint32_t(ordinalSlot),2,"export ordinal index");
                const auto index=u16(b,om.offset,"export ordinal index");
                if (index>=functionCount) throw ParseError("export ordinal index exceeds address table");
                const auto name=u32(b,nm.offset,"export name RVA");
                if (!name) throw ParseError("export name RVA is zero");
                exportNames[index]=rva_string(im,b,name,"export symbol name");
            }
            for (std::uint32_t i=0;i<functionCount;++i) {
                const auto slot=std::uint64_t(functionsRva)+std::uint64_t(i)*4;
                if (slot>std::numeric_limits<std::uint32_t>::max())
                    throw ParseError("export address table RVA overflow");
                const auto fm=map_rva(im,b,std::uint32_t(slot),4,"export address entry");
                const auto target=u32(b,fm.offset,"export target RVA");
                if (!target) continue;
                if (ordinalBase>std::numeric_limits<std::uint32_t>::max()-i)
                    throw ParseError("export ordinal overflow");
                ExportSymbol symbol;
                symbol.ordinal=ordinalBase+i;
                symbol.rva=target;
                symbol.name=std::move(exportNames[i]);
                const auto exportEnd=std::uint64_t(exportRva)+exportSize;
                if (target>=exportRva && std::uint64_t(target)<exportEnd)
                    symbol.forwarder=rva_string(im,b,target,"export forwarder string");
                im.exports.push_back(std::move(symbol));
            }
        }
    }

    // IMAGE_DIRECTORY_ENTRY_BASERELOC is data-directory index 5.
    if (dirCount > 5) {
        const auto relocRva=u32(b,opt+dirOff+5*8,"base-relocation directory RVA");
        const auto relocSize=u32(b,opt+dirOff+5*8+4,"base-relocation directory size");
        if (relocRva || relocSize) {
            if (!relocRva || relocSize < 8) throw ParseError("invalid base-relocation directory RVA/size");
            std::uint64_t consumed=0;
            while (consumed < relocSize) {
                if (relocSize-consumed < 8) throw ParseError("truncated base-relocation block header");
                const auto blockRva64=std::uint64_t(relocRva)+consumed;
                if (blockRva64 > std::numeric_limits<std::uint32_t>::max())
                    throw ParseError("base-relocation block RVA overflow");
                const auto block=map_rva(im,b,std::uint32_t(blockRva64),8,"base-relocation block");
                const auto pageRva=u32(b,block.offset,"base-relocation page RVA");
                const auto blockSize=u32(b,block.offset+4,"base-relocation block size");
                if (blockSize < 8 || (blockSize & 1u) != 0 || blockSize > relocSize-consumed)
                    throw ParseError("invalid base-relocation block size");
                const auto entries=(blockSize-8)/2;
                const auto full=map_rva(im,b,std::uint32_t(blockRva64),blockSize,"base-relocation block");
                for (std::uint32_t j=0;j<entries;++j) {
                    const auto item=u16(b,full.offset+8+std::uint64_t(j)*2,"base-relocation entry");
                    const auto type=std::uint16_t(item>>12);
                    const auto offset=std::uint32_t(item&0x0fffu);
                    if (type==0) continue; // IMAGE_REL_BASED_ABSOLUTE is padding.
                    if (std::uint64_t(pageRva)+offset>std::numeric_limits<std::uint32_t>::max())
                        throw ParseError("base-relocation target RVA overflow");
                    im.relocations.push_back({pageRva,pageRva+offset,type});
                }
                consumed+=blockSize;
            }
        }
    }

    // IMAGE_DIRECTORY_ENTRY_IMPORT is data-directory index 1.
    if(dirCount>1) {
        const auto importRva=u32(b,opt+dirOff+8,"import directory RVA");
        const auto importSize=u32(b,opt+dirOff+12,"import directory size");
        if(importRva||importSize) {
            if(!importRva||importSize<20) throw ParseError("invalid import directory RVA/size");
            bool endFound=false;
            const std::uint64_t descriptors=importSize/20;
            for(std::uint64_t i=0;i<descriptors;++i) {
                if(im.imports.size()>=kMaxLibraries) throw ParseError("import library count exceeds safety limit");
                const auto drva=std::uint64_t(importRva)+i*20;
                if(drva>std::numeric_limits<std::uint32_t>::max()) throw ParseError("import descriptor RVA overflow");
                const auto dm=map_rva(im,b,std::uint32_t(drva),20,"import descriptor");
                const auto o=dm.offset;
                const auto oft=u32(b,o,"OriginalFirstThunk");
                const auto timestamp=u32(b,o+4,"import timestamp");
                const auto forward=u32(b,o+8,"forwarder chain");
                const auto name=u32(b,o+12,"import DLL name RVA");
                const auto iat=u32(b,o+16,"FirstThunk");
                if(!oft&&!timestamp&&!forward&&!name&&!iat){endFound=true;break;}
                if(!name||!iat) throw ParseError("import descriptor is missing DLL name or IAT RVA");
                ImportLibrary lib; lib.name=rva_string(im,b,name,"import DLL name");
                if(lib.name.empty()) throw ParseError("empty import DLL name");
                if(!oft) {
                    lib.symbolsResolved=false;
                    im.warnings.emplace_back("Import "+lib.name+" has no OriginalFirstThunk; bound names were not decoded.");
                    im.imports.push_back(std::move(lib)); continue;
                }
                const std::uint64_t width=im.pe32Plus?8:4;
                const std::uint64_t ordinalFlag=im.pe32Plus?kOrdinal64:0x80000000ull;
                bool thunkEnd=false;
                for(std::size_t j=0;j<kMaxSymbols;++j) {
                    const auto trva=std::uint64_t(oft)+std::uint64_t(j)*width;
                    if(trva>std::numeric_limits<std::uint32_t>::max()) throw ParseError("import thunk RVA overflow");
                    const auto tm=map_rva(im,b,std::uint32_t(trva),width,"import thunk");
                    const auto value=im.pe32Plus?u64(b,tm.offset,"64-bit import thunk"):u32(b,tm.offset,"32-bit import thunk");
                    if(!value){thunkEnd=true;break;}
                    ImportSymbol symbol;
                    if(value&ordinalFlag){symbol.byOrdinal=true;symbol.ordinal=std::uint16_t(value&0xffffu);}
                    else {
                        if(value>std::numeric_limits<std::uint32_t>::max()) {
                            lib.symbolsResolved=false;
                            im.warnings.emplace_back("Import thunk in "+lib.name+" is not an RVA; remaining symbols were skipped.");
                            break;
                        }
                        const auto nrva=std::uint32_t(value);
                        const auto hint=map_rva(im,b,nrva,2,"import hint");
                        (void)u16(b,hint.offset,"import hint");
                        if(nrva>std::numeric_limits<std::uint32_t>::max()-2) throw ParseError("import-by-name RVA overflow");
                        symbol.name=rva_string(im,b,nrva+2,"import symbol name");
                    }
                    lib.symbols.push_back(std::move(symbol));
                }
                if(!thunkEnd&&lib.symbolsResolved) throw ParseError("import thunk table is missing its terminator");
                im.imports.push_back(std::move(lib));
            }
            if(!endFound) throw ParseError("import descriptor table is missing its terminator");
        }
    }
    if(im.imports.empty()) im.warnings.emplace_back("No ordinary imports found; imports may be delayed, wrapped or stored elsewhere.");
    return im;
}

ImageInfo inspect_file(const std::filesystem::path&path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in) throw ParseError("cannot open input file: "+path.string());
    const std::streamoff end=in.tellg();
    if(end<0) throw ParseError("cannot determine file size");
    const auto len=static_cast<std::uint64_t>(end);
    if(len>kMaxFileSize) throw ParseError("input exceeds 1 GiB inspection limit");
    std::vector<std::uint8_t> data(static_cast<std::size_t>(len));
    in.seekg(0);
    if(!data.empty()) {
        in.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(data.size()));
        if(!in) throw ParseError("failed reading input file");
    }
    return inspect(data);
}

std::string to_json(const ImageInfo& im) {
    std::ostringstream out;
    out << "{\n"
        << "  \"format\": \"" << (im.pe32Plus ? "PE32+" : "PE32") << "\",\n"
        << "  \"architecture\": \"" << architecture_name(im.machine) << "\",\n"
        << "  \"machine\": \"" << hex(im.machine) << "\",\n"
        << "  \"subsystem\": {\"name\": \"" << subsystem_name(im.subsystem)
        << "\", \"value\": " << im.subsystem << "},\n"
        << "  \"is_executable\": " << (im.isExecutable ? "true" : "false") << ",\n"
        << "  \"is_dll\": " << (im.isDll ? "true" : "false") << ",\n"
        << "  \"image_base\": \"" << hex(im.imageBase) << "\",\n"
        << "  \"entry_point_rva\": \"" << hex(im.entryPointRva) << "\",\n"
        << "  \"image_size\": " << im.imageSize << ",\n"
        << "  \"data_directories\": [";
    for (std::size_t i=0; i<im.directories.size(); ++i) {
        const auto& d=im.directories[i];
        out << (i==0 ? "\n" : ",\n")
            << "    {\"name\": \"" << escape(d.name)
            << "\", \"address\": \"" << hex(d.address)
            << "\", \"address_kind\": \"" << (d.fileOffset ? "file_offset" : "rva")
            << "\", \"size\": " << d.size << "}";
    }
    if (!im.directories.empty()) out << "\n  ";
    out << "],\n  \"base_relocations\": [";
    for (std::size_t i=0; i<im.relocations.size(); ++i) {
        const auto& r=im.relocations[i];
        out << (i==0 ? "\n" : ",\n")
            << "    {\"page_rva\": \"" << hex(r.pageRva)
            << "\", \"target_rva\": \"" << hex(r.targetRva)
            << "\", \"type\": " << r.type << "}";
    }
    if (!im.relocations.empty()) out << "\n  ";
    out << "],\n  \"exports\": [";
    for (std::size_t i=0;i<im.exports.size();++i) {
        const auto& e=im.exports[i];
        out << (i==0 ? "\n" : ",\n")
            << "    {\"ordinal\": " << e.ordinal
            << ", \"rva\": \"" << hex(e.rva) << "\", \"name\": \"" << escape(e.name)
            << "\", \"forwarder\": \"" << escape(e.forwarder) << "\"}"
            << "\\", \\"forwarder\\": \\"" << escape(e.forwarder) << "\\"}";
    }
    if (!im.exports.empty()) out << "\n  ";
    out << "],\n  \"sections\": [";
    for (std::size_t i = 0; i < im.sections.size(); ++i) {
        const auto& section = im.sections[i];
        out << (i == 0 ? "\n" : ",\n")
            << "    {\"name\": \"" << escape(section.name)
            << "\", \"virtual_address\": \"" << hex(section.virtualAddress)
            << "\", \"virtual_size\": " << section.virtualSize
            << ", \"raw_offset\": \"" << hex(section.rawOffset)
            << "\", \"raw_size\": " << section.rawSize
            << ", \"read\": " << (section.readable() ? "true" : "false")
            << ", \"write\": " << (section.writable() ? "true" : "false")
            << ", \"execute\": " << (section.executable() ? "true" : "false") << "}";
    }
    if (!im.sections.empty()) out << "\n  ";
    out << "],\n  \"imports\": [";
    for (std::size_t i = 0; i < im.imports.size(); ++i) {
        const auto& library = im.imports[i];
        out << (i == 0 ? "\n" : ",\n")
            << "    {\"library\": \"" << escape(library.name)
            << "\", \"symbols_resolved\": " << (library.symbolsResolved ? "true" : "false")
            << ", \"symbols\": [";
        for (std::size_t j = 0; j < library.symbols.size(); ++j) {
            const auto& symbol = library.symbols[j];
            out << (j == 0 ? "" : ", ");
            if (symbol.byOrdinal) out << "{\"ordinal\": " << symbol.ordinal << "}";
            else out << "{\"name\": \"" << escape(symbol.name) << "\"}";
        }
        out << "]}";
    }
    if (!im.imports.empty()) out << "\n  ";
    out << "],\n  \"warnings\": [";
    for (std::size_t i = 0; i < im.warnings.size(); ++i) {
        out << (i == 0 ? "\n" : ",\n") << "    \"" << escape(im.warnings[i]) << "\"";
    }
    if (!im.warnings.empty()) out << "\n  ";
    out << "]\n}\n";
    return out.str();
}
} // namespace nullvi::pe
