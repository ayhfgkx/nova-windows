"""Compile extracted production elevated TSF wiring against fake OS/helper boundaries.

No hook, UAC prompt, registry write or input injection is performed. --self-test
checks extraction only; the default compiles and executes assertions with MSVC.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "WeaselTSF/KeyEventSink.cpp"
BUILD = ROOT / "build/elevated-hook-tsf"


def extract(source, name, prefix=r"(?:void|bool|LRESULT CALLBACK) WeaselTSF::"):
    match = re.search(r"^" + prefix + re.escape(name) + r"[(][^{};]*[)](?: const)?\s*[{]", source, re.M)
    if not match:
        raise ValueError("missing production method: " + name)
    depth, end = 1, match.end()
    while end < len(source) and depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    if depth:
        raise ValueError("unbalanced production method: " + name)
    return source[match.start():end]


HARNESS = r'''#include <windows.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>
#include <vector>
#include <NovaKeyCapture.h>
#include <NovaLetterJumpReinject.h>
static unsigned checks=0;
static void check(bool ok,const char* why){++checks;if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(2);}}
static HWND replyWindow=reinterpret_cast<HWND>(static_cast<UINT_PTR>(11));
static HWND foregroundWindow=reinterpret_cast<HWND>(static_cast<UINT_PTR>(22));
static DWORD foregroundPid=100;
static SHORT asyncKeys[256]{};
static SHORT FakeGetAsyncKeyState(int vk){return asyncKeys[vk];}
#define GetAsyncKeyState FakeGetAsyncKeyState
static unsigned killCalls=0,setCalls=0,defaultCalls=0;
static UINT_PTR lastTimer=0;
static UINT lastInterval=0;
static void* windowOwner=nullptr;
static HWND FakeGetForegroundWindow(){return foregroundWindow;}
static DWORD FakeGetCurrentProcessId(){return 100;}
static DWORD FakeGetWindowThreadProcessId(HWND,DWORD* pid){*pid=foregroundPid;return 3;}
static BOOL FakeKillTimer(HWND,UINT_PTR timer){++killCalls;lastTimer=timer;return TRUE;}
static UINT_PTR FakeSetTimer(HWND,UINT_PTR timer,UINT interval,TIMERPROC){++setCalls;lastTimer=timer;lastInterval=interval;return timer;}
static LONG_PTR FakeGetWindowLongPtrW(HWND,int){return reinterpret_cast<LONG_PTR>(windowOwner);}
static LRESULT FakeDefWindowProcW(HWND,UINT,WPARAM,LPARAM){++defaultCalls;return 71;}
static UINT FakeMapVirtualKeyW(UINT key,UINT){return key;}
#define GetForegroundWindow FakeGetForegroundWindow
#define GetCurrentProcessId FakeGetCurrentProcessId
#define GetWindowThreadProcessId FakeGetWindowThreadProcessId
#define KillTimer FakeKillTimer
#define SetTimer FakeSetTimer
#ifdef GetWindowLongPtrW
#undef GetWindowLongPtrW
#endif
#define GetWindowLongPtrW FakeGetWindowLongPtrW
#define DefWindowProcW FakeDefWindowProcW
#define MapVirtualKeyW FakeMapVirtualKeyW
namespace nova { namespace trace {
inline void Composition(const char*,unsigned,unsigned){}
inline unsigned LetterSetSize(const std::array<bool,26>& a){unsigned n=0;for(bool v:a)n+=v;return n;}
} namespace keyhook {
constexpr UINT kJumpMessage=WM_APP+0x51;
static std::atomic<unsigned> normalOwned{0};
inline std::atomic<unsigned>& OwnedEdgeMask(){return normalOwned;}
inline unsigned OwnedEdgeVk(){return VK_LCONTROL;}
inline bool OwnedEdgeExtended(){return false;}
struct Published{bool armed=false,enabled=false;unsigned modifier=0,scope=0,mask=0,calls=0;} published;
inline void UpdateArmed(bool a,unsigned m,unsigned s,unsigned mask,bool e){published.armed=a;published.modifier=m;published.scope=s;published.mask=mask;published.enabled=e;++published.calls;}
} namespace keyhookhost {
constexpr UINT kWakeMessage=WM_APP+0x6d;
constexpr UINT_PTR kTimerId=0x4e48;
struct Edge{unsigned vk;bool up,extended;};
struct Client {
 unsigned updates=0,closes=0,handles=0,edgePops=0;bool result=true,ready=true,accepted=true;
 bool lastArmed=false;unsigned lastModifier=0,lastScope=0,lastMask=0;HWND lastReply=nullptr,lastForeground=nullptr;
 int nextLetter=-1;unsigned syncs=0;std::deque<Edge> edges,pendingEdges;
 void SyncOwnedEdges(){++syncs;while(!pendingEdges.empty()){edges.push_back(pendingEdges.front());pendingEdges.pop_front();}}void(*duringHandle)()=nullptr;
 bool Update(HWND r,HWND f,bool a,unsigned m,unsigned s,unsigned mask){++updates;lastReply=r;lastForeground=f;lastArmed=a;lastModifier=m;lastScope=s;lastMask=mask;return result;}
 bool Ready()const{return ready;}
 void Close(){++closes;}
 bool HandleMessage(UINT,WPARAM,LPARAM,int& letter){++handles;if(duringHandle)duringHandle();letter=nextLetter;return accepted;}
 bool TakeOwnedEdge(unsigned& vk,bool& up,bool& extended){if(edges.empty())return false;auto e=edges.front();edges.pop_front();vk=e.vk;up=e.up;extended=e.extended;++edgePops;return true;}
};
}}
struct ITfContext{};
template<class T>struct com_ptr{T* p=nullptr;com_ptr()=default;com_ptr(T* v):p(v){}operator T*()const{return p;}};
class WeaselTSF {
 public:
 nova::KeyCapture _novaKeyCapture;
 nova::keyhookhost::Client _novaElevatedHook;
 bool _novaElevatedReady=false,testArmed=true,authorized=true;
 bool _novaElevatedOwnedEdges[12]{};
 void _NovaClearElevatedOwnedEdges();
 HWND _novaLetterJumpWindow=replyWindow;
 std::array<bool,26> testLetters{};
 nova::tsf::LetterJumpReinject _novaReinject;
 ITfContext testContext;com_ptr<ITfContext> _novaLetterJumpContext;
 unsigned dispatches=0,authCalls=0;WPARAM lastKey=0;std::size_t dispatchEdges=0;
 WeaselTSF(){_novaKeyCapture={true,4,0,1,true,true};testLetters[0]=true;_novaLetterJumpContext=&testContext;}
 bool _LetterJumpArmed(){return testArmed&&_novaKeyCapture.valid&&(_novaKeyCapture.scope==1||_novaKeyCapture.mask!=0);}
 bool _LetterJumpAuthorized(ITfContext* p){++authCalls;return p&&authorized&&_novaKeyCapture.valid&&testArmed;}
 const std::array<bool,26>& _LetterJumpLetters()const{return testLetters;}
 void _DispatchLetterJump(ITfContext*,WPARAM k,LPARAM,const char*){++dispatches;lastKey=k;dispatchEdges=_novaReinject.OwnedEdges().size();}
 struct LetterJumpHookState{bool armed=false,enabled=false;unsigned configured=0,scope=0,candidateMask=0;
 bool operator==(const LetterJumpHookState& o)const{return armed==o.armed&&enabled==o.enabled&&configured==o.configured&&scope==o.scope&&candidateMask==o.candidateMask;}} _novaLetterJumpHookState;
 void _RefreshLetterJumpKeyHook();void _RefreshLetterJumpElevatedHook();void _NovaElevatedOwnedEdge(unsigned,bool,bool);
 void _NovaLetterJumpChord(int);void _NovaNoteHookOwnedEdge();
 static LRESULT CALLBACK _NovaLetterJumpWindowProc(HWND,UINT,WPARAM,LPARAM);
};
// @METHODS@
static WeaselTSF* changing=nullptr;
static void RevokeHook(){changing->_novaKeyCapture.hook=false;}
static void RevokeElevated(){changing->_novaKeyCapture.elevated=false;}
static void RevokeValid(){changing->_novaKeyCapture.valid=false;}
static void RevokeFocus(){changing->authorized=false;}
static void ResetOs(){foregroundPid=100;killCalls=setCalls=defaultCalls=0;lastTimer=0;lastInterval=0;nova::keyhook::published={};}
static void Wake(WeaselTSF& ime){windowOwner=&ime;WeaselTSF::_NovaLetterJumpWindowProc(replyWindow,nova::keyhookhost::kWakeMessage,1,0);}
int main(){
 for(int missing=0;missing<4;++missing){ResetOs();WeaselTSF ime;ime._novaElevatedReady=true;
  if(missing==0)ime._novaKeyCapture.valid=false;if(missing==1)ime._novaKeyCapture.hook=false;if(missing==2)ime._novaKeyCapture.elevated=false;if(missing==3)ime._novaLetterJumpWindow=nullptr;
  ime._RefreshLetterJumpElevatedHook();check(ime._novaElevatedHook.updates==0,"no update without all opt-ins and reply window");check(ime._novaElevatedHook.closes==1,"invalid capture closes helper client");check(!ime._novaElevatedReady,"invalid capture clears ready");check(killCalls==(missing==3?0u:1u)&&setCalls==0,"invalid capture kills existing timer only");
 }
 {ResetOs();WeaselTSF ime;ime._novaKeyCapture.modifier=8;ime._novaKeyCapture.scope=1;ime._novaKeyCapture.mask=5;ime._RefreshLetterJumpElevatedHook();
 check(ime._novaElevatedHook.lastArmed,"same foreground PID is armed");check(ime._novaElevatedHook.lastReply==replyWindow&&ime._novaElevatedHook.lastForeground==foregroundWindow,"snapshot windows preserved");check(ime._novaElevatedHook.lastModifier==2&&ime._novaElevatedHook.lastScope==1&&ime._novaElevatedHook.lastMask==5,"snapshot modifiers scope mask preserved");check(ime._novaElevatedReady,"successful ready helper published");check(setCalls==1&&lastTimer==nova::keyhookhost::kTimerId&&lastInterval==250,"heartbeat uses expected timer");
 foregroundPid=999;ime._RefreshLetterJumpElevatedHook();check(!ime._novaElevatedHook.lastArmed,"other foreground PID never armed");foregroundPid=100;ime.testArmed=false;ime._RefreshLetterJumpElevatedHook();check(!ime._novaElevatedHook.lastArmed,"inactive composition never armed");
 ime.testArmed=true;ime.authorized=false;ime._RefreshLetterJumpElevatedHook();check(!ime._novaElevatedHook.lastArmed,"strong context authorization denies arm");ime.authorized=true;ime._novaLetterJumpContext=nullptr;ime._RefreshLetterJumpElevatedHook();check(!ime._novaElevatedHook.lastArmed,"missing context denies arm");ime._novaLetterJumpContext=&ime.testContext;
 ime._novaElevatedHook.result=false;ime._RefreshLetterJumpElevatedHook();check(!ime._novaElevatedReady,"failed update cannot retain readiness");ime._novaElevatedHook.result=true;ime._novaElevatedHook.ready=false;ime._RefreshLetterJumpElevatedHook();check(!ime._novaElevatedReady,"not-ready helper cannot suppress normal hook");}
 {ResetOs();WeaselTSF ime;ime._novaKeyCapture.elevated=false;ime._RefreshLetterJumpKeyHook();check(nova::keyhook::published.enabled&&nova::keyhook::published.armed,"ordinary hook works independently of elevated opt-in");
 ime._novaKeyCapture.elevated=true;ime._RefreshLetterJumpKeyHook();check(!nova::keyhook::published.enabled&&ime._novaElevatedReady,"ready elevated helper disables ordinary hook");
 ime._novaElevatedHook.result=false;ime._RefreshLetterJumpKeyHook();check(nova::keyhook::published.enabled&&!ime._novaElevatedReady,"helper failure restores ordinary hook");
 ime._novaElevatedHook.result=true;ime._novaElevatedHook.ready=false;ime._RefreshLetterJumpKeyHook();check(nova::keyhook::published.enabled,"helper not ready retains ordinary hook");
 ime._novaKeyCapture.hook=false;ime._RefreshLetterJumpKeyHook();check(!nova::keyhook::published.enabled,"hook opt-out disables both capture paths");}
 {ResetOs();WeaselTSF ime;windowOwner=&ime;auto r=WeaselTSF::_NovaLetterJumpWindowProc(replyWindow,WM_TIMER,nova::keyhookhost::kTimerId,0);check(r==0&&ime._novaElevatedHook.updates==1,"timer refreshes real capture publication");
 WeaselTSF::_NovaLetterJumpWindowProc(replyWindow,WM_TIMER,nova::keyhookhost::kTimerId+1,0);check(defaultCalls==1&&ime._novaElevatedHook.updates==1,"unrelated timer delegated");windowOwner=nullptr;WeaselTSF::_NovaLetterJumpWindowProc(replyWindow,WM_TIMER,nova::keyhookhost::kTimerId,0);check(ime._novaElevatedHook.updates==1,"timer with no instance safe");WeaselTSF::_NovaLetterJumpWindowProc(replyWindow,nova::keyhookhost::kWakeMessage,1,0);}
 {WeaselTSF ime;ime._novaElevatedHook.accepted=false;ime._novaElevatedHook.nextLetter=0;ime._novaElevatedHook.edges.push_back({VK_LCONTROL,false,false});Wake(ime);check(ime.dispatches==0&&ime._novaElevatedHook.edgePops==0,"unvalidated wake cannot dispatch or consume edges");
 ime._novaElevatedHook.accepted=true;Wake(ime);check(ime.dispatches==1&&ime.lastKey=='A',"validated wake dispatches once");check(ime.dispatchEdges==1,"owned edge is applied before chord dispatch");}
 for(auto revoke:{&RevokeHook,&RevokeElevated,&RevokeValid,&RevokeFocus}){WeaselTSF ime;changing=&ime;ime._novaElevatedHook.nextLetter=0;ime._novaElevatedHook.duringHandle=revoke;Wake(ime);check(ime.dispatches==0,"wake rechecks current plugin authorization after helper validation");}
 {WeaselTSF ime;ime._novaElevatedHook.nextLetter=1;Wake(ime);check(!ime.dispatches,"stale letter outside latest candidate mask denied");ime._novaKeyCapture.scope=1;Wake(ime);check(ime.dispatches==1,"scope all admits absent letter after authorization");ime._novaElevatedHook.nextLetter=26;Wake(ime);check(ime.dispatches==1,"out-of-range helper letter rejected");ime._novaElevatedHook.nextLetter=0;ime._novaLetterJumpContext=nullptr;Wake(ime);check(ime.dispatches==1,"missing TSF context denies dispatch");}
 for(unsigned vk:{VK_CONTROL,VK_LCONTROL,VK_RCONTROL,VK_MENU,VK_LMENU,VK_RMENU}){WeaselTSF ime;ime._NovaElevatedOwnedEdge(vk,false,false);ime._NovaElevatedOwnedEdge(vk,true,true);check(ime._novaReinject.OwnsAnyEdge(),"opposite extended up cannot clear owned down");ime._NovaElevatedOwnedEdge(vk,true,false);check(!ime._novaReinject.OwnsAnyEdge(),"matching extended up clears owned down");ime._NovaElevatedOwnedEdge(vk,false,true);auto edges=ime._novaReinject.OwnedEdges();check(edges.size()==1&&edges[0].vk==vk&&edges[0].extended,"extended identity retained in reinjection");ime._novaKeyCapture.valid=false;ime._NovaElevatedOwnedEdge(vk,true,true);check(!ime._novaReinject.OwnsAnyEdge(),"release clears ownership even after plugin revoked");}
 {WeaselTSF ime;ime._NovaElevatedOwnedEdge(VK_LCONTROL,false,false);ime._NovaElevatedOwnedEdge(VK_RCONTROL,true,false);check(ime._novaReinject.OwnsAnyEdge(),"other modifier side cannot clear ownership");ime._NovaElevatedOwnedEdge(VK_LCONTROL,true,false);ime._NovaElevatedOwnedEdge('A',false,false);check(!ime._novaReinject.OwnsAnyEdge(),"non-modifier edge ignored");ime.testArmed=false;ime._NovaElevatedOwnedEdge(VK_LCONTROL,false,false);check(!ime._novaReinject.OwnsAnyEdge(),"unarmed edge ignored");}
 for(int off=0;off<3;++off){WeaselTSF ime;if(off==0)ime._novaKeyCapture.valid=false;if(off==1)ime._novaKeyCapture.hook=false;if(off==2)ime._novaKeyCapture.elevated=false;ime._NovaElevatedOwnedEdge(VK_LMENU,false,true);check(!ime._novaReinject.OwnsAnyEdge(),"edge opt-in rechecked");}
 {WeaselTSF ime;ime._novaElevatedHook.pendingEdges.push_back({VK_RMENU,false,true});asyncKeys[VK_RMENU]=static_cast<SHORT>(0x8000);ime._NovaNoteHookOwnedEdge();auto e=ime._novaReinject.OwnedEdges();check(ime._novaElevatedHook.syncs==1&&e.size()==1&&e[0].vk==VK_RMENU&&e[0].extended,"miss route synchronizes owned edge before asynchronous wake");ime._novaElevatedHook.pendingEdges.push_back({VK_RMENU,true,true});ime._NovaNoteHookOwnedEdge();check(!ime._novaReinject.OwnsAnyEdge(),"synchronized edge up clears exact ownership");}
 for(int lost=0;lost<7;++lost){ResetOs();WeaselTSF ime;ime._NovaElevatedOwnedEdge(VK_RMENU,false,true);ime._novaReinject.NoteOwnedEdge(2,VK_LCONTROL,false);check(ime._novaElevatedOwnedEdges[11],"elevated down marks only its own slot");
 if(lost==0)ime._novaKeyCapture.hook=false;if(lost==1)ime._novaKeyCapture.elevated=false;if(lost==2)ime._novaElevatedHook.ready=false;if(lost==3)ime._novaElevatedHook.result=false;if(lost==4)foregroundPid=999;if(lost==5)ime.authorized=false;if(lost==6)ime._novaKeyCapture.valid=false;
 ime._RefreshLetterJumpElevatedHook();auto edges=ime._novaReinject.OwnedEdges();check(!ime._novaElevatedOwnedEdges[11]&&edges.size()==1&&edges[0].vk==VK_LCONTROL,"lost readiness optout or focus clears elevated debt but preserves ordinary debt");ime._NovaElevatedOwnedEdge(VK_LCONTROL,true,false);check(ime._novaReinject.OwnsAnyEdge(),"unowned elevated up cannot clear ordinary edge");}
 {ResetOs();WeaselTSF ime;ime._NovaElevatedOwnedEdge(VK_RMENU,false,true);asyncKeys[VK_RMENU]=static_cast<SHORT>(0x8000);ime._NovaNoteHookOwnedEdge();check(ime._novaReinject.OwnsAnyEdge(),"physically held elevated modifier stays owned");asyncKeys[VK_RMENU]=0;ime._NovaNoteHookOwnedEdge();check(!ime._novaReinject.OwnsAnyEdge()&&!ime._novaElevatedOwnedEdges[11],"missing helper up is reclaimed from UI physical state");ime._novaReinject.NoteOwnedEdge(2,VK_LCONTROL,false);ime._NovaNoteHookOwnedEdge();check(ime._novaReinject.OwnsAnyEdge(),"physical-up cleanup never clears ordinary-hook edge");}
 {ResetOs();WeaselTSF ime;ime._novaKeyCapture.mask=0;ime._RefreshLetterJumpElevatedHook();check(!ime._novaElevatedHook.lastArmed,"matched mask zero never arms helper");ime._novaKeyCapture.scope=1;ime._RefreshLetterJumpElevatedHook();check(ime._novaElevatedHook.lastArmed,"scope all mask zero still arms helper");}
 windowOwner=nullptr;WeaselTSF::_NovaLetterJumpWindowProc(replyWindow,nova::keyhook::kJumpMessage,0,0);
 std::printf("PASS: %u elevated TSF assertions; extracted production methods executed\n",checks);return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--arch", default=os.environ.get("VSCMD_ARG_TGT_ARCH", "native"))
    args = parser.parse_args()
    source = SOURCE.read_text(encoding="utf-8-sig")
    names = ("_RefreshLetterJumpElevatedHook", "_RefreshLetterJumpKeyHook",
             "_NovaElevatedOwnedEdge", "_NovaLetterJumpWindowProc", "_NovaLetterJumpChord",
             "_NovaNoteHookOwnedEdge", "_NovaClearElevatedOwnedEdges")
    methods = "\n\n".join(extract(source, name) for name in names)
    code = HARNESS.replace("// @METHODS@", methods)
    if args.self_test:
        assert all("WeaselTSF::" + name in methods for name in names)
        assert "// @METHODS@" not in code
        print("PASS: seven production methods extracted; no compilation or runtime evidence")
        return
    compiler = shutil.which("cl")
    if not compiler:
        raise SystemExit("cl required; run from VS Developer Command Prompt")
    build = BUILD / args.arch
    build.mkdir(parents=True, exist_ok=True)
    cpp, exe, obj = (build / ("elevated_hook_tsf" + suffix) for suffix in (".cpp", ".exe", ".obj"))
    cpp.write_text(code, encoding="utf-8")
    env = os.environ.copy()
    env.pop("CL", None)
    env.pop("_CL_", None)
    subprocess.run([compiler, "/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", "/utf-8", "/UNDEBUG",
                    "/I" + str(ROOT / "include"), str(cpp), "/Fo" + str(obj), "/Fe" + str(exe)],
                   cwd=ROOT, env=env, check=True, timeout=120)
    subprocess.run([str(exe)], cwd=ROOT, env=env, check=True, timeout=30)
    print("PASS: " + args.arch + " elevated TSF source-extraction regression compiled and executed")


if __name__ == "__main__":
    main()
