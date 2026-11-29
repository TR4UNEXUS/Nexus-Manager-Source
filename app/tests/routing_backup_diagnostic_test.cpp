// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/routing_backup_core.hpp"
#include <cassert>
#include <cstring>

int main() {
    using namespace nexus::routing_backup;
    Diagnostic source{};
    source.magic=0x3344584e;
    source.version=1;
    source.stage=15;
    source.result=0x003fe805;
    source.index=1;
    source.reason=5;
    source.row=7;
    source.program_id=42;
    Diagnostic reader{};
    std::memcpy(&reader,&source,DiagnosticSize(0x0f));
    assert(Valid(reader) && !HasMapDetail(reader) && reader.row==UINT32_MAX);
    std::memcpy(&reader,&source,DiagnosticSize(0x1f));
    assert(Valid(reader) && HasMapDetail(reader) && reader.program_id==42);
    reader.reason=12;
    assert(Valid(reader) && !HasMapDetail(reader));
    reader.reason=4;
    reader.row=UINT32_MAX;
    assert(HasMapDetail(reader));
    reader.stage=5;
    assert(!HasMapDetail(reader));
}
