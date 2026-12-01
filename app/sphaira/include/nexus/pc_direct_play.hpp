#pragma once
#include <switch.h>
#include <atomic>
#include <memory>
#include <string>
#include <set>
#include <vector>
namespace sphaira::ui { class ProgressBox; }
namespace sphaira::nexusapp {
struct PcDirectPlay {
    u64 generation{}, family{};
    std::string name, revision, receipt;
};
Result ListPcDirectPlay(u64 generation,std::vector<PcDirectPlay>& out,const std::atomic_bool* cancel=nullptr,bool acknowledged=false);
Result LocalLinkedSourcePaths(u64 family,std::set<std::string>& paths);
Result LinkedSourcePaths(u64 generation,u64 family,std::set<std::string>& paths);
Result RememberLinkedSource(u64 family,const std::string& path);
Result ImportPcDirectPlay(ui::ProgressBox*,const PcDirectPlay&,std::string& detail);
std::shared_ptr<std::vector<PcDirectPlay>> TakeDetectedDirectPlay();
bool DispatchPcDirectPlay();
}
