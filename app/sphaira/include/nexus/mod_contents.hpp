#pragma once
#include "nexus/file_manager.hpp"
#include <optional>

namespace sphaira::modcontents {
inline constexpr char Root[]="/atmosphere/contents";
struct Row {
    bool usb{},directory{},measured{};
    std::string title,path,kind,review;
    u64 bytes{},generation{};
};
struct Listing {
    std::vector<Row> rows;
    std::array<std::string,2> state{};
};
Result Scan(ui::ProgressBox* p,std::optional<u64> usb_generation,Listing& result);
std::string Encode(const Listing&);
Result Remove(ui::ProgressBox*,const Row&,std::string& detail);
}

