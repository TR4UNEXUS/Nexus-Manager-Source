// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <switch.h>
#include <string>
namespace nexus::hats {
bool SupportsPcLibrary();
bool OfferFirmwareRecovery(Result result, const std::string& context = {});
}
