// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/library_text.hpp"
#include "nexus/title_catalogue.hpp"
#include <yyjson.h>
#include <charconv>
#include <map>
#include <iterator>
#include <string_view>
#include <tuple>

namespace nexus::titles {
namespace {
using Names = std::map<std::tuple<u64,u32,u8>,std::string>;

Names Load() {
    if (R_FAILED(romfsInit())) return {};
    auto* doc = yyjson_read_file("romfs:/nexus/title-catalogue.json", 0, nullptr, nullptr);
    romfsExit();
    if (!doc) return {};
    Names names;
    auto* root = yyjson_doc_get_root(doc);
    if (yyjson_get_uint(yyjson_obj_get(root, "schemaVersion")) == 1) {
        auto* titles = yyjson_obj_get(root, "titles");
        size_t index, count;
        yyjson_val* row;
        yyjson_arr_foreach(titles, index, count, row) {
            const auto* id = yyjson_get_str(yyjson_obj_get(row, "titleId"));
            const auto* kind = yyjson_get_str(yyjson_obj_get(row, "kind"));
            auto* version = yyjson_obj_get(row, "version");
            const auto* name = yyjson_get_str(yyjson_obj_get(row, "gameName"));
            if (!id || std::string_view(id).size() != 16 || !kind || !name || !*name ||
                !yyjson_is_uint(version) || yyjson_get_uint(version) > UINT32_MAX) continue;
            u64 number{};
            const auto parsed = std::from_chars(id, id + 16, number, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != id + 16) continue;
            const std::string_view type(kind);
            u8 code{};
            if (type == "base") code = NcmContentMetaType_Application;
            else if (type == "update") code = NcmContentMetaType_Patch;
            else if (type == "dlc") code = NcmContentMetaType_AddOnContent;
            else continue;
            names.emplace(std::tuple{number, static_cast<u32>(yyjson_get_uint(version)), code}, name);
        }
    }
    yyjson_doc_free(doc);
    return names;
}
const Names& Catalogue(){
    static const Names names=Load();
    return names;
}
}

std::string TicketGameName(u64 title,u8& type){
    // Tickets contain no version. Look up the exact title across all versions for its display name.
    const auto& names=Catalogue();
    auto end=names.upper_bound({title,UINT32_MAX,UINT8_MAX});
    if(end==names.begin())return {};
    const auto& [key,name]=*std::prev(end);
    if(std::get<0>(key)!=title)return {};
    type=std::get<2>(key);
    return name;
}

std::string GameName(const NcmContentMetaKey& key, u64 application) {
    // The caller supplies the family from local metadata. Never use a name to link content.
    switch (key.type) {
        case NcmContentMetaType_Application:
            if (key.id != application) return {};
            break;
        case NcmContentMetaType_Patch:
            if ((key.id & 0xfff) != 0x800 || key.id - 0x800 != application) return {};
            break;
        case NcmContentMetaType_AddOnContent:
            if (key.id < 0x1000 || !(key.id & 0xfff) || ((key.id - 0x1000) & ~u64{0xfff}) != application) return {};
            break;
        default: return {};
    }
    const auto& names = Catalogue();
    const auto it = names.find({key.id, key.version, key.type});
    return it == names.end() ? std::string{} : nexus::librarytext::Display(it->second);
}
}
