"""Exercise the ticket-name lookup with the real catalogue reader and bundled metadata."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="nexus-ticket-names-") as temp:
    work = Path(temp)
    (work / "romfs:").symlink_to(root / "assets/romfs", target_is_directory=True)
    (work / "switch.h").write_text("""#pragma once
#include <cstdint>
using u64=std::uint64_t; using u32=std::uint32_t; using u8=std::uint8_t;
struct NcmContentMetaKey{u64 id;u32 version;u8 type;};
enum{NcmContentMetaType_Application=0x80,NcmContentMetaType_Patch,NcmContentMetaType_AddOnContent};
inline int romfsInit(){return 0;} inline void romfsExit(){}
#define R_FAILED(rc) ((rc)!=0)
""")
    (work / "main.cpp").write_text("""#include "nexus/title_catalogue.hpp"
#include <cassert>
#include <iostream>
int main(){
    struct Case{u64 id;const char* name;int type;};
    for(const Case entry:{
        Case{0x0100bee017fc0000,"Just Dance",0x80},Case{0x0100f2c0115b6000,"Tears of the Kingdom",0x80},
        Case{0x01005970258fe800,"Bluey",0x81},Case{0x010099c022b96800,"Super Mario Galaxy",0x81},
        Case{0x0100bee017fc0800,"Just Dance",0x81},Case{0x0100bee017fc1001,"Just Dance",0x82},
        Case{0x0100bee017fc1002,"Just Dance",0x82},Case{0x0100bee017fc1003,"Just Dance",0x82},
        Case{0x0100bee017fc1004,"Just Dance",0x82},Case{0x0100bee017fc1005,"Just Dance",0x82},
        Case{0x0100f2c0115b6800,"Tears of the Kingdom",0x81},Case{0x0100fd8022daa800,"Super Mario Galaxy",0x81}
    }){
        u8 type{};const auto name=nexus::titles::TicketGameName(entry.id,type);
        assert(name.find(entry.name)!=std::string::npos&&type==entry.type);
    }
    u8 type{};assert(nexus::titles::TicketGameName(UINT64_MAX,type).empty());
    assert(nexus::titles::TicketGameName(0,type).empty());
    std::cout<<"Matched all 12 sample base, update and DLC titles. Unknown IDs stayed unknown.\\n";
}
""")
    yyjson = root / "vendor/yyjson/src"
    subprocess.run(["cc","-c",yyjson/"yyjson.c","-o","json.o"],cwd=work,check=True)
    subprocess.run(["c++","-std=c++20","-I.",f"-I{root/'sphaira/include'}",f"-I{yyjson}",
                    root/"sphaira/source/nexus/title_catalogue.cpp","main.cpp","json.o","-o","tickets"],cwd=work,check=True)
    subprocess.run(["./tickets"],cwd=work,check=True,timeout=20)
