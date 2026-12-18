// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>

namespace nexus::directplay {
// One game family, including base, updates and add-ons. Keep in sync with
// GameFolderWriter on PC. This is independent of the normal install queue.
inline constexpr std::size_t MaxPackages = 1024;
}
