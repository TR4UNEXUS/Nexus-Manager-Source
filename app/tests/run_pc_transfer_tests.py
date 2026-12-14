"""Exercise production FTP bridge, staging and USB preflight against isolated disks."""
from pathlib import Path
import os,subprocess,tempfile
root=Path(__file__).resolve().parents[1]
source=(root/'sphaira/source/nexus/transfer.cpp').read_text()
fixture=(root/'tests/pc_transfer_fixture.cpp').read_text()
area=source[source.index('constexpr Result Bad='):source.index('class Proxy final:')]
bridge=source[source.index('const char* FtpName('):source.index('FtpVfs bridge_vfs=')]
preflight=source[source.index('        u64 usbPin{};'):source.index('        if(view!=SessionView::Paired)')]
exchange=(root/'sphaira/source/nexus/library_exchange.cpp').read_text()
review=exchange[exchange.index('bool StartPairedRemoval('):exchange.index('bool Consume(')]
direct=(root/'sphaira/source/nexus/direct_upload.cpp').read_text().split('namespace nexus::directupload {',1)[1].rsplit('}',1)[0]
link=(root/'sphaira/include/nexus/direct_upload.hpp').read_text()
fixture=fixture.replace('// PRODUCTION_LINK',link[link.index('struct Link {'):link.index('extern sphaira::')])
fixture=fixture.replace('// DIRECT_UPLOAD_PRODUCTION',direct).replace('// REVIEW_PRODUCTION',review)
wifi=(root/'sphaira/source/nexus/wifi_link.cpp').read_text()
fixture=fixture.replace('// SOCKET_INPUT_PRODUCTION',wifi[wifi.index('struct SocketInput {'):wifi.index('struct Tls {')])
fixture=fixture.replace('// AREA_PRODUCTION',area).replace('// BRIDGE_PRODUCTION',bridge).replace('// USB_PREFLIGHT_PRODUCTION',preflight)
fixture=fixture.replace('// INSTALL_QUEUE_PRODUCTION',source[source.index('bool TakeInstall('):source.index('void Stop()')])
with tempfile.TemporaryDirectory(prefix='nexus-pc-transfer-') as directory:
    work=Path(directory);cpp=work/'test.cpp';cpp.write_text(fixture)
    for opt in ('-O0','-O2'):
        binary=work/('test'+opt)
        subprocess.run(['g++','-std=c++20',opt,'-UNDEBUG','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-Wno-unused-parameter','-Wno-format-truncation',
            '-pthread','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-I',str(root/'sphaira/include'),str(cpp),'-lcrypto','-o',str(binary)],check=True)
        subprocess.run([str(binary)],cwd=work,check=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'handle_segv=0:abort_on_error=1'})
