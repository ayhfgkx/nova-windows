#!/bin/bash
# #67：编译真实的 TSF 松键回调。模拟宿主只记录刷新请求，不模拟任务栏绘制。
set -euo pipefail
src="$(dirname "$0")/../../WeaselTSF/KeyEventSink.cpp"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^static bool IsShiftKey(/,/^}/p; /^static bool IsModeKeyRelease(/,/^}/p
  /^STDMETHODIMP WeaselTSF::OnTestKeyUp(/,/^}/p
  /^STDMETHODIMP WeaselTSF::OnKeyUp(/,/^}/p' "$src" > "$tmp/key-up.inc"
cat > "$tmp/test.cpp" <<'CPP'
#include <cassert>
#include <cstdio>
#include <initializer_list>
using BOOL = bool;
using WPARAM = unsigned;
using LPARAM = long;
using ULONGLONG = unsigned long long;
using STDMETHODIMP = int;
struct ITfContext {};
constexpr BOOL TRUE = true, FALSE = false;
constexpr int S_OK = 0;
enum { VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL, VK_RCONTROL,
       VK_CAPITAL, VK_MENU, VK_C = 'C' };
ULONGLONG GetTickCount64() { return 100; }
struct WeaselTSF {
  struct { bool composing = false; } _status;
  bool _async_edit = false, _fTestKeyDownPending = false, _fTestKeyUpPending = false;
  WPARAM _testKeyUpWParam = 0;
  ULONGLONG _testKeyUpTick = 0;
  bool handled = false, routeOwned = false, routeChord = false;
  int updates = 0, sent = 0, routeCalls = 0;
  bool _IsComposing() { return false; }
  bool _RouteLetterJumpKey(ITfContext*, WPARAM, LPARAM, BOOL* eaten, bool) {
    ++routeCalls;
    *eaten = routeOwned && routeChord;
    return routeOwned && routeChord;  // Fork route owns a completed chord edge.
  }
  void _ProcessKeyEvent(WPARAM, LPARAM, BOOL* eaten) { ++sent; *eaten = handled; }
  void _UpdateComposition(ITfContext*, bool force) { assert(force); ++updates; }
  STDMETHODIMP OnTestKeyUp(ITfContext*, WPARAM, LPARAM, BOOL*);
  STDMETHODIMP OnKeyUp(ITfContext*, WPARAM, LPARAM, BOOL*);
};
#include "key-up.inc"
int main() {
  for (auto method : { &WeaselTSF::OnTestKeyUp, &WeaselTSF::OnKeyUp }) {
    for (int key : {VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_SHIFT, VK_LSHIFT,
                    VK_RSHIFT, VK_CAPITAL, VK_MENU, VK_C}) {
      WeaselTSF tsf;
      BOOL eaten = true;
      (tsf.*method)(nullptr, key, 0, &eaten);
      assert(!eaten && tsf.sent == 1 && tsf.routeCalls == 1);
      assert(tsf.updates == (key != VK_MENU && key != 'C'));
    }
  }
  WeaselTSF tsf;
  BOOL eaten = false;
  tsf.handled = true;
  tsf.OnTestKeyUp(nullptr, VK_LCONTROL, 0, &eaten);
  tsf.OnKeyUp(nullptr, VK_LCONTROL, 0, &eaten);
  assert(eaten && tsf.sent == 1 && tsf.updates == 1);
  tsf._async_edit = true;
  tsf.OnKeyUp(nullptr, VK_RCONTROL, 0, &eaten);
  assert(tsf.updates == 1);

  WeaselTSF forkTap;
  forkTap.routeOwned = true;
  forkTap.handled = true;
  forkTap.OnTestKeyUp(nullptr, VK_LCONTROL, 0, &eaten);
  forkTap.OnKeyUp(nullptr, VK_LCONTROL, 0, &eaten);
  assert(forkTap.sent == 1 && forkTap.updates == 1 && forkTap.routeCalls == 2);
  WeaselTSF forkChord;
  forkChord.routeOwned = true;
  forkChord.routeChord = true;
  forkChord.OnTestKeyUp(nullptr, VK_LCONTROL, 0, &eaten);
  forkChord.OnKeyUp(nullptr, VK_LCONTROL, 0, &eaten);
  assert(eaten && forkChord.sent == 0 && forkChord.updates == 0);
  std::puts("PASS Ctrl/Shift/Caps key-up refresh, fork tap/chord route, pending and async");
}
CPP
"${CXX:-clang++}" -std=c++17 -Wall -Wextra "$tmp/test.cpp" -o "$tmp/test"
"$tmp/test"
