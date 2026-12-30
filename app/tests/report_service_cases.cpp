using namespace nexus::reports;
size_t Queued(){return std::count_if(disk.begin(),disk.end(),[](auto& e){return e.first.starts_with(std::string(Root)+"/")&&e.first.ends_with(".json");});}
void Reset(){Stop();last_attempt.clear();last_delivery=ReportDelivery::Idle;manual_pending=false;upload_result=0;nexus::updates::simulateDelivery=ReportDelivery::Network;disk.clear();trace.clear();seen.clear();preference=-2;offered=false;started=false;finished=false;cancel=false;last_receipt.clear();next_attempt={};starts=sends=notifications=0;send_rc=0;bad_receipt=write_receipt_failure=remove_failure=sd_failure=false;nexus::lifecycle::foreground=true;resume_pending=false;resume_reports=0;crash_scanned=false;previous_battery_valid=false;nexus::diagnostics::game=0;}
int main(){
 {
  const std::string live="build_id=NX6\nusb_live_snapshot_generation=4\n";
  const std::string saved="build_id=NX6\r\nmedia_generation=4\r\nusb_reader_lun_count=3\nusb_reader_empty_lun_mask=0x0005\n"
    "usb_link_rechecks=8\nusb_link_recovered=5\nusb_slots_skipped=3\nusb_stability_test=NX6-T1\n"
    "usb_link_query_failures=/private\nusb_reader_unknown=555\npath=/private\n";
  const auto counters=LastUsbCounters(live,saved);
  assert(counters.find("usb_last_status_reader_lun_count=3\n")!=counters.npos);
  assert(counters.find("usb_last_status_reader_empty_lun_mask=0x0005\n")!=counters.npos);
  assert(counters.find("usb_last_status_nx6_t1=1\n")!=counters.npos);
  assert(counters.find("usb_last_status_link_recovered=5\n")!=counters.npos);
  assert(counters.find("private")==counters.npos && counters.find("unknown")==counters.npos);
  assert(FirmwareLines(counters)==counters);
  assert(LastUsbCounters("build_id=NX2\nusb_live_snapshot_generation=4\n",saved).empty());
  assert(LastUsbCounters("build_id=NX6\nusb_live_snapshot_generation=5\n",saved).empty());
  assert(LastUsbCounters(live,saved+"media_generation=4\n").empty());
  assert(LastUsbCounters(live,"").empty());
  Reset();assert(!SetPreference(true));
  disk["/atmosphere/logs/usb_storage_status.txt"]={saved.begin(),saved.end()};
  QueueFailure("install",1);assert(Queued()==1);
  for(const auto& [name,bytes]:disk)if(name.ends_with(".json")){
   const std::string body(bytes.begin(),bytes.end());bool manual=true;
   assert(QueuedPayload(body,manual)&&!manual);
   assert(body.find("usb_last_status_link_recovered=5")!=body.npos);
   assert(body.find("usb_live_snapshot_current=1")!=body.npos&&body.find("private")==body.npos);
  }
  Reset();
 }
 const auto scan_modules=[]{
  nexus::support::Storage s;
  auto& bytes=disk["/switch/nexusmanager/nexus.log"];bytes.clear();
  ObserveModules(s);return std::string(bytes.begin(),bytes.end());
 };
 Reset();
 const std::string contents="/atmosphere/contents/";
 disk[contents+"00FF69636F6EFF00/flags/boot2.flag"]={};
 disk[contents+"0000000000000001/flags/boot2.flag.off"]={};
 disk[contents+"0000000000000002/icon.jpg"]={'x'};
 disk[contents+"0000000000000003"]={};
 disk[contents+"wrong/flags/boot2.flag"]={};
 disk[contents+"0000000000000004/flags/boot2.flag/dummy"]={};
 const auto scan=scan_modules();
 assert(scan.find("report-configured-module-count rc=0x00000000 value=1\n")!=scan.npos);
 assert(scan.find("report-configured-module-id rc=0x00000000 value="+std::to_string(0x00FF69636F6EFF00ULL))!=scan.npos);
 assert(scan.find(contents)==scan.npos);
 nexus::support::failModuleQuery=true;const auto failure=scan_modules();nexus::support::failModuleQuery=false;
 assert(failure.find("report-module-scan-failed")!=failure.npos&&failure.find("report-configured-module-count")==failure.npos);
 Reset();
 for(unsigned i=0;i<15;++i)disk[contents+"42000000000000"+std::to_string(10+i)+"/flags/boot2.flag"]={};
 const auto capped=scan_modules();unsigned ids{};
 for(size_t at=0;(at=capped.find("event=report-configured-module-id ",at))!=capped.npos;++at)++ids;
 assert(ids==12&&capped.find("report-configured-module-count rc=0x00000000 value=15\n")!=capped.npos);
 // A failed receipt or a rejected upload cannot hold the whole queue hostage.
 Reset();assert(!SetPreference(true));QueueFailure("install",21);QueueFailure("repair",22);
 assert(Queued()==2);cancel=false;send_rc=Fault;nexus::updates::simulateDelivery=ReportDelivery::Rejected;
 assert(UploadOne()==Fault&&Queued()==2&&Status().find("declined")!=std::string::npos);
 const auto first=std::string(Root)+"/"+last_attempt;assert(disk.contains(first));
 send_rc=0;assert(!UploadOne()&&Queued()==1&&disk.contains(first));
 bad_receipt=true;assert(UploadOne()==nexus::Invalid&&Queued()==1);
 assert(Status().find("did not confirm")!=std::string::npos);
 bad_receipt=false;assert(!UploadOne()&&Queued()==0);
 Reset();assert(!SetPreference(true));
 disk[std::string(Root)+"/"+std::string(64,'0')+".json"].resize(MaxReport+1);
 QueueFailure("install",23);cancel=false;assert(!UploadOne()&&sends==1&&Queued()==1);
 assert(!UploadOne()&&sends==1&&last_delivery==ReportDelivery::Storage);
 assert(!ClearQueued()&&last_delivery==ReportDelivery::Idle);
 Reset();assert(!SetPreference(false));std::string detail;
 next_attempt=std::chrono::steady_clock::now()+std::chrono::seconds(30);
 assert(!QueueManual("Test offline",detail));send_rc=Fault;nexus::updates::simulateDelivery=ReportDelivery::Certificate;
 Poll(true);assert(sends==1&&Queued()==1);Poll(true);assert(sends==1&&Status().find("verify the report server")!=std::string::npos);
 send_rc=0;next_attempt={};Poll(true);assert(sends==2&&!Queued());Poll(false);
 assert(last_delivery==ReportDelivery::Idle);
 Reset();
 const std::string pack=R"({"schema":1,"product":"Nexus HATS","sequence":6,"version":"NX6","release_tag":"vNX6","atmosphere":"1.12.3","edition":"standard-hoc","components":{"xenosphere":"1.12.3","switchu":"1.6.0"}})";
 disk[nexus::hats::IdentityPath]={pack.begin(),pack.end()};
 const auto packScan=scan_modules();assert(Queued()==0);
 for(const char* label:{"report-pack-xenosphere","report-pack-switchu"})
  assert(packScan.find(std::string("event=")+label+" rc=0x00000000 value=1\n")!=packScan.npos);
 Reset();assert(OfferChoice()&&!OfferChoice());QueueFailure("install",1);assert(!Queued());
 assert(!SetPreference(false));QueueFailure("repair",2);assert(!Queued());
 assert(!SetPreference(true));QueueFailure("install",1);QueueFailure("install",1);QueueFailure("install",0);assert(Queued()==1);
 for(const auto& [name,bytes]:disk)if(name.ends_with(".json")){
  const std::string body(bytes.begin(),bytes.end());
  assert(body.find("report-failure-install rc=0x00000001")!=std::string::npos);
  assert(body.find("usb_live_snapshot_current=1")!=std::string::npos);
  assert(body.find("usb_completion_failure_wait_ns=123")!=std::string::npos);
  assert(body.find("password=private")==std::string::npos);
 }
 Poll(false);assert(!starts&&!sends);nexus::lifecycle::foreground=false;Poll(true);assert(!starts);nexus::lifecycle::foreground=true;
 send_rc=Fault;Poll(true);assert(starts==1&&sends==1&&Queued()==1);Poll(false);assert(!started);Poll(true);assert(starts==1); // retry delay
 cancel=false;send_rc=0;bad_receipt=true;assert(UploadOne()==nexus::Invalid&&Queued()==1);assert(!disk.contains(Receipt));
 bad_receipt=false;write_receipt_failure=true;assert(UploadOne()==Fault&&Queued()==1);write_receipt_failure=false;remove_failure=true;assert(UploadOne()==Fault&&Queued()==1&&disk.contains(Receipt));
 remove_failure=false;trace.clear();assert(!UploadOne()&&!Queued());assert(trace.size()==2&&trace[0]==std::string("write:")+Receipt&&trace[1].starts_with("remove:"));
 Reset();assert(!SetPreference(true));QueueFailure("repair",1);assert(Queued()==1);assert(!SetPreference(false));cancel=false;assert(!UploadOne()&&sends==0&&Queued()==1);
 std::string preview;assert(!QueueManual("Game did not start",preview));assert(Queued()==2);cancel=false;assert(!UploadOne()&&sends==1&&Queued()==1); // manual is explicitly authorised
 assert(QueueManual("password: private",preview)==nexus::Invalid);assert(Queued()==1);
 disk[std::string(Root)+"/other.txt"]={'a'};assert(!ClearQueued()&&!Queued()&&disk.contains(std::string(Root)+"/other.txt"));
 Reset();assert(!SetPreference(true));for(unsigned i=1;i<=20;++i)QueueFailure("install",i);assert(Queued()==MaxQueued);assert(QueueManual("overflow",preview)==nexus::Unavailable);
 Reset();sd_failure=true;assert(SetPreference(true)==Fault&&Preference()==0);QueueFailure("repair",1);assert(!Queued());
 Reset();const std::string status="usb_query=0x00000000 mounted=1 ready=1 state=0 usb_result=0x00000000 backup_query=0x00000000 backup_flags=1 backup_result=0x00000000";
 const auto valid=Payload("0.2.28","manual",0,"user description","","",status);bool manual{};assert(QueuedPayload(valid,manual)&&manual);
 auto bad=valid;bad.replace(bad.find(status),status.size(),"private details");assert(!QueuedPayload(bad,manual));
 bad=valid;bad.replace(bad.find("manual"),6,"install");assert(!QueuedPayload(bad,manual));
 bad=valid;bad.replace(bad.find("manual"),6,"manual\\u0000secret");assert(!QueuedPayload(bad,manual));
 bad=valid;bad.insert(1,"\"schema\":1,");assert(!QueuedPayload(bad,manual));
 bad=valid;bad.replace(bad.find("schema\":1")+8,1,"true");assert(!QueuedPayload(bad,manual));
 const auto id=Digest(bad);disk[std::string(Root)+"/"+id+".json"]={bad.begin(),bad.end()};assert(!UploadOne()&&!sends&&Queued()==1);
 Reset();nexus::snapshot_result=Fault;assert(!SetPreference(true));QueueFailure("install",1);assert(Queued()==1);
 for(const auto&[name,bytes]:disk)if(name.ends_with(".json")){const std::string body(bytes.begin(),bytes.end());assert(body.find("usb_live_snapshot_current=0")!=std::string::npos);assert(body.find("usb_live_snapshot_current=1")==std::string::npos);}
 nexus::snapshot_result=0;
 Reset();assert(!SetPreference(true));OnResume();cancel=false;CollectIdleObservations();assert(Queued()==1);
 for(const auto&[name,bytes]:disk)if(name.ends_with(".json")){const std::string body(bytes.begin(),bytes.end());bool manual=true;assert(QueuedPayload(body,manual)&&!manual);assert(body.find("report-auto-applet-resume")!=body.npos);}
 assert(!SetPreference(false));cancel=false;assert(!UploadOne()&&!sends&&Queued()==1);
 Reset();assert(!SetPreference(true));nexus::diagnostics::game=0x0100000000010000;QueueFailure("install",9);nexus::diagnostics::game=0x0100000000020000;QueueFailure("install",9);assert(Queued()==2);
 Reset();const std::string legacy="NEXUS-REPORTS-1 enabled\n";disk[Choice]={legacy.begin(),legacy.end()};assert(Preference()==-1&&OfferChoice());
 const auto add_crash=[](long long age,const char* title="010013c00e930000"){
  char name[64];snprintf(name,sizeof(name),"%011lld_%s.log",(long long)std::time(nullptr)-age,title);
  const std::string body=std::string("Atmosph\u00e8re Crash Report (v1.7):\nNexus HATS: NX2\nResult: 0x299C02\nProgram ID: ")+title+"\nType: User Break\nRegisters: PRIVATE_RAW_MEMORY\npassword: PRIVATE_PASSWORD\n";
  disk[std::string("/atmosphere/crash_reports/")+name]={body.begin(),body.end()};return std::string(name);
 };
 Reset();assert(!SetPreference(true));auto crash_name=add_crash(60);cancel=false;CollectIdleObservations();assert(Queued()==1);
 assert(disk.contains(std::string(Root)+"/last-crash.txt"));
 for(const auto&[name,bytes]:disk)if(name.ends_with(".json")){
  const std::string body(bytes.begin(),bytes.end());bool manual=true;assert(QueuedPayload(body,manual)&&!manual);
  const auto capture=body.find("event=report-auto-game-crash");
  const auto identity=body.find("event=report-crash-hats-sequence rc=0x00000000 value=2",capture);
  const auto origin=body.find("event=report-origin",identity);
  assert(capture<identity&&identity<origin&&origin!=body.npos);
  assert(body.find("Nexus HATS:")==body.npos);
  assert(body.find("report-auto-game-crash")!=body.npos&&body.find("PRIVATE_RAW_MEMORY")==body.npos&&body.find("PRIVATE_PASSWORD")==body.npos);
 }
 assert(!ClearQueued());crash_scanned=false;cancel=false;CollectIdleObservations();assert(!Queued());
 Reset();assert(!SetPreference(true));add_crash(8*24*60*60);cancel=false;CollectIdleObservations();assert(!Queued());
 Reset();assert(!SetPreference(true));add_crash(-3600);cancel=false;CollectIdleObservations();assert(!Queued());
 Reset();assert(!SetPreference(false));add_crash(60);cancel=false;CollectIdleObservations();assert(!Queued());
 std::cout<<"PASS: production report queue, consent, idle/retry gating, receipt persistence, deduplication, limits, live snapshot/fallback and private-field rejection.\n";
}
