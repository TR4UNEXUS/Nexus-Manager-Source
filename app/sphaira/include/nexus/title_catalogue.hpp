// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <switch.h>
#include <string>

namespace nexus::titles {
    std::string TicketGameName(u64 title, u8& type);
    std::string GameName(const NcmContentMetaKey& key, u64 application);
}
