// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/nx_Client.hpp"

namespace nexus {
// A missing path and an unavailable volume need different recovery actions.
// Only forward known USB connection errors, never arbitrary filesystem errors.
inline Result MediaStatus(const Status& s, u64 expected) {
    if(expected && s.generation && s.generation != expected) return MAKERESULT(140,208);
    if(s.Available()) return 0;
    if(s.result == MAKERESULT(140,208) || s.result == MAKERESULT(140,401) ||
       s.result == MAKERESULT(140,206)) return s.result;
    return MAKERESULT(140,0);
}

// Only the initial status request can wait for a mount to finish. Pin the
// first observed generation even if the caller did not specify one.
inline Result AwaitUsbDestination(Client& client, u64 expected, Status& s) {
    constexpr u8 Mounting = 3;
    for(unsigned poll = 0; ; ++poll) {
        const auto rc = client.Query(s);
        if(R_FAILED(rc)) return rc;
        if(!expected) expected = s.generation;
        if(!expected || s.generation != expected || s.state != Mounting ||
           s.ready || s.result || poll == 5) {
            const auto result = MediaStatus(s, expected);
            if(poll || R_FAILED(result)) Log("usb-destination-ready", result, poll);
            return result;
        }
        svcSleepThread(100000000LL);
    }
}
}

