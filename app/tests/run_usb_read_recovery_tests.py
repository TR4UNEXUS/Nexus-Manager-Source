#!/usr/bin/env python3
"""Exercise production reads and Direct Play reuse with simulated USB errors."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
client = (root / 'sphaira/source/nexus/nx_Client.cpp').read_text()
yati = (root / 'sphaira/source/yati/yati.cpp').read_text()


def method(source, name):
    start = source.index(name)
    pos = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[pos] == '{') - (source[pos] == '}')
        pos += 1
    return source[start:pos]


fixture = r'''
#include "nexus/quick_link.hpp"
#include <cassert>
#include <string>
#include <openssl/sha.h>
using Result=unsigned;using u64=std::uint64_t;using s64=std::int64_t;using u8=unsigned char;
#define MAKERESULT(m,d) ((m)|((d)<<9))
#define R_FAILED(rc) ((rc)!=0)
#define R_TRY(expr) do{Result tmp=(expr);if(tmp)return tmp;}while(false)
#define R_UNLESS(cond,err) do{if(!(cond))return (err);}while(false)
constexpr Result busy=MAKERESULT(140,206),io_error=MAKERESULT(140,401),missing=MAKERESULT(140,205),exists=MAKERESULT(140,1);
struct World {
    unsigned waits{},checks{},attempts{},fail_count{},fail_at{},stop{},calls{},opens{},stats{},ensures{},creates{};
    Result fail=io_error,create=exists,second_stat{};
    bool collide=true,link{},mismatch{},short_read{},invalid_size{},directory{};
    std::string owner="/game/package";
    std::vector<u64> offsets;
} w;
void svcSleepThread(s64 delay){assert(delay==50000000||delay==100000000);++w.waits;}
namespace nexus {
constexpr Result Invalid=17;
void Log(const char*,Result,u64){}
struct Info {u64 size;bool directory;};
struct Io {u64 offset,generation;};
struct Client {
    int service{};size_t transfer_size=4;
    Result Check(u64 g){assert(g==64);return ++w.checks==w.stop?99:0;}
    Result Read(u64,const std::string&,u64,void*,size_t,u64&);
    Result Stat(u64,const std::string&,Info&);
    Result RegisteredPackagePath(u64,const std::string&,std::string& owner){++w.opens;owner=w.owner;return 0;}
    Result CreatePackageReference(u64,const std::string&,int,const std::string&,u64,u64,u64,int,bool& collision){
        ++w.creates;collision=w.collide;return w.create;
    }
};
bool VolumePathValid(const std::string&){return true;}
bool serviceIsActive(int*){return true;}
constexpr unsigned SfBufferAttr_HipcMapAlias=1,SfBufferAttr_In=2,SfBufferAttr_Out=4;
struct Buffer {const void* p{};size_t count{};};
struct Buffers {unsigned buffer_attrs[2];Buffer buffers[2];};
Result io(unsigned op,u64 gen,Info& out,const Buffers&){
    assert(op==6 && gen==64);
    ++w.stats;
    if(w.link && w.stats==1)return missing;
    if(w.stats<=w.fail_count){out.size=999;return w.fail;}
    out={w.invalid_size?8u:16u,w.directory};
    return w.second_stat;
}
Result io(unsigned op,Io in,u64& got,const Buffers& args){
    assert(op==7 && in.generation==64 && got==0);w.offsets.push_back(in.offset);
    ++w.attempts;
    if(in.offset==w.fail_at && w.calls++<w.fail_count){got=91;return w.fail;}
    got=w.short_read?2:args.buffers[1].count;
    memset(const_cast<void*>(args.buffers[1].p),0,got);
    return 0;
}
#define serviceDispatchInOut(s,op,in,out,...) io(op,in,out,Buffers{__VA_ARGS__})
// RETRY
// STAT
// READ
#undef serviceDispatchInOut
}
using Sha256Context=SHA256_CTX;
void sha256ContextCreate(Sha256Context* c){SHA256_Init(c);}
void sha256ContextUpdate(Sha256Context* c,const void* b,size_t n){SHA256_Update(c,b,n);}
void sha256ContextGetHash(Sha256Context* c,u8* out){SHA256_Final(out,c);}
namespace nexusapp {std::string CanonicalUsbContentPath(int){return "/registered/file";}}
constexpr Result Result_YatiInvalidNcaSha256=77;
struct NcaCollection {
    int content_id{},link_encoding{};s64 offset{};
    struct {u64 size=16;} header;
    bool sampled_source=true;u8 source_digest[32]{};
};
struct Yati{
    u64 usb_generation=64,linked_package_size=32;std::string linked_package="/game/package";
    struct D {std::string text;}d;D* diagnostic=&d;
    struct P {Result ShouldExitResult(){return 0;}}p;P* pbox=&p;
    struct Dest {Result EnsureRegistered(int,u64){++w.ensures;return 0;}}dst;Dest* destination=&dst;
    Result ReadSourceExact(void* p,s64,size_t n){memset(p,w.mismatch?1:0,n);return 0;}
    Result PublishPackageMember(const NcaCollection&);
};
// PUBLISH
int main(){
    nexus::Client c;u8 bytes[16]{};u64 got{};nexus::Info info{};
    w={};w.fail_count=2;w.fail_at=4;
    assert(!c.Read(64,"/file",0,bytes,12,got)&&got==12&&w.waits==2);
    assert((w.offsets==std::vector<u64>{0,4,4,4,8}));
    w={};w.fail_count=6;assert(c.Read(64,"/file",0,bytes,8,got)==io_error&&!got&&w.attempts==3);
    w={};w.fail_count=1;w.stop=1;assert(c.Read(64,"/file",0,bytes,4,got)==99&&!got&&w.attempts==1);
    w={};w.short_read=true;assert(!c.Read(64,"/file",0,bytes,8,got)&&got==2&&!w.waits);
    w={};w.fail_count=1;w.fail=missing;assert(c.Read(64,"/file",0,bytes,4,got)==missing&&!got&&!w.waits);
    w={};w.fail=busy;w.fail_count=1;assert(!c.Stat(64,"/file",info)&&info.size==16&&w.waits==1);
    w={};w.fail_count=3;assert(c.Stat(64,"/file",info)==io_error&&!info.size&&w.waits==2);
    Yati y;NcaCollection item;
    auto reset=[](){w={};w.link=true;};
    reset();assert(!y.PublishPackageMember(item)&&w.ensures==1&&w.opens==1&&w.creates==1&&w.attempts==4);
    reset();w.owner="/other";assert(y.PublishPackageMember(item)==exists&&!w.ensures&&!w.attempts);
    reset();w.mismatch=true;assert(y.PublishPackageMember(item)==77&&!w.ensures);
    reset();w.collide=false;assert(y.PublishPackageMember(item)==exists&&!w.ensures&&!w.opens);
    reset();w.collide=false;w.create=io_error;assert(y.PublishPackageMember(item)==io_error&&!w.ensures&&w.creates==1);
    reset();w.collide=false;w.create=0;assert(!y.PublishPackageMember(item)&&w.ensures==1&&!w.opens);
    reset();w.second_stat=missing;assert(y.PublishPackageMember(item)==exists&&!w.ensures&&!y.d.text.empty());
    reset();w.stop=2;assert(y.PublishPackageMember(item)==99&&!w.ensures);
    reset();w.invalid_size=true;assert(y.PublishPackageMember(item)==nexus::Invalid&&!w.ensures);
    reset();w.directory=true;assert(y.PublishPackageMember(item)==nexus::Invalid&&!w.ensures);
    reset();item.sampled_source=false;assert(y.PublishPackageMember(item)==77&&!w.ensures);
    reset();SHA256(bytes,16,item.source_digest);assert(!y.PublishPackageMember(item)&&w.ensures==1);
}
'''
for marker, source, name in [('RETRY',client,'template<class Read> Result RetryUsbRead('),
                             ('STAT',client,'Result Client::Stat('),
                             ('READ',client,'Result Client::Read('),
                             ('PUBLISH',yati,'Result Yati::PublishPackageMember(')]:
    fixture = fixture.replace('// '+marker, method(source, name))
fixture = fixture.replace('"_nx','"')
with tempfile.TemporaryDirectory(prefix='nexus-usb-retry-') as tmp:
    p = Path(tmp)
    (p/'test.cpp').write_text(fixture)
    for opt in ('-O0','-O2'):
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-Wno-deprecated-declarations',
                        '-fsanitize=undefined','-fno-sanitize-recover=all',opt,
                        '-I',str(root/'sphaira/include'),str(p/'test.cpp'),'-lcrypto','-o',str(p/'test')],check=True)
        subprocess.run([str(p/'test')],check=True)
print('PASS read limits, same drive, EOF, verified collision, stale owner, write failure and mismatch')
