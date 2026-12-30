// SPDX-License-Identifier: GPL-3.0-or-later
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <span>
#include <thread>
#include <vector>
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t; using s64=int64_t; using Result=u32;
#define MAKERESULT(m,d) ((m##u)|((d##u)<<9))
#define R_FAILED(rc) ((rc)!=0)
#define R_SUCCEEDED(rc) ((rc)==0)
#define R_TRY(expr) do { const Result saved_result=(expr); if(saved_result)return saved_result; } while(0)
#define R_UNLESS(cond,err) do { if(!(cond))return err; } while(0)
#define R_SUCCEED() return 0
template<class F> struct Scope {F run; ~Scope(){run();}};
#define ON_SCOPE_EXIT(cmd) Scope onExit{[&]{cmd;}}
constexpr Result Result_YatiInvalidNcaReadSize=30, io=MAKERESULT(140,401),
    changed=MAKERESULT(140,208), unplugged=MAKERESULT(140,0), busy=MAKERESULT(140,206);
constexpr Result cancel=91, startError=92, failWait=93, invalidContent=94;
constexpr u64 INFLATE_BUFFER_MAX=16;
namespace nexus {
constexpr Result Unavailable=0x1359;
// PRODUCTION_STATUS
unsigned sleeps{};
void svcSleepThread(s64 delay){assert(delay==100000000);++sleeps;}
void Log(const char*,Result,u64){}
struct Client {
    std::vector<Status> script;
    unsigned index{};
    Result fault{};
    Result Query(Status& s){if(fault)return fault;s=script.at(index++);return 0;}
    Result Check(u64);
};
// PRODUCTION_READINESS
void testDrive(){
    Status good{1,1,4,0,0,7}, other{1,1,4,0,0,8}, mounting{1,0,3,0,0,7}, out{};
    Client c{{mounting,mounting,good}};
    assert(!AwaitUsbDestination(c,7,out)&&sleeps==2&&out.Available());
    c={{mounting,other}};
    assert(AwaitUsbDestination(c,0,out)==changed&&c.index==2);
    c={{mounting}};
    assert(AwaitUsbDestination(c,8,out)==changed&&c.index==1);
    c={std::vector<Status>(6,mounting)};sleeps=0;
    assert(AwaitUsbDestination(c,7,out)==unplugged&&sleeps==5);
    c={{{1,0,3,0,0,0}}};sleeps=0;
    assert(AwaitUsbDestination(c,0,out)==unplugged&&!sleeps);
    c={{good,other,mounting,{1,0,2,0,0,7},{1,0,5,0,io,7},{1,0,5,0,busy,7},
         {0,0,0,0,0,0},{1,0,5,0,MAKERESULT(2,1),7},good}};
    assert(!c.Check(7)&&c.Check(7)==changed&&c.Check(7)==unplugged);
    assert(c.Check(7)==unplugged&&c.Check(7)==io&&c.Check(7)==busy);
    assert(c.Check(7)==unplugged&&c.Check(7)==unplugged&&c.Check(0)==Unavailable);
    c.fault=99;assert(c.Check(7)==99&&!sleeps);
}
}
using Mutex=std::mutex;
using CondVar=std::condition_variable;
void mutexInit(Mutex*){}
void mutexLock(Mutex* m){m->lock();}
void mutexUnlock(Mutex* m){m->unlock();}
void condvarInit(CondVar*){}
std::atomic_uint waiting{},spurious{};
std::atomic_bool waitFault{};
Result condvarWait(CondVar* cv,Mutex* m){
    if(waitFault.exchange(false))return failWait;
    if(spurious.load()){--spurious;return 0;}
    std::unique_lock lk(*m,std::adopt_lock);++waiting;cv->wait(lk);--waiting;lk.release();
    return 0;
}
Result condvarWakeOne(CondVar* cv){cv->notify_one();return 0;}
void condvarWakeAll(CondVar* cv){cv->notify_all();}
struct UEvent{std::atomic<bool> set{};};
void ueventCreate(UEvent*,bool){}
void ueventSignal(UEvent* event){event->set=true;}
struct Sha256Context{};
void sha256ContextCreate(Sha256Context*){}
void sha256ContextUpdate(Sha256Context*,const void*,size_t){}
struct App{static bool IsFileBaseEmummc(){return false;}};
namespace ncz { struct BlockHeader{}; struct Section{};struct BlockInfo{}; }
namespace nca {struct ContentHash{};}
struct TikCollection{};
struct NcaCollection{s64 size=4096;};
struct Box{std::atomic<Result> rc{}; Result ShouldExitResult(){return rc.load();}};
struct Yati{Box* pbox;};
struct Thread{};
Result threadStart(Thread*){return startError;}
struct Source {bool stopped{}; void SignalCancel(){stopped=true;}};
// PRODUCTION_QUEUES
struct Run {
    Box box; Yati y{&box}; NcaCollection n;
    ThreadData q{&y,{},&n,true};
};
void waitForBlock(){while(!waiting.load())std::this_thread::yield();}
void startFails(bool writer){
    Run r; auto& t_data=r.q; Source src;auto source=&src;
    // PRODUCTION_START
    Result error{};
    std::thread producer([&]{
        for(int i=0;i<5&&!error;++i){
            std::vector<u8> data{1};
            error=writer?t_data.SetWriteBuf(data,1,false):t_data.SetDecompressBuf(data,i,1);
        }
    });
    waitForBlock(); Thread next;assert(start_next(next)==startError);
    producer.join();assert(src.stopped&&error==startError&&t_data.GetResults()==startError);
}
void transfer(){
    Run r; auto& q=r.q;
    std::thread reader([&]{
        for(int i=0;i<512;++i){
            std::vector<u8> data{u8(i)};assert(!q.SetDecompressBuf(data,i,1));
        }
        q.SetReadResult(0);
    });
    std::thread mid([&]{
        std::vector<u8> data;s64 off{};
        for(int i=0;;++i){
            assert(!q.GetDecompressBuf(data,off));
            if(data.empty()){assert(i==512);break;}
            assert(off==i&&data.size()==1&&data[0]==u8(i));
            assert(!q.SetWriteBuf(data,1,false));
        }
        q.SetDecompressResult(0);
    });
    std::thread noise([&]{while(q.IsAnyRunning()){q.WakeAllThreads();std::this_thread::yield();}});
    std::vector<u8> bytes;s64 off{};
    for(int i=0;;++i){
        assert(!q.GetWriteBuf(bytes,off));
        if(bytes.empty()){assert(i==512);break;}
        assert(bytes.size()==1&&bytes[0]==u8(i));
    }
    q.SetWriteResult(0);reader.join();mid.join();noise.join();
    assert(!q.GetResults()&&q.GetDoneEvent()->set&&waiting==0);
}
int main(){
    nexus::testDrive();
    for(bool writer:{false,true}){
        startFails(writer);
        Run r;auto& q=r.q;
        Result rc{};spurious=3;
        std::thread consumer([&]{
            std::vector<u8> bytes;s64 off{};
            rc=writer?q.GetWriteBuf(bytes,off):q.GetDecompressBuf(bytes,off);
        });
        waitForBlock();assert(!spurious);
        if(writer){r.box.rc=cancel;q.WakeAllThreads();}
        else q.SetReadResult(io);
        consumer.join();assert(rc==(writer?cancel:io));
    }
    {
        Run r;auto& q=r.q;std::vector<u8> buf;s64 off{};
        waitFault=true;assert(q.GetWriteBuf(buf,off)==failWait);
        q.WakeAllThreads(); // wait failures must release their lock
        q.SetWriteResult(io);q.SetReadResult(nexus::Unavailable);q.SetDecompressResult(changed);
        assert(q.GetResults()==io&&!q.IsAnyRunning());
    }
    {
        Run r;r.q.SetReadResult(nexus::Unavailable);r.q.SetWriteResult(changed);
        assert(r.q.GetResults()==changed);r.box.rc=cancel;assert(r.q.GetResults()==cancel);
    }
    {
        Run r;r.q.SetDecompressResult(invalidContent);r.q.SetWriteResult(io);
        assert(r.q.GetResults()==invalidContent);
    }
    for(int i=0;i<20;++i)transfer();
    std::puts("PASS: pinned USB mount, disconnects, worker failures, cancellation and ordered queue stress");
}
