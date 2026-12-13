"""Execute extracted production RPC glue against fake OS/pipe boundaries; no live IPC/UAC."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/hook-host-transport"


def extract(source, name, prefix):
    match = re.search(r"^" + prefix + re.escape(name) + r"[(][^;{}]*[)][^;{}]*[{]", source, re.M)
    if not match:
        raise ValueError("missing production function: " + name)
    depth, end = 1, match.end()
    while depth:
        if end >= len(source):
            raise ValueError("unbalanced production function: " + name)
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[match.start():end]


PRELUDE = r'''#include <windows.h>
#include <NovaKeyHookHost.h>
#include <mutex>
#include <vector>
#include <string>
#include <cstdio>
#include <cstdlib>
using namespace nova::keyhookhost;
struct Host { HWND window=nullptr; Lease lease; bool provisional=false,stopping=false; } g;
struct Transport { HANDLE pipe=nullptr,stop=nullptr,request_ready=nullptr,response_ready=nullptr; std::mutex lock; RpcRequest request{};DWORD actual_pid=0,value=0,arm_status=0;uint64_t actual_birth=0;bool pending=false,finish=false,commit=false; } rpc;
static unsigned checks=0,clears=0,seeds=0,closes=0;
static DWORD now=100;
static bool live=true,installed=true;
static std::vector<std::string> trace;
static RpcRequest incoming{};
static RpcResponse prepared{},finalFrame{};
static int transferStep=0,failStep=-1;
static bool expireCommit=false,replaceBeforeCancel=false;
static const HANDLE stopHandle=reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1));
static const HANDLE requestHandle=reinterpret_cast<HANDLE>(static_cast<uintptr_t>(2));
void check(bool ok,const char* label){++checks;if(!ok){std::fprintf(stderr,"FAIL: %s\n",label);std::exit(2);}}
void ServiceRequest();
BOOL FakeResetEvent(HANDLE){return TRUE;}
BOOL FakeSetEvent(HANDLE){return TRUE;}
DWORD FakeGetTickCount(){return now;}
ULONGLONG FakeGetTickCount64(){return now;}
bool Live(){return live;}
void Seed(){++seeds;trace.push_back("seed");}
void Clear(){++clears;g.lease.identity={};g.lease.sequence=0;g.provisional=false;trace.push_back("clear");}
BOOL FakeIsWindow(HWND w){return w!=nullptr;}
DWORD FakeGetWindowThreadProcessId(HWND,DWORD* pid){*pid=77;return 99;}
BOOL FakeProcessIdToSessionId(DWORD,DWORD* session){*session=4;return TRUE;}
HANDLE FakeOpenProcess(DWORD,BOOL,DWORD){return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(6));}
BOOL FakeCloseHandle(HANDLE){return TRUE;}
BOOL FakePostMessageW(HWND,UINT m,WPARAM,LPARAM){if(m==WM_CLOSE){++closes;trace.push_back("close");}return TRUE;}
DWORD FakeWaitForSingleObject(HANDLE,DWORD){return transferStep<0?WAIT_OBJECT_0:WAIT_TIMEOUT;}
HANDLE FakeCreateEventW(LPSECURITY_ATTRIBUTES,BOOL,BOOL,LPCWSTR){return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(7));}
BOOL FakeConnectNamedPipe(HANDLE,LPOVERLAPPED){return TRUE;}
DWORD FakeGetLastError(){return ERROR_SUCCESS;}
BOOL FakeGetOverlappedResult(HANDLE,LPOVERLAPPED,LPDWORD,BOOL){return TRUE;}
BOOL FakeCancelIoEx(HANDLE,LPOVERLAPPED){return TRUE;}
BOOL FakeGetNamedPipeClientProcessId(HANDLE,PULONG pid){*pid=77;return TRUE;}
BOOL FakeDisconnectNamedPipe(HANDLE){trace.push_back("disconnect");transferStep=-1;return TRUE;}
DWORD FakeWaitForMultipleObjects(DWORD,const HANDLE*,BOOL,DWORD){
 if(expireCommit&&rpc.finish&&rpc.commit)now=1000;
 if(replaceBeforeCancel&&rpc.finish&&!rpc.commit){g.lease.identity.token=999;g.lease.sequence=100;}
 ServiceRequest();return WAIT_OBJECT_0;
}
namespace fake {
bool SameSession(DWORD){return true;}
bool Alive(HANDLE){return true;}
bool SameUser(HANDLE){return true;}
uint64_t Birth(HANDLE){return 45;}
bool InstalledImage(HANDLE,const wchar_t*){return installed;}
bool Transfer(HANDLE,bool write,void* data,DWORD bytes,DWORD,HANDLE){
 const int step=transferStep++;trace.push_back(std::string(write?"write":"read")+std::to_string(step));
 if(step==failStep)return false;
 if(step==0){check(!write&&bytes==sizeof(RpcRequest),"worker reads fixed request");std::memcpy(data,&incoming,bytes);return true;}
 if(step==1){check(write&&bytes==sizeof(RpcResponse),"worker writes preparation");prepared=*static_cast<RpcResponse*>(data);return true;}
 if(step==2){check(!write,"worker reads preparation ACK");std::memcpy(data,&prepared,bytes);return true;}
 if(step==3){check(write,"worker writes final commit");finalFrame=*static_cast<RpcResponse*>(data);return true;}
 if(step==4){check(!write,"worker reads final receipt");std::memcpy(data,&finalFrame,bytes);return true;}
 check(false,"unexpected transfer");return false;
}
}
// ARM behavior is a fake boundary; lease commit/cancel and worker ordering below are production.
LRESULT OnSnapshot(HWND,const COPYDATASTRUCT& data){
 if(g.stopping)return 0;
 Snapshot s{};std::memcpy(&s,data.lpData,sizeof(s));g.lease.identity={s.pid,s.reply,s.token,s.birth};g.lease.sequence=s.sequence;g.lease.updated=now;return 3;
}
LRESULT OnPoll(HWND,const COPYDATASTRUCT&){return 0;}
'''

TESTS = r'''
void Reset(DWORD tag=kSnapshotTag){now=100;live=installed=true;clears=seeds=closes=0;g.lease.identity={};g.lease.sequence=0;g.provisional=g.stopping=false;trace.clear();transferStep=0;failStep=-1;expireCommit=replaceBeforeCancel=false;rpc.stop=stopHandle;rpc.request_ready=requestHandle;rpc.pending=rpc.finish=rpc.commit=false;rpc.value=rpc.arm_status=0;incoming={};incoming.magic=kRpcMagic;incoming.version=kVersion;incoming.nonce=123;incoming.deadline=150;incoming.sender=11;incoming.tag=tag;prepared=finalFrame={};
 if(tag==kSnapshotTag){Snapshot s{};s.size=sizeof(s);s.version=kVersion;s.pid=77;s.session=4;s.reply=11;s.token=456;s.birth=45;s.sequence=9;s.armed=1;s.modifier=kCtrl;s.mask=1;incoming.bytes=sizeof(s);std::memcpy(incoming.payload,&s,sizeof(s));}
 else {StopRequest s{sizeof(s),kVersion,77,4};incoming.bytes=sizeof(s);std::memcpy(incoming.payload,&s,sizeof(s));}
}
bool Before(const char* a,const char* b){size_t ai=trace.size(),bi=trace.size();for(size_t i=0;i<trace.size();++i){if(trace[i]==a)ai=i;if(trace[i]==b)bi=i;}return ai<bi;}
int main(){
 Reset();PipeWorker(nullptr);check(finalFrame.value==3,"final reply confirms finalFrame ARM");check(!g.provisional&&seeds==1,"ACK commits provisional lease");check(Before("read4","disconnect"),"server waits final receipt before disconnect");
 Reset();failStep=2;PipeWorker(nullptr);check(g.lease.identity.token==0&&clears==1,"failed preparation ACK revokes lease");check(seeds==0,"failed ACK cannot commit");
 Reset();expireCommit=true;PipeWorker(nullptr);check(finalFrame.value==0,"expired commit reply rejects readiness");check(g.lease.identity.token==0&&seeds==0,"deadline blocks late ARM");
 Reset();failStep=4;PipeWorker(nullptr);check(clears==1&&g.lease.identity.token==0,"missing final read receipt revokes exact lease");
 Reset();failStep=4;replaceBeforeCancel=true;PipeWorker(nullptr);check(clears==0&&g.lease.identity.token==999,"timed-out cancellation cannot clear successor identity");
 Reset(kStopTag);failStep=1;PipeWorker(nullptr);check(g.stopping&&clears==1,"authenticated STOP latches before reply failure");check(closes==1&&Before("clear","close"),"STOP closes even when reply fails");
 Snapshot s{};COPYDATASTRUCT data{};data.cbData=sizeof(s);data.lpData=&s;check(OnSnapshot(reinterpret_cast<HWND>(11),data)==0,"stopped fixture rejects ARM");
 Reset(kStopTag);installed=false;PipeWorker(nullptr);check(!g.stopping&&closes==0,"unauthorized STOP cannot latch or close");
 // Exercise exact cancellation production ServiceRequest without running a worker.
 Reset();Snapshot snap{};std::memcpy(&snap,incoming.payload,sizeof(snap));rpc.request=incoming;rpc.finish=rpc.pending=true;rpc.commit=false;g.lease.identity={snap.pid,snap.reply,snap.token,snap.birth};g.lease.sequence=snap.sequence+1;ServiceRequest();check(clears==0&&g.lease.sequence==10,"same identity newer sequence survives cancellation");
 std::printf("PASS: %u production transport glue assertions; fake OS and pipe boundaries, no live IPC/UAC\n",checks);return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", default="x64", choices=["x64", "x86"])
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    source = (ROOT / "nova/hookhost/hook_host.cpp").read_text(encoding="utf-8-sig")
    methods = "\n".join([extract(source,"OnStop",r"LRESULT "),extract(source,"ServiceRequest",r"void "),extract(source,"PipeWorker",r"DWORD WINAPI ")])
    snapshot = extract(source,"OnSnapshot",r"LRESULT ")
    assert re.search(r"if\s*[(]g[.]stopping[)]\s*return 0;", snapshot), "production snapshot must reject shutdown latch"
    header = (ROOT / "include/NovaKeyHookHost.h").read_text(encoding="utf-8-sig")
    client = extract(header, "Send", r"inline bool ")
    final_read = client.index("Transfer(pipe, false, &committed")
    final_receipt = client.index("Transfer(pipe, true, &committed", final_read)
    assert final_read < final_receipt < client.index("CloseHandle(pipe)", final_read), "client must read committed reply and write receipt before closing"
    # Client receipt/latch checks are source contracts, not live IPC behavior.
    # Only API boundaries are replaced; production control flow and validations remain literal.
    methods = methods.replace("detail::", "fake::")
    names = ["ResetEvent","SetEvent","GetTickCount64","GetTickCount","IsWindow","GetWindowThreadProcessId","ProcessIdToSessionId","OpenProcess","CloseHandle","PostMessageW","WaitForSingleObject","CreateEventW","ConnectNamedPipe","GetLastError","GetOverlappedResult","CancelIoEx","GetNamedPipeClientProcessId","DisconnectNamedPipe","WaitForMultipleObjects"]
    for name in names:
        methods = re.sub(r"\b" + name + r"\b", "Fake" + name, methods)
    if args.self_test:
        print("PASS: production STOP, RPC service and worker extracted; source checks only, no execution")
        return
    compiler = shutil.which("cl")
    if not compiler:
        raise SystemExit("cl required; run from a VS Developer Command Prompt")
    out = BUILD / args.arch
    out.mkdir(parents=True, exist_ok=True)
    cpp, obj, exe = [out / ("transport_test" + ext) for ext in [".cpp", ".obj", ".exe"]]
    cpp.write_text(PRELUDE + methods + TESTS, encoding="utf-8")
    env = os.environ.copy()
    env.pop("CL",None); env.pop("_CL_",None)
    subprocess.run([compiler,"/nologo","/std:c++17","/EHsc","/W4","/WX","/utf-8","/UNDEBUG","/I"+str(ROOT/"include"),str(cpp),"/Fo"+str(obj),"/Fe"+str(exe),"user32.lib","advapi32.lib","shell32.lib"],cwd=ROOT,env=env,check=True,timeout=180)
    subprocess.run([str(exe)],cwd=ROOT,env=env,check=True,timeout=30)


if __name__ == "__main__":
    main()
