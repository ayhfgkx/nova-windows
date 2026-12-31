// test-tsf-position.sh 用模拟宿主运行真实定位方法，检查发给面板的坐标。
// 不创建窗口、不发 IPC、不注入按键；不能代替 Windows 实装。
#include <cstdio>
#include <cstdlib>
#include <string>

using HRESULT = int;
using HWND = void*;
using HMONITOR = void*;
using LPVOID = void*;
using TfEditCookie = int;
using LONG = int;
using BOOL = int;
using ULONG = unsigned;
using DWORD = unsigned;
constexpr int S_OK = 0, S_FALSE = 1, E_FAIL = -1, TS_E_NOLAYOUT = -2, TF_E_DISCONNECTED = -3,
              E_ACCESSDENIED = -4, TF_E_NOLOCK = -5, TF_E_NOSELECTION = -6, E_NOINTERFACE = -10;
constexpr int TF_DEFAULT_SELECTION = 0, TF_ANCHOR_START = 0, GA_ROOT = 0, TRUE = 1, FALSE = 0;
[[maybe_unused]] constexpr int MONITOR_DEFAULTTONULL = 0;
[[maybe_unused]] constexpr int IID_ITfInsertAtSelection = 0;
#define STDMETHODIMP HRESULT
struct RECT {
  LONG left, top, right, bottom;
};
struct POINT {
  LONG x, y;
};
using LPPOINT = POINT*;
struct GUITHREADINFO {
  DWORD cbSize;
  HWND hwndCaret;
  RECT rcCaret;
};
struct MONITORINFO {
  DWORD cbSize;
  RECT rcWork, rcMonitor;
};
constexpr HWND HWND_DESKTOP = nullptr;
static int app, other;
static HWND foreground = &app;
static bool guiCaret = false;
DWORD GetCurrentThreadId() { return 1; }
DWORD GetCurrentProcessId() { return 2; }
DWORD GetWindowThreadProcessId(HWND h, DWORD* pid) {
  if (pid)
    *pid = (h == &app ? 2 : 3);
  return h == &app ? 1 : 4;
}
HWND GetForegroundWindow() { return foreground; }
HWND GetFocus() { return foreground == &app ? &app : nullptr; }
HWND GetAncestor(HWND h, int) { return h; }
bool GetWindowRect(HWND h, RECT* r) {
  *r = {100, 50, 1200, 890};
  return h;
}
HMONITOR MonitorFromPoint(POINT, int) { return &app; }
bool GetMonitorInfoW(HMONITOR, MONITORINFO* i) {
  i->rcMonitor = {0, 0, 1920, 1080};
  i->rcWork = {0, 0, 1920, 1040};
  return true;
}
bool GetGUIThreadInfo(DWORD, GUITHREADINFO* i) {
  if (!guiCaret)
    return false;
  i->hwndCaret = &app;
  i->rcCaret = {445, 236, 446, 256};
  return true;
}
bool GetCaretPos(POINT*) { return false; }
bool ClientToScreen(HWND, POINT*) { return true; }
bool GetCursorPos(POINT* p) {
  *p = {589, 356};
  return true;
}
int MapWindowPoints(HWND, HWND, LPPOINT, int) { return 0; }
namespace nova_diag {
template <class... A>
std::string Format(A...) {
  return "";
}
template <class... A>
void LogIfChanged(A...) {}
}  // namespace nova_diag
template <class T>
struct com_ptr {
  T* p = nullptr;
  com_ptr(T* x = nullptr) : p(x) {}
  T* operator->() const { return p; }
  T** operator&() { return &p; }
  operator T*() const { return p; }
  void Attach(T* x) { p = x; }
  void Release() { p = nullptr; }
};
struct ITfRange {
  RECT rect;
  HRESULT Collapse(TfEditCookie, int) { return S_OK; }
};
struct ITfInsertAtSelection {};
struct TF_SELECTION {
  ITfRange* range;
};
struct ITfContextView {
  HRESULT extent = S_OK, fullExtent = S_OK;
  int calls = 0;
  HRESULT GetWnd(HWND* h) {
    *h = &app;
    return S_OK;
  }
  HRESULT GetTextExt(TfEditCookie, ITfRange* r, RECT* rc, BOOL*) {
    HRESULT hr = calls++ ? fullExtent : extent;
    if (hr == S_OK)
      *rc = r->rect;
    return hr;
  }
};
struct ITfComposition {
  ITfRange range{{480, 180, 481, 210}};
  HRESULT GetRange(ITfRange** r) {
    *r = &range;
    return S_OK;
  }
};
struct ITfContext {
  ITfContextView* view = nullptr;
  HRESULT active = S_OK, selected = S_OK, insert = S_OK;
  ITfRange selection{{602, 350, 603, 370}};
  ITfInsertAtSelection inserter;
  HRESULT QueryInterface(int, LPVOID* out) {
    if (insert == S_OK)
      *out = &inserter;
    return insert;
  }
  HRESULT GetActiveView(ITfContextView** out) {
    if (active == S_OK)
      *out = view;
    return active;
  }
  HRESULT GetSelection(TfEditCookie, int, int, TF_SELECTION* s, ULONG* n) {
    if (selected == S_OK) {
      s->range = &selection;
      *n = 1;
    }
    return selected;
  }
};
struct Candidates {
  bool uiLess = false, enhanced_position = false;
  bool IsUILess() const { return uiLess; }
  Candidates& style() { return *this; }
};
struct WeaselTSF {
  bool _oopUI = true, _inputRcSet = false;
  RECT _inputRc{}, position{};
  struct {
    bool composing = true;
  } _status;
  int sent = 0, retries = 0;
  com_ptr<ITfComposition> _pComposition;
  Candidates candidates;
  Candidates* _cand = &candidates;
  void _FlushPendingUI() {}
  void _SetCompositionPosition(const RECT& rc) {
    position = rc;
    ++sent;
  }
  bool _UpdateCompositionWindow(ITfContext*) {
    ++retries;
    return true;
  }
  bool _IsCurrentComposition(ITfComposition* c) { return c && _pComposition == c; }
  bool _QueryCompositionPositionSync(TfEditCookie,
                                     ITfContext*,
                                     ITfContextView*,
                                     ITfComposition*,
                                     bool,
                                     bool* = nullptr);
  BOOL _UpdateCompositionWindowSync(TfEditCookie, ITfContext*);
};
struct CGetTextExtentEditSession {
  WeaselTSF* _pTextService;
  ITfContext* _pContext;
  ITfContextView* _pContextView;
  ITfComposition* _pComposition;
  bool _enhancedPosition = false;
  HRESULT DoEditSession(TfEditCookie);
};
#include "position.inc"

// GetFocus 在没有焦点文档时可返回 S_FALSE 和空指针。
struct ITfDocumentMgr {
  ITfContext* context;
  HRESULT GetTop(ITfContext** out) {
    *out = context;
    return S_OK;
  }
};
struct ITfThreadMgr {
  ITfDocumentMgr* doc;
  HRESULT GetFocus(ITfDocumentMgr** out) {
    *out = doc;
    return doc ? S_OK : S_FALSE;
  }
};
struct CCandidateList {
  ITfThreadMgr* mgr;
  CCandidateList* _tsf = this;
  com_ptr<ITfContext> _pContextDocument = nullptr;
  ITfThreadMgr* _GetThreadMgr() { return mgr; }
  HWND _GetActiveWnd();
};
#include "active.inc"

struct Scenario {
  ITfContextView view;
  ITfContext ctx;
  ITfComposition comp;
  ITfDocumentMgr doc{&ctx};
  ITfThreadMgr mgr{&doc};
  CCandidateList list{&mgr};
  WeaselTSF ts;
  Scenario() {
    ctx.view = &view;
    ts._pComposition = &comp;
    foreground = &app;
    guiCaret = false;
  }
  void sync() { ts._UpdateCompositionWindowSync(1, &ctx); }
  void async(ITfComposition* c) {
    CGetTextExtentEditSession edit{&ts, &ctx, &view, c};
    edit.DoEditSession(1);
  }
  bool at(int x, int y) const {
    return ts.sent == 1 && ts.position.left == x && ts.position.top == y;
  }
};
int main() {
  int fails = 0, total = 0;
  auto run = [&](const char* name, auto test) {
    Scenario s;
    bool ok = test(s);
    ++total;
    if (!ok)
      ++fails;
    std::printf("%s %s (sent=%d, pos=%d,%d, retries=%d)\n", ok ? "PASS" : "FAIL", name, s.ts.sent,
                s.ts.position.left, s.ts.position.top, s.ts.retries);
  };
  run("normal composition", [](auto& s) {
    s.sync();
    return s.at(480, 180);
  });
  run("normal selection", [](auto& s) {
    s.ts._pComposition = nullptr;
    s.sync();
    return s.at(602, 350);
  });
  run("GetActiveView failed", [](auto& s) {
    s.ctx.active = E_FAIL;
    s.sync();
    return s.at(124, 810);
  });
  run("GetActiveView null", [](auto& s) {
    s.ctx.view = nullptr;
    s.sync();
    return s.at(124, 810);
  });
  run("caret corrected after view recovers", [](auto& s) {
    s.ctx.view = nullptr;
    guiCaret = true;
    s.sync();
    if (!s.at(445, 236) || s.ts._inputRcSet)
      return false;
    s.ctx.view = &s.view;
    s.sync();
    return s.ts.sent == 2 && s.ts.position.left == 480 && s.ts.position.top == 180 &&
           s.ts._inputRcSet;
  });
  run("no selection: composition is valid", [](auto& s) {
    s.ctx.selected = TF_E_NOSELECTION;
    s.sync();
    return s.at(480, 180);
  });
  run("caret corrected after selection recovers", [](auto& s) {
    s.ctx.selected = TF_E_NOSELECTION;
    s.view.extent = s.view.fullExtent = E_FAIL;
    guiCaret = true;
    s.sync();
    if (!s.at(445, 236) || s.ts._inputRcSet)
      return false;
    s.ctx.selected = s.view.extent = s.view.fullExtent = S_OK;
    s.sync();
    return s.ts.sent == 2 && s.ts.position.left == 480 && s.ts.position.top == 180 &&
           s.ts._inputRcSet;
  });
  run("no selection: no composition range", [](auto& s) {
    s.ts._pComposition = nullptr;
    s.ctx.selected = TF_E_NOSELECTION;
    s.sync();
    return s.at(124, 810);
  });
  run("no ITfInsertAtSelection", [](auto& s) {
    s.ctx.insert = E_NOINTERFACE;
    s.sync();
    return s.at(480, 180);
  });
  run("no ITfInsertAtSelection: selection only", [](auto& s) {
    s.ctx.insert = E_NOINTERFACE;
    s.ts._pComposition = nullptr;
    s.sync();
    return s.at(602, 350);
  });
  run("Win32 caret", [](auto& s) {
    s.view.extent = s.view.fullExtent = E_FAIL;
    guiCaret = true;
    s.sync();
    return s.at(445, 236);
  });
  run("layout pending", [](auto& s) {
    s.view.extent = s.view.fullExtent = TS_E_NOLAYOUT;
    s.sync();
    return s.at(124, 810) && !s.ts._inputRcSet && s.ts.retries == 1;
  });
  run("disconnected view", [](auto& s) {
    s.ctx.active = TF_E_DISCONNECTED;
    s.sync();
    return s.ts.sent == 0;
  });
  run("disconnected selection", [](auto& s) {
    s.ts._pComposition = nullptr;
    s.ctx.selected = TF_E_DISCONNECTED;
    s.sync();
    return s.ts.sent == 0;
  });
  run("extent read lock lost", [](auto& s) {
    s.view.extent = TF_E_NOLOCK;
    s.sync();
    return s.ts.sent == 0;
  });
  run("full extent access denied", [](auto& s) {
    s.view.extent = E_FAIL;
    s.view.fullExtent = E_ACCESSDENIED;
    s.sync();
    return s.ts.sent == 0;
  });
  run("no read lock", [](auto& s) {
    s.ctx.selected = TF_E_NOLOCK;
    s.sync();
    return s.ts.sent == 0;
  });
  run("selection access denied", [](auto& s) {
    s.ctx.selected = E_ACCESSDENIED;
    s.sync();
    return s.ts.sent == 0;
  });
  run("other process, no selection", [](auto& s) {
    foreground = &other;
    s.ctx.selected = TF_E_NOSELECTION;
    s.sync();
    return s.ts.sent == 0;
  });
  run("other process, no view", [](auto& s) {
    foreground = &other;
    s.ctx.active = E_FAIL;
    s.sync();
    return s.ts.sent == 0;
  });
  run("UI-less sync notification", [](auto& s) {
    s.ts.candidates.uiLess = true;
    s.sync();
    return s.ts.sent == 0;
  });
  run("UI-less async notification", [](auto& s) {
    s.ts.candidates.uiLess = true;
    s.async(&s.comp);
    return s.ts.sent == 0;
  });
  run("old async notification", [](auto& s) {
    ITfComposition old;
    s.async(&old);
    return s.ts.sent == 0;
  });
  run("cancelled before async cleanup", [](auto& s) {
    s.ts._status.composing = false;
    s.async(&s.comp);
    return s.ts.sent == 0;
  });
  run("current async notification", [](auto& s) {
    s.async(&s.comp);
    return s.at(480, 180);
  });
  run("no focused document", [](auto& s) {
    s.mgr.doc = nullptr;
    return s.list._GetActiveWnd() == &app && !s.list._pContextDocument;
  });
  run("no top context", [](auto& s) {
    s.doc.context = nullptr;
    return s.list._GetActiveWnd() == &app && !s.list._pContextDocument;
  });
  run("focused context without view", [](auto& s) {
    s.ctx.view = nullptr;
    return s.list._GetActiveWnd() == &app && s.list._pContextDocument == &s.ctx;
  });
  std::printf("%d passed, %d failed\n", total - fails, fails);
  return fails ? 1 : 0;
}
