#pragma once
#include <switch.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>
namespace sphaira::ui { class ProgressBox; }
namespace sphaira::nexusapp {
struct PcDirectPlay {
    u64 generation{}, family{};
    std::string name, revision, receipt;
};
Result ListPcDirectPlay(u64 generation,std::vector<PcDirectPlay>& out,const std::atomic_bool* cancel=nullptr);
Result ImportPcDirectPlay(ui::ProgressBox*,const PcDirectPlay&,std::string& detail);
std::shared_ptr<std::vector<PcDirectPlay>> TakeDetectedDirectPlay();
bool DispatchPcDirectPlay();
}
