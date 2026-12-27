#!/usr/bin/env python3
"""Run the actual import lock policy and index publication against an in-memory SD card."""
from pathlib import Path
import subprocess
import tempfile
root = Path(__file__).resolve().parents[1]
source = (root / 'sphaira/source/nexus/usb_import.cpp').read_text()
policy = source[source.index("    bool WaitForIndexLock("):source.index("    bool Read(const std::string& name,Image& out)")]
fixture = r'''
#include "nexus/index_repair_core.hpp"
#include <cassert>
#include <functional>
using namespace nexus::repair;
constexpr unsigned FsError_TargetLocked=0xE02;
namespace nexus { void Log(const char*,unsigned,size_t){} }
struct IO {
    std::map<std::string,Bytes> files;
    unsigned rc{},attempts{},busy{},delay{},error{FsError_TargetLocked};
    bool cancelled{};
    std::function<void()> interrupt;
    std::string block;
    void svcSleepThread(long long ns){delay+=ns/1000000;if(interrupt)interrupt();}
    // POLICY
    bool Check()const{return !cancelled;}
    bool Begin(const std::string&){return true;}
    void Activated(){}
    bool Commit(){return true;}
    bool Read(const std::string& key,Image& out){
        out=files.count(key)?Image{true,files.at(key)}:Image{};
        return true;
    }
    bool WriteNew(const std::string& key,const Bytes& data){return files.emplace(key,data).second;}
    bool Rename(const std::string& from,const std::string& to){
        if(from==block && ++attempts<=busy){rc=error;return false;}
        if(!files.count(from)||files.count(to))return false;
        files.emplace(to,files.at(from));files.erase(from);return true;
    }
};
int main(){
    Indexes old,updated;old.titles[1]=0;updated=old;updated.titles[2]=0;
    Journal j{77,Encode(old),Encode(updated)};
    auto start=[&]{
        IO io;
        for(unsigned i=0;i<3;i++)io.files[Live(i)]=j.before[i].data;
        io.block=Live(0);io.busy=1;return io;
    };
    for(auto src:{Live(0),Stage(j)+"/new-"+Names[0]}){
        for(unsigned n=0;n<=5;n++){
            auto io=start();io.block=src;io.busy=n;
            bool ok=Publish(io,j);
            assert(ok==(n<=4) && io.attempts==std::min(5u,n+1));
            assert(io.delay==25*((1u<<std::min(n,4u))-1));
            if(ok){assert(!io.rc && Match(io,j.after) && !io.files.count(Pending));}
            else {
                assert(io.rc==FsError_TargetLocked && io.files.count(Pending));
                io.busy=0;io.rc=0;assert(Restore(io,j) && Match(io,j.before));
            }
        }
    }
    { auto io=start();io.error=0x202;assert(!Publish(io,j)&&!io.delay&&io.attempts==1&&io.rc==0x202); }
    { auto io=start();io.interrupt=[&]{io.cancelled=true;};
      assert(!Publish(io,j)&&io.attempts==1&&Match(io,j.before)); }
    for(auto key:{Live(0),std::string(Pending),Stage(j)+"/moved-"+Names[0]}){
        auto io=start();io.interrupt=[&]{io.files[key]=Bytes{99};};
        assert(!Publish(io,j)&&io.attempts==1&&io.files[key]==Bytes{99});
    }
    { auto io=start();io.block=Stage(j)+"/new-"+Names[0];io.busy=8;
      assert(!Publish(io,j));io.block=Stage(j)+"/restore-"+Names[0];io.attempts=0;io.busy=1;
      assert(Restore(io,j)&&io.attempts==2&&Match(io,j.before)&&!io.files.count(Pending)); }
}
'''.replace('// POLICY',policy)
with tempfile.TemporaryDirectory(prefix="nexus-index-lock-") as tmp:
    p = Path(tmp)
    (p/'test.cpp').write_text(fixture)
    for opt in ('-O0','-O2'):
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror',opt,'-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(root/'sphaira/include'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
        subprocess.run([str(p/'test')],check=True)
print("PASS index move, locked retry, exhaustion, cancellation, foreign edits, rollback")
