#pragma once
#include <filesystem>
#include <string>
namespace fs{struct Sd{int CreateDirectoryRecursively(const char* p){std::error_code e;std::filesystem::create_directories(std::string("sdmc:")+p,e);return e.value();}};inline Sd FsNativeSd(){return {};}}

