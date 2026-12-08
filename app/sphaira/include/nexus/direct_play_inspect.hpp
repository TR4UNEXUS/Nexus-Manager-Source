// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/direct_play_library.hpp"
#include "yati/source/base.hpp"
#include "yati/nx/keys.hpp"
namespace sphaira::yati {
Result InspectDirectPlayPackage(source::Base& source,const std::string& path,u64 size,const keys::Keys& keys,
                                std::vector<nexus::direct_play::Record>& records,std::string& detail);
}
