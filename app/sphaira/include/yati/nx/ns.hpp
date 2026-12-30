#pragma once

#include "ncm.hpp"

#include <switch.h>
#include <span>
#include <vector>

namespace sphaira::ns {

enum ApplicationRecordType {
    ApplicationRecordType_Running         = 0x0,
    ApplicationRecordType_Installed       = 0x3,
    ApplicationRecordType_Downloading     = 0x4,
    // application is gamecard, but gamecard isn't insterted
    ApplicationRecordType_GamecardMissing = 0x5,
    ApplicationRecordType_Downloaded      = 0x6,
    ApplicationRecordType_Updated         = 0xA,
    ApplicationRecordType_Archived        = 0xB,
};

Result Initialize();
void Exit();

Result PushApplicationRecord(u64 tid, const ncm::ContentStorageRecord* records, u32 count);
Result PushApplicationRecordWithType(u64 tid,const ncm::ContentStorageRecord* records,u32 count,u8 event);
Result ListApplicationRecordContentMeta(u64 offset, u64 tid, ncm::ContentStorageRecord* out_records, u32 count, s32* entries_read);
Result DeleteApplicationRecord(u64 tid);
Result InvalidateApplicationControlCache(u64 tid);

// helpers

// fills out with the number or records available
Result GetApplicationRecords(u64 id, std::vector<ncm::ContentStorageRecord>& out);
// A successful open owns one libnx reference. Release it with avmExit().
Result OpenLaunchVersionSession(u64 id);
Result PushLaunchVersion(u64 id, u32 version);

// Only the base application and its update contribute to its launch version.
inline bool IsLaunchVersionKey(const NcmContentMetaKey& key) {
    return key.type == NcmContentMetaType_Application || key.type == NcmContentMetaType_Patch;
}

// sets the lowest launch version based on the current record list.
Result SetLowestLaunchVersion(u64 id);
// same as above, but uses the provided record list.
Result SetLowestLaunchVersion(u64 id, std::span<const ncm::ContentStorageRecord> records);

static inline bool IsNsControlFetchSlow() {
    return hosversionAtLeast(20,0,0);
}

} // namespace sphaira::ns
