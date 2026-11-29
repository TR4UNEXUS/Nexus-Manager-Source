// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/localize.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

namespace sphaira::nexusapp {
struct CopyReport {
    const char* stage{"Preparing the copy"_nx};
    const char* event{"move-open"};
    std::string content, partial_source;
    std::uint64_t offset{}, size{}, verified{};
    // Aggregated in RAM, logged once when the operation returns (not per chunk).
    std::uint64_t read_us{}, write_us{}, hash_us{}, verify_us{}, reuse_verify_us{};
    std::uint64_t copied_bytes{}, saved_source_bytes{}, final_reread_saved_bytes{};
    bool published{};
    void At(const char* name, const char* tag) { stage=name;event=tag; }
    void DescribePartial(const char* source,const char* destination,std::size_t present,std::size_t expected,
                         std::size_t found,std::size_t checked) {
        partial_source=std::string("Expected files on the selected storage"_nx)+" ("+source+"): "+
            std::to_string(present)+" / "+std::to_string(expected);
        partial_source+="\n"+std::string("Missing source files found on the destination"_nx)+" ("+destination+"): "+
            std::to_string(found)+" / "+std::to_string(expected-present);
        if(checked<expected-present){
            partial_source+="\n";
            partial_source+="The destination check could not finish."_nx;
        }
        partial_source+="\n\n";
        partial_source+="Check both locations in Installed games. A move needs a complete source copy. The original game files were kept."_nx;
    }
    std::string Message() const {
        if(!partial_source.empty())return partial_source;
        return std::string(published ? "Files copied and verified. The HOME refresh did not finish."_nx : "Copy stopped."_nx)+
            "\nStopped during: "_nx+stage+".\n\nThe original was not removed."_nx+
            (published ? "\nThe verified destination was kept."_nx :
                "\nThe destination may be incomplete. Keep the original; do not treat this as a completed game."_nx)+
            "\n\nDetails saved to switch/nexusmanager/nexus.log."_nx;
    }
};
struct RemovalReport {
    std::string stage{"Preparing source cleanup"_nx};
    std::size_t removed{}, shared{};
    bool removal_started{};
};
enum class TransferPhase { Copy, Remove, Complete };
struct TransferReport {
    CopyReport copy;
    RemovalReport removal;
    TransferPhase phase{TransferPhase::Copy};
    bool move{},recovery_saved{};
    std::string Message() const {
        if(phase==TransferPhase::Complete){
            if(!move)return "Copy complete. Both copies were kept.\n\nYour save data is unchanged."_nx;
            return std::string("Move complete. The game is now on the destination."_nx)+
                (removal.shared?"\nFiles also used by other games were kept on the source."_nx:"\nThe original game files were removed."_nx)+
                "\n\nYour save data is unchanged."_nx;
        }
        if(phase==TransferPhase::Copy)return copy.Message();
        return std::string("The destination copy was verified and kept.\nStopped during: "_nx)+removal.stage+".\n\n"+
            (removal.removal_started?"Source cleanup started. The original may now be incomplete.\nUse the destination copy. Do not delete leftover files manually or start another move to finish cleanup."_nx:
                "The original was not removed. Both copies were kept."_nx)+
            (recovery_saved?"\n\nUse Help & recovery > Finish interrupted move. Manager will recheck the destination and remove only the remaining originals; it will not copy the game again."_nx:"")+
            "\n\nYour save data is unchanged. Details saved to switch/nexusmanager/nexus.log."_nx;
    }
};
}
