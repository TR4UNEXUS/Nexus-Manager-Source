// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace nexus::updates {
// Local UI status only. No addresses, response bodies or credentials are logged.
enum class ReportDelivery { Idle, Network, Certificate, Busy, Rejected, Receipt, Storage };
}
