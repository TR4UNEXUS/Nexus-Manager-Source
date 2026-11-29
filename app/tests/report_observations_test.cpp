// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/report_observations.hpp"
#include <cassert>
#include <cstdio>
int main(){
    using namespace nexus::reports;
    const std::string name="01795147423_010013c00e930000.log";
    const std::string body="Atmosphere Crash Report (v1.7):\nResult: 0x299C02 (2002-5326)\nProcess Info:\n Program ID: 010013c00e930000\nException Info:\n Type: User Break\n Registers: PRIVATE_REGISTER_DUMP\n password: PRIVATE_PASSWORD\n";
    auto crash=Crash(name,body);assert(crash.valid&&crash.program==0x010013c00e930000&&crash.result==0x299c02&&crash.type==1);
    const auto fatal=Crash(name,"Atmosphere Fatal Report (v1.1):\nResult: 0x299C02\nProgram ID: 010013c00e930000\n");assert(fatal.valid&&fatal.type==4);
    assert(!Crash("../../private",body).valid);assert(!Crash(name,body+"Program ID: 0100000000000001\n").valid);
    auto changed=body;changed.replace(changed.find("010013c00e930000"),16,"010013c00e930001");assert(!Crash(name,changed).valid);
    assert(!Crash(name,"Atmosphere Crash Report\nProgram ID: 010013c00e930000\n").valid);
    const std::string fatal_header="Atmosph\u00e8re Fatal Report (v1.1):\nResult: 0x299C02 (2002-5326)\n\nProgram ID: 010013c00e930000\n";
    const std::string firmware="Firmware:                        23.5.0 (Atmosph\u00e8re 1.12.2-";
    const std::string crash_header="Atmosph\u00e8re Crash Report (v1.7):\n";
    const std::string crash_fields="Result: 0x299C02 (2002-5326)\n\nProcess Info:\n    Program ID: 010013c00e930000\n";
    const auto observed=[&](const std::string& report){
        const auto info=Crash(name,report);
        assert(info.valid);
        return info.hats_sequence;
    };
    assert(observed(fatal_header+firmware+"Nexus-NX1)\n")==1);
    assert(observed(fatal_header+"Process Name:                    example\n"+firmware+"Nexus-NX2)\n")==2);
    assert(observed(crash_header+"Nexus HATS: NX2\n"+crash_fields)==2);
    std::string windows_report;
    for(char c:crash_header+"Nexus HATS: NX21\n"+crash_fields){
        if(c=='\n')windows_report+='\r';
        windows_report+=c;
    }
    assert(observed(windows_report)==21);
    assert(observed(crash_header+crash_fields)==0);
    assert(observed(fatal_header+firmware+"5fa5817)\n")==0);
    assert(observed(fatal_header+firmware+"nexus-clean-s2-1937ccc)\n")==0);
    assert(observed(crash_header+crash_fields+"Nexus HATS: NX83\n")==0);
    assert(observed(fatal_header+firmware+"5fa5817)\nStack Dump:\n"+firmware+"Nexus-NX83)\n")==0);
    assert(observed(fatal_header+"Firmware:    wrong (Atmosph\u00e8re 1.12.2-Nexus-NX1)\n")==0);
    for(const auto bad:{"","0","02","-2","2abc","2 secret","10000000"}){
        assert(observed(crash_header+"Nexus HATS: NX"+bad+"\n"+crash_fields)==0);
        assert(observed(fatal_header+firmware+"Nexus-NX"+bad+")\n")==0);
    }
    assert(observed(crash_header+"Nexus HATS: NX9\nNexus HATS: NX2\n"+crash_fields)==0);
    const auto wrong_id=Crash("01795147423_0100000000000001.log",crash_header+"Nexus HATS: NX2\n"+crash_fields);
    assert(!wrong_id.valid&&!wrong_id.hats_sequence);
    const auto event=[](const char* phase,unsigned value){return std::string("NM2 2026-11-25T12:00:00Z version=0.2.32 session=0000000000000001 uptime_ms=100 operation=1 task=install event=")+phase+" rc=0x00000000 value="+std::to_string(value)+"\n";};
    std::string log=event("install-content-program-id",42)+event("install-package-title-version",65536);
    for(unsigned i=0;i<150;++i)log+=event("copy-progress",i);
    log+=event("report-origin",1);auto filtered=ManagerLines(log);
    assert(filtered.find("install-content-program-id")!=filtered.npos&&filtered.find("install-package-title-version")!=filtered.npos);
    assert(filtered.find("value=149")!=filtered.npos&&std::count(filtered.begin(),filtered.end(),'\n')<=80);
    assert(ManagerLines(filtered)==filtered&&IsAutomaticCapture(filtered));
    assert(!IsAutomaticCapture(filtered+event("report-origin",0)));
    std::string noisy=event("import-failed-readback-home",105);
    for(unsigned i=0;i<120;++i)noisy+=event("report-os-version",i);
    assert(ManagerLines(noisy).find("import-failed-readback-home")!=std::string::npos);
    assert(ManagerLines(body).empty());
    assert(ManagerLines(log+"password=PRIVATE_PASSWORD\n").find("PRIVATE_PASSWORD")==std::string::npos);
    puts("PASS bounded crash extraction, matching title IDs, context retention, origin consent and private-field rejection");
}
