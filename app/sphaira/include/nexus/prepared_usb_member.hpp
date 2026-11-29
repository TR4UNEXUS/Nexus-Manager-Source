// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nexus/nx_Client.hpp>
#include <array>
#include <functional>

namespace nexus {
inline constexpr Result PreparedNoSpace = MAKERESULT(2,30);

// One raw, content-addressed NCA. The caller retains its USB session through destruction.
class PreparedUsbMember {
public:
    using Check = std::function<Result()>;
    using Progress = std::function<void(u64,u64)>;
    PreparedUsbMember() = default;
    PreparedUsbMember(const PreparedUsbMember&) = delete;
    PreparedUsbMember& operator=(const PreparedUsbMember&) = delete;
    ~PreparedUsbMember();

    Result Begin(Client& usb,u64 generation,const NcmContentId& id,const std::string& canonical,
                 u64 size,const u8* expected_hash,const Check& check,const Progress& progress = {});
    Result BeginPackage(Client& io,u64 gen,const std::string& destination,u64 length,const Check& check);
    Result PublishPackage(const std::vector<u8>& header,const Check& check,const Progress& progress = {});
    bool HasVerifiedData() const { return verified; }
    const u8* Digest() const { return digest.data(); }
    Result Append(const void* data,size_t bytes);
    Result Finish(const Check& check,const Progress& progress = {});
    Result Read(u64 offset,void* data,size_t bytes,u64& actual) const;
    Result Publish(const Check& check,const Progress& progress = {});

private:
    Result Verify(const std::string& path,const Check& check,const Progress& progress);
    Result AcquireTemporary(const std::string& shard,const std::string& id,const Check& check);
    void ReleaseTemporary(bool remove);
    Client* usb{};
    u64 generation{}, size{}, written{};
    bool verified{}, has_hash{}, package_mode{};
    Sha256Context package_hash{};
    std::array<u8,16> id{};
    std::array<u8,32> expected{}, digest{};
    std::string canonical, temporary;
};
}
