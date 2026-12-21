#!/bin/bash
# 标点暂存 + 离开输入框（nova-windows#45）在 Windows 测试机上的实测，不用手动操作：
# 把 nova/tests/pending-focus*.ps1 和市场的「标点暂存」插件传到测试机，用 schtasks /IT 在已登录的
# 桌面会话里跑（ssh 会话看不到桌面，按键到不了窗口），取回结果 JSON 在这里判定。
# 测试机要有人登录且没锁屏；跑的时候别动它的键盘鼠标。会改的设置都先备份、结束时恢复。
#
#   nova/tests/test-pending-focus.sh                         测已经装好的版本
#   NOVA_TEST_INSTALL=1 NOVA_VERSION=1.0.6 nova/tests/test-pending-focus.sh
#                                                            先静默安装测试机上 output\archives 里的这个版本
#   NOVA_WIN_HOST=<IP>  NOVA_WIN_USER=<用户名>               同 package.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
PLUGIN="${NOVA_PLUGINS_DIR:-../nova-plugins}/plugins/pending-punctuation"
[ -f "$PLUGIN/manifest.yaml" ] || { echo "找不到标点暂存插件：$PLUGIN"; exit 1; }
WUSER="${NOVA_WIN_USER:-oliver}"
HOST=$(nova/find-win-host.sh "${NOVA_WIN_HOST:-192.168.1.240}" "$WUSER") || { echo "找不到 Windows 测试机"; exit 1; }
echo "Windows 测试机：$WUSER@$HOST"

SSHCFG=$(mktemp -t nova-ssh)
SSHCTL="/tmp/nova-ssh-ctl-$$"
OUT=$(mktemp -d -t nova-focus)
trap 'ssh -F "$SSHCFG" -O exit novawin >/dev/null 2>&1 || true; rm -f "$SSHCFG" "$SSHCTL"' EXIT
printf 'Host novawin\n  HostName %s\n  User "%s"\n  BatchMode yes\n  ControlMaster auto\n  ControlPath %s\n  ControlPersist 60\n' "$HOST" "$WUSER" "$SSHCTL" >"$SSHCFG"
if [ -f ~/.ssh/config ]; then printf 'Include ~/.ssh/config\n' >>"$SSHCFG"; fi
W=novawin
# chcp 65001：测试机的命令行默认 GBK，输出换成 UTF-8，不乱码。
wssh() { ssh -F "$SSHCFG" "$W" "chcp 65001 >nul & $1" 2>&1 | grep -v '^\*\*' || true; }
R='C:\nova\focus-test'
# 结果文件名带上这次运行的编号：以前超时没收尾的 PowerShell 可能还在跑，晚些写出同名文件会被当成这次的。
RUN=$(date +%s)
RF='C:/nova/focus-test'

echo "== 上传测试脚本和插件"
# 以前的版本留下的 install.log 可能还被输入法服务占着，整个目录删不掉；删不掉的文件不影响，
# 但旧的结果和完成标记一定要删掉，不然会被当成这次的。
wssh "if exist $R rmdir /s /q $R" | grep -v install.log || true
wssh "if not exist $R mkdir $R"
wssh "del /q $R\\*.done $R\\*.json $R\\*.cmd 2>nul"
# PowerShell 的输出和报错存进 run.log；脚本起不来（语法错等）也写 .done，不用干等超时。
printf '@powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File %s\\pending-focus.ps1 -Dir %s -Out %s\\result-'"$RUN"'.json > %s\\run-'"$RUN"'.log 2>&1\r\n@if not exist %s\\result-'"$RUN"'.json.done echo crashed> %s\\result-'"$RUN"'.json.crashed\r\n' "$R" "$R" "$R" "$R" "$R" "$R" >"$OUT/run.cmd"
scp -O -q -F "$SSHCFG" nova/tests/pending-focus.ps1 nova/tests/pending-focus-host.ps1 "$OUT/run.cmd" "$W:$RF/"
scp -O -q -r -F "$SSHCFG" "$PLUGIN" "$W:$RF/pending-punctuation"

# 先在测试机上解析两个 .ps1：语法错在这里就报出来，不用等计划任务超时。
cat >"$OUT/check.ps1" <<'PS'
$bad = 0
foreach ($f in $args) {
  $e = $null
  [void][System.Management.Automation.Language.Parser]::ParseFile($f, [ref]$null, [ref]$e)
  foreach ($x in $e) { "{0}:{1}: {2}" -f $f, $x.Extent.StartLineNumber, $x.Message; $bad++ }
}
if ($bad) { 'PARSE_FAILED' } else { 'PARSE_OK' }
PS
scp -O -q -F "$SSHCFG" "$OUT/check.ps1" "$W:$RF/"
parse=$(wssh "powershell -NoProfile -ExecutionPolicy Bypass -File $R\\check.ps1 $R\\pending-focus.ps1 $R\\pending-focus-host.ps1")
echo "$parse"
echo "$parse" | grep -q PARSE_OK || { echo "PowerShell 脚本有语法错误"; exit 1; }

# 在桌面会话里跑一个计划任务，等它写出 <结果>.done。$1 任务名，$2 .cmd，$3 结果文件，$4 额外的 schtasks 参数，
# $5 最多等几分钟（默认 5；静默安装要 10 分钟左右）。
run_task() {
  wssh "schtasks /create /tn $1 /tr $R\\$2 /sc once /st 23:59 /it $4 /f" | grep -v '^$' || true
  wssh "schtasks /run /tn $1" | grep -v '^$' || true
  local minutes="${5:-5}"
  for i in $(seq 1 $((minutes * 30))); do
    # 等结果 JSON 和完成标记都在（PowerShell 先写 JSON 再写 .done）。.cmd 里的兜底标记叫 .crashed，
    # 提权任务里命令行有时不等 PowerShell 结束就往下走，不能拿它当结束。
    if wssh "if exist $R\\$3 if exist $R\\$3.done echo DONE" | grep -q DONE; then break; fi
    sleep 2
  done
  if ! wssh "if exist $R\\$3 if exist $R\\$3.done echo DONE" | grep -q DONE; then
    echo "任务 $1 没跑完（$minutes 分钟）。"
    echo "-- 任务状态"; wssh "schtasks /query /tn $1 /v /fo list" | grep -iE "状态|Status|上次结果|Last Result|登录模式|Logon Mode" || true
    echo "-- 登录会话（要有人登录且没锁屏）"; wssh "query user"
    echo "-- 还在跑的安装程序和 PowerShell"; wssh "tasklist /v /fi \"imagename eq powershell.exe\"" ; wssh "tasklist | findstr /i installer"
    echo "-- 测试目录"; wssh "dir /b $R"
    echo "-- 日志"; wssh "if exist $R\\*-$RUN.log type $R\\*-$RUN.log"
    wssh "schtasks /delete /tn $1 /f" >/dev/null
    exit 1
  fi
  wssh "schtasks /delete /tn $1 /f" >/dev/null
}

if [ "${NOVA_TEST_INSTALL:-}" = "1" ]; then
  VERSION="${NOVA_VERSION:?NOVA_TEST_INSTALL=1 时要给 NOVA_VERSION}"
  INST="C:\\nova\\nova-windows\\output\\archives\\Nova-$VERSION-installer.exe"
  echo "== 静默安装 $INST（提权任务）"
  # 输出写进带运行编号的日志：安装程序重启的输入法服务会继承这个文件的句柄一直占着，
  # 每次用新文件名就不会打不开。
  printf '@powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File %s\\pending-focus.ps1 -InstallOnly -Installer %s -Dir %s -Out %s\\install-'"$RUN"'.json > %s\\install-'"$RUN"'.log 2>&1\r\n@if not exist %s\\install-'"$RUN"'.json.done echo crashed> %s\\install-'"$RUN"'.json.crashed\r\n' "$R" "$INST" "$R" "$R" "$R" "$R" "$R" >"$OUT/install.cmd"
  scp -O -q -F "$SSHCFG" "$OUT/install.cmd" "$W:$RF/"
  run_task NovaFocusInstall install.cmd "install-$RUN.json" "/rl HIGHEST" 15
  if ! scp -O -q -F "$SSHCFG" "$W:$RF/install-$RUN.json" "$OUT/install.json" 2>/dev/null; then
    echo "安装脚本没写出结果（PowerShell 没能启动或中途退出）"
    echo "-- PowerShell 输出"; wssh "type $R\\install-$RUN.log"
    echo "-- 测试目录"; wssh "dir /b $R"
    echo "-- 还在跑的安装程序和 PowerShell"; wssh "tasklist | findstr /i \"installer powershell\""
    echo "-- 测试机上装着的版本"; wssh "dir /b \"%ProgramFiles%\\Nova\""
    exit 1
  fi
  python3 -c 'import json,sys; r=json.load(open(sys.argv[1],encoding="utf-8-sig")); print("\n".join(r["log"])); sys.exit(1 if r["error"] else 0)' "$OUT/install.json" || { echo "安装失败"; exit 1; }
  echo "-- 测试机上装着的版本"; wssh "dir /b \"%ProgramFiles%\\Nova\""
fi

# 安装程序还在跑（以前超时没收尾的那次也算）时先等它退出，免得在安装途中测试。
for i in $(seq 1 90); do
  wssh "tasklist" | grep -qi "installer" || break
  [ "$i" = 1 ] && echo "== 测试机上还有安装程序在跑，等它退出（最多 15 分钟）"
  sleep 10
done
wssh "tasklist" | grep -qi "installer" && { echo "安装程序 15 分钟还没退出"; wssh "tasklist | findstr /i installer"; exit 1; }
echo "-- 测试机上装着的版本"; wssh "dir /b \"%ProgramFiles%\\Nova\""
echo "== 在桌面会话里实测（约 1 分钟，别动测试机）"
run_task NovaFocusTest run.cmd "result-$RUN.json" ""
if ! scp -O -q -F "$SSHCFG" "$W:$RF/result-$RUN.json" "$OUT/result.json" 2>/dev/null; then
  echo "测试脚本没写出结果，PowerShell 输出："
  wssh "type $R\\run-$RUN.log"
  exit 1
fi
# 安装程序重启的输入法服务会继承 install.log 的句柄，这个文件删不掉，不影响下次跑。
wssh "rmdir /s /q $R" | grep -v install.log || true
cp "$OUT/result.json" /tmp/nova-focus-result.json
echo "结果 JSON：/tmp/nova-focus-result.json"

python3 - "$OUT/result.json" <<'PY'
import json, sys
r = json.load(open(sys.argv[1], encoding="utf-8-sig"))
C = r.get("cases") or {}
fails = 0
def check(name, ok, got):
    global fails
    print(("PASS" if ok else "FAIL") + f" [{name}]: {got!r}")
    if not ok:
        fails += 1
def get(case, key):
    v = C.get(case) or {}
    if "error" in v:
        return "ERROR: " + v["error"]
    return v.get(key)
def one_more(base, s):
    # 回来再打 ma 空格：只多一个字，前面不该再冒出暂存的前文。
    return isinstance(s, str) and s.startswith(base) and len(s) == len(base) + 1

P = "你好，"
for tag in ("pend_inline_off", "pend_inline_on"):
    check(f"{tag}/输入法可用（nihao 空格）", get(f"{tag}/baseline", "box1") == "你好", get(f"{tag}/baseline", "box1"))
    if tag == "pend_inline_off":
        check(f"{tag}/标点暂存已开（逗号后还没上屏）", get(f"{tag}/sanity", "mid") == "", get(f"{tag}/sanity", "mid"))
    check(f"{tag}/空格上屏暂存", get(f"{tag}/sanity", "end") == P, get(f"{tag}/sanity", "end"))
    check(f"{tag}/Alt+Tab 后暂存已上屏", get(f"{tag}/alt_tab", "after") == P, get(f"{tag}/alt_tab", "after"))
    check(f"{tag}/切回后不残留暂存", one_more(P, get(f"{tag}/alt_tab", "again")), get(f"{tag}/alt_tab", "again"))
    check(f"{tag}/暂存+当前拼音 Alt+Tab 后一起上屏", get(f"{tag}/alt_tab_clause", "after") == P + "shijie", get(f"{tag}/alt_tab_clause", "after"))
    check(f"{tag}/切回后不残留（暂存+拼音）", one_more(P + "shijie", get(f"{tag}/alt_tab_clause", "again")), get(f"{tag}/alt_tab_clause", "again"))
    check(f"{tag}/换输入框后原框有暂存", get(f"{tag}/box_switch", "box1") == P, get(f"{tag}/box_switch", "box1"))
    check(f"{tag}/新输入框是空的", get(f"{tag}/box_switch", "box2") == "", get(f"{tag}/box_switch", "box2"))
    check(f"{tag}/新输入框不带旧暂存", one_more("", get(f"{tag}/box_switch", "box2_again")), get(f"{tag}/box_switch", "box2_again"))
check("plain/输入法可用", get("plain/baseline", "box1") == "你好", get("plain/baseline", "box1"))
check("plain/不开暂存时 Alt+Tab 照旧清掉编码", get("plain/alt_tab_abort", "box1") == "", get("plain/alt_tab_abort", "box1"))
check("plain/左 Shift 上屏打的字母", get("plain/left_shift", "box1") == "nihao", get("plain/left_shift", "box1"))

print("hosts:", r.get("hosts"))
if r.get("error"):
    print("ERROR:", r["error"]); fails += 1
if fails:
    print("--- log"); print("\n".join(r.get("log") or []))
    print(f"FAILED {fails}"); sys.exit(1)
print("ALL pending-focus checks PASSED")
PY
