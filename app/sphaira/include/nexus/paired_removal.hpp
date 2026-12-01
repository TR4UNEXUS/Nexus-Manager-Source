// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace sphaira::nexusapp::exchange {
// One in-flight removal. Only the paired channel can submit and query it.
// A retry can retrieve a result, but can never start the same job twice.
template<class Item> class PairedRemoval {
    mutable std::mutex mutex;
    std::string id, status;
    std::optional<Item> pending;
public:
    bool Busy() const { std::scoped_lock lock(mutex); return status=="PENDING"; }
    bool Start(std::string_view nonce,const Item& item) {
        std::scoped_lock lock(mutex);
        if(nonce.size()!=32 || nonce.find_first_not_of("0123456789abcdef")!=nonce.npos ||
           nonce==id || status=="PENDING")return false;
        id=nonce;pending=item;status="PENDING";return true;
    }
    std::optional<Item> Take() {
        std::scoped_lock lock(mutex);
        auto next=std::move(pending);pending.reset();return next;
    }
    void CancelPending() {
        std::scoped_lock lock(mutex);
        if(pending){pending.reset();status="CANCELLED";}
    }
    void Finish(std::string result) {
        std::scoped_lock lock(mutex);status=std::move(result);
    }
    std::string Status(std::string_view nonce) const {
        std::scoped_lock lock(mutex);return !id.empty()&&nonce==id?status:"UNKNOWN";
    }
};
}
