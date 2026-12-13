"""Run production setting handlers with mocked UAC/storage; never launches a helper."""
from pathlib import Path
import os
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/elevated-hook-ui-test"

PRELUDE = r'''#include <map>
#include <string>
#include <vector>
#include <cassert>
#include <cstdio>
using Values = std::map<std::string,std::string>;
struct Spec { std::string key; };
struct SettingCtrl { Spec spec; int control; };
struct State { int hwnd=1; std::vector<SettingCtrl> setting_ctrls={{{"hook"},0},{{"elevated"},1}}; } state;
State* g=&state;
Values persisted;
bool save_ok=true, erase_on_failure=false, launch_ok=true, stop_ok=true, status_error=false;
int launches=0,stops=0,saves=0,bumps=0,notifies=0;
int checked[2]={0,0};
std::wstring status;
constexpr int BST_CHECKED=1,BST_UNCHECKED=0;
void Button_SetCheck(int c,int v){checked[c]=v;}
int WeaselUserDataPath(){return 1;}
void set_status(const std::wstring& s,bool e){status=s;status_error=e;}
void notify_server(){++notifies;}
namespace np {
Values load_plugin_settings(int,const std::string&){return persisted;}
bool save_plugin_settings(int,const std::string&,const Values& v){++saves;if(!save_ok){if(erase_on_failure)persisted.clear();return false;}persisted=v;return true;}
}
namespace nova {
void bump_plugins_gen(){++bumps;}
namespace keyhookhost {
bool LaunchElevatedHost(int){++launches;return launch_ok;}
bool StopElevatedHost(int){++stops;return stop_ok;}
}}
'''
TESTS = r'''
void reset(){persisted.clear();save_ok=launch_ok=stop_ok=true;erase_on_failure=status_error=false;launches=stops=saves=bumps=notifies=0;checked[0]=checked[1]=0;status.clear();}
void hook(bool on){checked[0]=on;save_letter_cursor_checkbox(g->setting_ctrls[0],on);}
void elevated(bool on){checked[1]=on;save_letter_cursor_checkbox(g->setting_ctrls[1],on);}
int main(){
 reset();elevated(true);assert(!launches&&!stops&&!saves&&!checked[1]&&status_error);
 reset();persisted["hook"]="true";launch_ok=false;elevated(true);assert(launches==1&&stops==1&&persisted["elevated"]=="false"&&!checked[1]&&status_error);
 reset();persisted["hook"]="true";elevated(true);assert(launches==1&&!stops&&persisted["elevated"]=="true"&&checked[1]&&!status_error&&bumps==1&&notifies==1);
 reset();persisted["hook"]="true";save_ok=false;elevated(true);assert(launches==1&&stops==1&&!checked[1]&&status_error&&!bumps&&!notifies);
 reset();persisted={{"hook","true"},{"elevated","true"}};save_ok=false;elevated(true);assert(stops==1&&checked[1]&&status_error&&!bumps);
 reset();persisted={{"hook","true"},{"elevated","true"}};save_ok=false;erase_on_failure=true;elevated(true);assert(stops==1&&!checked[1]&&persisted.empty());
 reset();persisted={{"hook","true"},{"elevated","true"}};launch_ok=false;save_ok=false;elevated(true);assert(stops==1&&checked[1]&&status_error);
 reset();persisted={{"hook","true"},{"elevated","true"}};hook(false);assert(!launches&&stops==1&&persisted["hook"]=="false"&&persisted["elevated"]=="false"&&!checked[1]);
 reset();persisted={{"hook","true"},{"elevated","true"}};stop_ok=false;elevated(false);assert(stops==1&&persisted["elevated"]=="false"&&status_error);
 reset();persisted={{"hook","true"},{"elevated","true"}};save_ok=false;hook(false);assert(stops==1&&checked[0]&&checked[1]&&status_error&&!bumps&&!notifies);
 reset();hook(true);assert(!launches&&!stops&&persisted["hook"]=="true");
 reset();persisted["elevated"]="true";assert(save_single_setting("another-plugin","hook","false",true));assert(persisted["elevated"]=="true"&&!launches&&!stops);
 reset();save_ok=false;assert(!save_single_setting("another-plugin","x","true",true));assert(status_error&&!bumps&&!notifies);
 std::puts("PASS: 13 production UI consent/storage scenarios; no helper/UAC");
}
'''

def main():
    source = (ROOT / "NovaPlugins/NovaPluginsAppWindow.cpp").read_text(encoding="utf-8-sig")
    start = source.index("bool save_single_setting(")
    end = source.index("void rebuild_setting_ctrls(", start)
    handlers = source[start:end]
    disable = source[source.index("void toggle_selected_installed()"):source.index("void uninstall_selected()")]
    assert 'p.id != "keymap-letter-cursor"' in disable and "StopElevatedHost" in disable
    compiler = shutil.which("cl")
    if not compiler:
        raise SystemExit("cl required; run from a VS Developer Command Prompt")
    BUILD.mkdir(parents=True, exist_ok=True)
    cpp, obj, exe = (BUILD / "ui_test.cpp", BUILD / "ui_test.obj", BUILD / "ui_test.exe")
    cpp.write_text(PRELUDE + handlers + TESTS, encoding="utf-8")
    env = os.environ.copy()
    env.pop("CL", None)
    env.pop("_CL_", None)
    subprocess.run([compiler,"/nologo","/std:c++17","/EHsc","/W4","/WX","/utf-8","/UNDEBUG",str(cpp),"/Fo"+str(obj),"/Fe"+str(exe)],cwd=ROOT,env=env,check=True,timeout=180)
    return subprocess.run([str(exe)],cwd=ROOT,env=env,check=False,timeout=30).returncode

if __name__ == "__main__":
    raise SystemExit(main())
