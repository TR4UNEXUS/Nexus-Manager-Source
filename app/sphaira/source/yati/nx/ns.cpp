#include "nexus/nx_Client.hpp"
#include "yati/nx/ns.hpp"
#include "yati/nx/service_guard.h"
#include "defines.hpp"
#include <algorithm>

namespace sphaira::ns {
namespace {

Service g_nsAppSrv;
bool g_ns_acquired{};
bool g_ns_child_owned{};

NX_GENERATE_SERVICE_GUARD(nsEx);

Result _nsExInitialize() {
    R_TRY(nsInitialize());
    g_ns_acquired = true;

    if (hosversionAtLeast(3,0,0)) {
        const auto opened=nsGetApplicationManagerInterface(&g_nsAppSrv);
        nexus::Log("install-open-application-interface",opened);
        R_TRY(opened);
        g_ns_child_owned = true;
    } else {
        g_nsAppSrv = *nsGetServiceSession_ApplicationManagerInterface();
    }

    R_SUCCEED();
}

void _nsExCleanup() {
    // ServiceGuard invokes this on failed init too. Never consume another
    // client's NS reference when our nsInitialize failed, or close the
    // pre-3.0 borrowed child twice (nsExit owns it in that case).
    if (g_ns_child_owned) serviceClose(&g_nsAppSrv);
    g_ns_child_owned = false;
    g_nsAppSrv = {};
    if (g_ns_acquired) nsExit();
    g_ns_acquired = false;
}

} // namespace

Result Initialize() {
    return nsExInitialize();
}

void Exit() {
    nsExExit();
}

Result PushApplicationRecord(u64 tid, const ncm::ContentStorageRecord* records, u32 count) {
    return PushApplicationRecordWithType(tid,records,count,ApplicationRecordType_Installed);
}
Result PushApplicationRecordWithType(u64 tid,const ncm::ContentStorageRecord* records,u32 count,u8 event) {
    const struct {
        u8 last_modified_event;
        u8 padding[0x7];
        u64 tid;
    } in = { event, {0}, tid };

    return serviceDispatchIn(&g_nsAppSrv, 16, in,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { records, sizeof(*records) * count } });
}

Result ListApplicationRecordContentMeta(u64 offset, u64 tid, ncm::ContentStorageRecord* out_records, u32 count, s32* entries_read) {
    struct {
        u64 offset;
        u64 tid;
    } in = { offset, tid };

    return serviceDispatchInOut(&g_nsAppSrv, 17, in, *entries_read,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { out_records, sizeof(*out_records) * count } });
}

Result DeleteApplicationRecord(u64 tid) {
    return serviceDispatchIn(&g_nsAppSrv, 27, tid);
}

Result InvalidateApplicationControlCache(u64 tid) {
    return serviceDispatchIn(&g_nsAppSrv, 404, tid);
}

Result GetApplicationRecords(u64 id, std::vector<ncm::ContentStorageRecord>& out) {
    out.clear();
    constexpr s32 max_records = 65536;
    constexpr Result invalid = MAKERESULT(Module_Libnx,LibnxError_BadInput);
    constexpr Result no_sessions = MAKERESULT(21,3);
    // A new title can legitimately have no HOME entry. Prove it by listing on
    // the same session before letting the caller publish an empty history.
    const auto confirm_absent = [id](Result original_error) -> Result {
        NsApplicationRecord page[128]{};
        for (s32 offset = 0; offset <= max_records; offset += 128) {
            s32 count{};
            R_TRY(serviceDispatchInOut(&g_nsAppSrv, 0, offset, count,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers = { { page, sizeof(page) } }));
            R_UNLESS(count >= 0 && count <= 128 && offset + count <= max_records, invalid);
            for (s32 i = 0; i < count; ++i) R_UNLESS(page[i].application_id != id, original_error);
            if (count < 128) R_SUCCEED();
        }
        return original_error;
    };
    s32 expected{};
    const auto counted = nsCountApplicationContentMeta(id, &expected);
    if (R_SUCCEEDED(counted)) {
        R_UNLESS(expected >= 0 && expected <= max_records, invalid);
        if (!expected) R_SUCCEED();
    } else if (counted != no_sessions) {
        return confirm_absent(counted);
    }
    // If the count needs an unavailable extra session, the installer can still
    // list the records on its existing handle. Grow until one call fits them all.
    std::vector<ncm::ContentStorageRecord> records(R_SUCCEEDED(counted) ? size_t(expected) : 16);
    for (;;) {
        s32 read{};
        const auto rc = ListApplicationRecordContentMeta(0, id, records.data(), records.size(), &read);
        if (R_FAILED(rc)) {
            if (counted == no_sessions && records.size() == 16 && rc != no_sessions) return confirm_absent(rc);
            return rc;
        }
        R_UNLESS(read >= 0 && read <= max_records && size_t(read) <= records.size(), invalid);
        if (R_SUCCEEDED(counted)) R_UNLESS(read == expected, invalid);
        if (R_SUCCEEDED(counted) || size_t(read) < records.size()) {
            records.resize(read);
            out.swap(records);
            R_SUCCEED();
        }
        records.resize(std::min(records.size() * 2, size_t(max_records) + 1));
    }
}

Result OpenLaunchVersionSession(u64 id) {
    auto rc = avmInitialize();
    // Only retry opening the session. A failed write must never be replayed.
    // HOME can still hold a service slot after the record was saved.
    // Wait at most 2.2 seconds in total, and only for a busy service.
    constexpr s64 delays_ms[]{100,200,400,500,500,500};
    for (const auto delay : delays_ms) {
        if (rc != MAKERESULT(21,3)) break;
        svcSleepThread(delay * 1'000'000LL);
        rc = avmInitialize();
    }
    if (R_FAILED(rc)) {
        nexus::Log("install-open-launch-version-service", rc, id);
        return rc;
    }
    return 0;
}

Result PushLaunchVersion(u64 id, u32 version) {
    R_TRY(OpenLaunchVersionSession(id));
    ON_SCOPE_EXIT(avmExit());
    const auto rc = avmPushLaunchVersion(id, version);
    if (R_FAILED(rc)) nexus::Log("install-write-launch-version", rc, id);
    return rc;
}

Result SetLowestLaunchVersion(u64 id) {
    std::vector<ncm::ContentStorageRecord> records;
    R_TRY(GetApplicationRecords(id, records));

    return SetLowestLaunchVersion(id, records);
}

Result SetLowestLaunchVersion(u64 id, std::span<const ncm::ContentStorageRecord> records) {
    u32 new_version = 0;
    bool found = false;
    for (const auto& record : records) {
        if (!IsLaunchVersionKey(record.key)) continue;
        found = true;
        new_version = std::max(new_version, record.key.version);
    }

    if (!found) return 0;
    return PushLaunchVersion(id, new_version);
}

} // namespace sphaira::ns
