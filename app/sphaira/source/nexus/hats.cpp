// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/hats.hpp"
#include "nexus/hats_identity.hpp"
#include "nexus/error_presentation.hpp"
#include "nexus/support_storage.hpp"
#include "nexus/localize.hpp"
#include "app.hpp"
#include "ui/option_box.hpp"

namespace nexus::hats {
namespace {
bool ReadInstalledIdentity(Identity& identity) {
    support::Storage sd;
    support::Bytes bytes;
    return R_SUCCEEDED(sd.Open()) && R_SUCCEEDED(sd.Read(IdentityPath, 16384, bytes)) &&
        !bytes.empty() && ReadIdentity({reinterpret_cast<const char*>(bytes.data()), bytes.size()}, identity);
}
}

bool SupportsPcLibrary() {
    Identity identity;
    return ReadInstalledIdentity(identity) && PcLibrarySequence(identity.sequence);
}

bool OfferFirmwareRecovery(Result result, const std::string& context) {
    if (R_VALUE(result) != registration::FirmwareUpdateRequired) return false;

    Identity identity;
    std::string message;
    if (ReadInstalledIdentity(identity)) {
        message = "HATS on this SD card: "_nx + identity.version + "\n";
    }
    message += "The running USB firmware does not support this operation."_nx;
    message += "\n\n";
    message += "Fully power off the Switch. In Hekate, choose Launch and select your Nexus CFW entry. If the error returns, reinstall your edition with the separate Nexus HATS Installer app."_nx;
    const auto detail = presentation::Context(context);
    if (!detail.empty()) message += "\n\n" + detail;
    sphaira::App::Push<sphaira::ui::OptionBox>(message, "Back"_nx, [](auto){});
    return true;
}
}
