// Nova 字母定位诊断 trace 的独立测试。
//
// 覆盖三件事：
//   1. 开关缺失/为 0：不产生任何文件写入，也没有 stdout 噪声。
//   2. 开关为 1：产生预期的事件种类（decision= / dispatch= / pfEaten / ...）。
//   3. 隐私：喂入特征字母 Q、J、X 之后，trace 文件里不出现这些字母（大小写都不行），
//      而且每个字段名和字段值都在白名单里 —— 结构上就装不下字母、扫描码或输入内容。
//
// 开关用注入的读取函数（不读写本机注册表），日志目录用 TEMP 指向测试自己的目录。
// 生产路由方法由 nova/tests/run_letter_jump_trace_test.py 从
// WeaselTSF/KeyEventSink.cpp 原样抽出来注入（下方 PRODUCTION_METHODS 占位符），
// 所以被测的是真实代码路径上的 trace 钩子。
#include <windows.h>
#include <msctf.h>
#include <io.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <NovaLetterJumpTSF.h>
#include <NovaKeyCapture.h>
#include <functional>
#include <NovaLetterJumpTrace.h>
#include <NovaLetterJumpReinject.h>

// ---------------------------------------------------------------------------
// 假边界（COM / 键盘 / 引擎）
// ---------------------------------------------------------------------------
#define ITfContext FakeITfContext
#define ITfDocumentMgr FakeITfDocumentMgr
#define ITfKeystrokeMgr FakeITfKeystrokeMgr
#define ITfThreadMgr FakeITfThreadMgr

template <class T> struct com_ptr {
  T* p = nullptr;
  com_ptr() = default;
  com_ptr(T* v) : p(v) {}
  com_ptr& operator=(T* v) { p = v; return *this; }
  T* operator->() const { return p; }
  operator T*() const { return p; }
  bool operator==(std::nullptr_t) const { return p == nullptr; }
  bool operator!=(std::nullptr_t) const { return p != nullptr; }
};

struct ITfContext {
  unsigned editRequests = 0;
  HRESULT RequestEditSession(TfClientId, void*, DWORD, HRESULT* result) {
    ++editRequests;
    *result = S_OK;
    return S_OK;
  }
};

struct ITfDocumentMgr {
  ITfContext* top = nullptr;
  HRESULT topHr = S_OK;
  HRESULT GetTop(com_ptr<ITfContext>* out) {
    if (FAILED(topHr)) return topHr;
    *out = top;
    return topHr;
  }
};

struct ITfKeystrokeMgr {
  bool present[3][26]{};
  unsigned preserveCalls = 0, unpreserveCalls = 0;
  static int group(REFGUID g) { return static_cast<int>(g.Data4[6]); }
  static int letter(REFGUID g) { return static_cast<int>(g.Data4[7]); }
  HRESULT PreserveKey(TfClientId, REFGUID g, const TF_PRESERVEDKEY*,
                      const WCHAR*, ULONG) {
    ++preserveCalls;
    const int x = group(g), y = letter(g);
    if (x < 0 || x > 2 || y < 0 || y > 25) return E_INVALIDARG;
    present[x][y] = true;
    return S_OK;
  }
  HRESULT UnpreserveKey(REFGUID g, const TF_PRESERVEDKEY*) {
    ++unpreserveCalls;
    const int x = group(g), y = letter(g);
    if (x < 0 || x > 2 || y < 0 || y > 25) return E_INVALIDARG;
    present[x][y] = false;
    return S_OK;
  }
};

struct ITfThreadMgr {
  ITfKeystrokeMgr* keys = nullptr;
  ITfDocumentMgr* focus = nullptr;
  HRESULT QueryInterface(com_ptr<ITfKeystrokeMgr>* out) {
    *out = keys;
    return keys ? S_OK : E_NOINTERFACE;
  }
  HRESULT GetFocus(com_ptr<ITfDocumentMgr>* out) {
    *out = focus;
    return S_OK;
  }
};

static DWORD configuredOption = 4;  // plugin capture: 4=Ctrl, 8=Alt
static DWORD configuredScope = 0;   // 0=只有候选首字母, 1=全部 A-Z

namespace nova {
namespace keyhook {
  inline std::atomic<unsigned>& OwnedEdgeMask() { static std::atomic<unsigned> mask{0}; return mask; }
  inline unsigned OwnedEdgeVk() { return 0; }
  inline bool OwnedEdgeExtended() { return false; }
  inline void OnModifierPressed(unsigned) {}
  inline bool UpdateArmed(HWND, bool, unsigned, unsigned, unsigned, bool) { return true; }
  inline bool Start() { return true; }
  inline void Stop() {}
  constexpr unsigned kJumpMessage = 0x8000 + 0x51;
}  // namespace keyhook
}  // namespace nova

namespace weasel {
struct KeyEvent { unsigned key, mask; KeyEvent(unsigned k, unsigned m) : key(k), mask(m) {} };
struct ResponseParser { template<class S, class T> ResponseParser(void*, void*, S*, void*, T*) {} };
struct Client {
  unsigned focusIn = 0, focusOut = 0;
  unsigned* engineCalls = nullptr;
  bool ProcessKeyEvent(KeyEvent) { if (engineCalls) ++*engineCalls; return true; }
  bool ProcessKeyEvent(int) { return true; }
  bool Echo() { return false; }
  template<class T> bool GetResponseData(T) { return false; }
  void FocusIn() { ++focusIn; }
  void FocusOut() { ++focusOut; }
};
}  // namespace weasel

class WeaselTSF {
 public:
  TfClientId _tfClientId = 7;
  com_ptr<ITfThreadMgr> _pThreadMgr;
  com_ptr<ITfKeystrokeMgr> _novaLetterJumpMgr;
  bool _novaLetterJumpOwned[3][26]{};
  nova::KeyCapture _novaKeyCapture;
  std::array<bool, 26> _novaLetterJumpCandidates{};
  DWORD _novaLetterJumpAppliedModifier = static_cast<DWORD>(-1);
  DWORD _novaLetterJumpAppliedScope = static_cast<DWORD>(-1);
  std::array<bool, 26> _novaLetterJumpAppliedLetters{};
  BOOL _novaLetterJumpRegistrationRetry = TRUE;
  // H2: 修饰键边沿闩锁，按 (vk, extended) 组合独立记账（12 组）。
  bool _novaModifierEdgeBypass[12]{};
  bool _novaModifierEdgeJudged[12]{};
  // J: 补注入状态机与注入批次记录（生产实现用 SendInput，测试只记录批次）。
  nova::tsf::LetterJumpReinject _novaReinject;
  std::vector<std::vector<nova::tsf::LetterJumpChordEvent>> chords;
  void _NovaSendChord(const std::vector<nova::tsf::LetterJumpChordEvent>& events){chords.push_back(events);}
  BOOL _novaLetterJumpHasFocus = FALSE;
  BOOL _novaLetterJumpAborted = TRUE;
  com_ptr<ITfContext> _novaLetterJumpContext;
  com_ptr<ITfContext> _pTextEditSinkContext;
  nova::tsf::LetterJumpDispatch _novaLetterJumpDispatch;
  BOOL _fTestKeyDownPending = FALSE;
  BOOL _fTestKeyUpPending = FALSE;
  struct Status {
    bool composing = false;
    bool ascii_mode = false;
  } _status;
  bool _isToOpenClose = false;
  unsigned physicalModifiers = 1;
  unsigned engineCalls = 0;
  unsigned compositionUpdates = 0;
  weasel::Client m_client;
  WeaselTSF() { m_client.engineCalls = &engineCalls; }
  bool _needSurroundingSync=false, _hadExternalEdit=false, _focusResetPending=false;
  bool _shiftHeld=false, _shiftMouseClicked=false;
  struct Candidate { int value=0; int& style() { return value; } } candidate;
  Candidate* _cand = &candidate;
  void _UpdateLanguageBar(Status&) {}

  bool _IsKeyboardDisabled() { return false; }
  bool _IsKeyboardOpen() { return true; }
  unsigned _LetterJumpPhysicalModifiers() { return physicalModifiers; }
  void _ProcessKeyEvent(WPARAM, LPARAM, BOOL* eaten) {
    ++engineCalls;
    *eaten = TRUE;
  }
  void _UpdateComposition(com_ptr<ITfContext>, bool) { ++compositionUpdates; }
  void _AbortComposition() {}
  void _LeaveComposition() {}  // Upstream focus-out commit is outside this trace fixture.
  const std::array<bool, 26>& _LetterJumpLetters() const;
  bool _LetterJumpAuthorized(ITfContext* pContext);
  bool _LetterJumpArmed();
  bool _RouteLetterJumpKey(ITfContext* pContext, WPARAM wParam, LPARAM lParam,
                           BOOL* pfEaten, bool realEvent);
  bool _NovaReplayLetter(unsigned key);
  bool _DispatchLetterJump(ITfContext* pContext, WPARAM key, LPARAM keyInfo,
                           const char* tracePhase);
  void _RefreshLetterJumpPreservedKeys();
  STDMETHODIMP OnPreservedKey(ITfContext* pContext, REFGUID rguid,
                              BOOL* pfEaten);
  STDMETHODIMP OnSetFocus(BOOL fForeground);
  // Nova 最高优先级模式:钩子状态发布(测试里不需要真实钩子)。
  struct LetterJumpHookState {
    bool armed=false; bool enabled=false; unsigned configured=0; unsigned scope=0; unsigned candidateMask=0;
    bool operator==(const LetterJumpHookState& o) const {
      return armed==o.armed&&enabled==o.enabled&&configured==o.configured&&scope==o.scope&&candidateMask==o.candidateMask; }
  };
  LetterJumpHookState _novaLetterJumpHookState;
  void _RefreshLetterJumpKeyHook(){
    unsigned mask=0;
    for (unsigned i=0; i<26; ++i) if (_novaLetterJumpCandidates[i]) mask |= 1u << i;
    _novaKeyCapture = nova::ParseKeyCapture(L"v1,"+std::to_wstring(configuredOption)+L","+std::to_wstring(configuredScope)+L","+std::to_wstring(mask)+L",0,0");
  }
  void _NovaNoteHookOwnedEdge(){}
};

// @PRODUCTION_METHODS@

// ---------------------------------------------------------------------------
// 测试工具
// ---------------------------------------------------------------------------
static void check(bool value, const char* why) {
  if (!value) {
    std::fprintf(stderr, "FAIL: %s\n", why);
    std::exit(2);
  }
}

static bool g_traceSwitch = false;
static bool FakeTraceSwitch(void*) { return g_traceSwitch; }

static void SetTraceSwitch(bool on) {
  g_traceSwitch = on;
  nova::trace::InvalidateSwitchCache();
}

static std::wstring ExeDirectory() {
  wchar_t path[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring text(path);
  const size_t pos = text.find_last_of(L'\\');
  return pos == std::wstring::npos ? std::wstring(L".") : text.substr(0, pos);
}

static bool FileExists(const std::wstring& path) {
  return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static unsigned long long FileSize(const std::wstring& path) {
  WIN32_FILE_ATTRIBUTE_DATA data;
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
    return 0;
  return (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) |
         data.nFileSizeLow;
}

static unsigned DirectoryFileCount(const std::wstring& directory) {
  WIN32_FIND_DATAW data;
  const std::wstring pattern = directory + L"\\*";
  HANDLE find = FindFirstFileW(pattern.c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return 0;
  unsigned count = 0;
  do {
    if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0)
      continue;
    ++count;
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return count;
}

static std::string ReadWholeFile(const std::wstring& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                            nullptr);
  if (file == INVALID_HANDLE_VALUE) return std::string();
  std::string content;
  char buffer[4096];
  DWORD read = 0;
  while (ReadFile(file, buffer, sizeof(buffer), &read, nullptr) && read > 0)
    content.append(buffer, read);
  CloseHandle(file);
  return content;
}

static bool IsDigit(const std::string& text) {
  if (text.empty()) return false;
  size_t begin = (text[0] == '-') ? 1 : 0;
  if (begin >= text.size()) return false;
  for (size_t i = begin; i < text.size(); ++i)
    if (text[i] < '0' || text[i] > '9') return false;
  return true;
}

static bool InList(const std::string& value, const char* const* list,
                   size_t count) {
  for (size_t i = 0; i < count; ++i)
    if (value == list[i]) return true;
  return false;
}

// 字段白名单：任何不在表里的字段名都不允许出现（结构上杜绝字母/扫描码落盘）。
static const char* const kFieldNames[] = {
    "ts_ms_since_process_start", "pid",          "event",
    "phase",                     "keyclass",     "edge",
    "configured_mod",            "physical_mod", "decision",
    "authorized",                "allowed",      "pfEaten",
    "dispatch",                  "dispatch_phase", "dispatch_owner",
    "dispatch_skipped",          "setsize",      "preserved_enter",
    "preserved_guid_group",      "preserved_authorized",
    "preserved_pfEaten",         "preserved_dispatched",
    "preserve_attempt",          "preserve_ok",  "preserve_fail",
    "unpreserve_attempt",        "unpreserve_ok", "unpreserve_fail",
    "state",                     "proc",
    "count_key_entry",           "count_decision", "count_dispatch",
    "count_preserved",           "count_preserve_counts", "count_state",
    "count_events",  "blocked"};

// 数值字段：只允许十进制整数。
static const char* const kNumericFields[] = {
    "ts_ms_since_process_start", "pid",         "configured_mod",
    "physical_mod",              "setsize",     "preserved_guid_group",
    "preserve_attempt",          "preserve_ok", "preserve_fail",
    "unpreserve_attempt",        "unpreserve_ok", "unpreserve_fail",
    "count_key_entry",           "count_decision", "count_dispatch",
    "count_preserved",           "count_preserve_counts", "count_state",
    "count_events",  "blocked"};

// 布尔字段：只允许 0 / 1。
static const char* const kBooleanFields[] = {
    "authorized",          "allowed",           "pfEaten",
    "dispatch",            "preserved_enter",   "preserved_authorized",
    "preserved_pfEaten",   "preserved_dispatched", "state"};

// 枚举字段：只允许固定取值。
static const char* const kEnumFields[] = {
    "event",         "phase",        "keyclass",   "edge",
    "decision",      "dispatch_phase", "dispatch_owner", "dispatch_skipped"};

static const char* const kEventValues[] = {
    "session_header",  "session_summary", "key_entry",   "route_decision",
    "dispatch",        "dispatch_skipped", "preserved",  "preserve_counts",
    "focus_change",    "composition_start", "composition_commit",
    "composition_abort", "key_route_dispatch", "key_route_hit", "key_route_miss", "key_route_replay",
    "hook_arm_block", "hook_jump_block", "hook_arm", "hook_disarm", "hook_install_ok", "hook_install_fail",
    "hook_module_fail", "capture_cleared"};

static const char* const kPhaseValues[] = {"Test", "Real", "Preserved"};
static const char* const kKeyClassValues[] = {"letter", "modifier", "other"};
static const char* const kEdgeValues[] = {"down", "up"};
static const char* const kDecisionValues[] = {
    "alt_bypass", "ctrl_bypass", "letter_passthrough_nomodifier", "letter_eaten_authorized",
    "letter_eaten_not_authorized", "letter_held_branch", "not_a_letter",
    "miss_reinject", "synthetic_passthrough",
    "other"};
static const char* const kOwnerValues[] = {"ime"};
static const char* const kSkippedValues[] = {"not_in_candidate_set"};

// 特征字母：足够独特，避免和字段名冲突。
static const char kFeatureLetters[] = {'Q', 'J', 'X'};

static void CheckPrivacy(const std::string& content) {
  for (const char letter : kFeatureLetters) {
    const char lower = (letter >= 'A' && letter <= 'Z')
                           ? static_cast<char>(letter - 'A' + 'a')
                           : letter;
    if (content.find(letter) != std::string::npos) {
      std::fprintf(stderr, "FAIL: trace leaked feature letter %c\n", letter);
      std::exit(2);
    }
    if (content.find(lower) != std::string::npos) {
      std::fprintf(stderr, "FAIL: trace leaked feature letter %c\n", lower);
      std::exit(2);
    }
  }
  size_t start = 0;
  while (start < content.size()) {
    size_t end = content.find('\n', start);
    if (end == std::string::npos) end = content.size();
    std::string line = content.substr(start, end - start);
    start = end + 1;
    // 行尾是 CRLF，去掉回车再拆字段。
    while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
      line.pop_back();
    if (line.empty()) continue;
    size_t pos = 0;
    while (pos < line.size()) {
      size_t space = line.find(' ', pos);
      if (space == std::string::npos) space = line.size();
      const std::string token = line.substr(pos, space - pos);
      pos = space + 1;
      if (token.empty()) continue;
      const size_t equals = token.find('=');
      if (equals == std::string::npos) {
        std::fprintf(stderr, "FAIL: trace token without value: %s\n",
                     token.c_str());
        std::exit(2);
      }
      const std::string name = token.substr(0, equals);
      const std::string value = token.substr(equals + 1);
      if (!InList(name, kFieldNames, std::size(kFieldNames))) {
        std::fprintf(stderr, "FAIL: unknown trace field: %s\n", name.c_str());
        std::exit(2);
      }
      if (InList(name, kNumericFields, std::size(kNumericFields))) {
        if (!IsDigit(value)) {
          std::fprintf(stderr, "FAIL: non numeric trace field %s=%s\n",
                       name.c_str(), value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (InList(name, kBooleanFields, std::size(kBooleanFields))) {
        if (value != "0" && value != "1") {
          std::fprintf(stderr, "FAIL: non boolean trace field %s=%s\n",
                       name.c_str(), value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "event") {
        if (!InList(value, kEventValues, std::size(kEventValues))) {
          std::fprintf(stderr, "FAIL: unknown trace event: %s\n", value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "phase") {
        if (!InList(value, kPhaseValues, std::size(kPhaseValues))) {
          std::fprintf(stderr, "FAIL: unknown trace phase: %s\n", value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "keyclass") {
        if (!InList(value, kKeyClassValues, std::size(kKeyClassValues))) {
          std::fprintf(stderr, "FAIL: unknown trace keyclass: %s\n",
                       value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "edge") {
        if (!InList(value, kEdgeValues, std::size(kEdgeValues))) {
          std::fprintf(stderr, "FAIL: unknown trace edge: %s\n", value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "decision") {
        if (!InList(value, kDecisionValues, std::size(kDecisionValues))) {
          std::fprintf(stderr, "FAIL: unknown trace decision: %s\n",
                       value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "dispatch_phase") {
        if (!InList(value, kPhaseValues, std::size(kPhaseValues))) {
          std::fprintf(stderr, "FAIL: unknown trace dispatch phase: %s\n",
                       value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "dispatch_owner") {
        if (!InList(value, kOwnerValues, std::size(kOwnerValues))) {
          std::fprintf(stderr, "FAIL: unknown trace dispatch owner: %s\n",
                       value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "dispatch_skipped") {
        if (!InList(value, kSkippedValues, std::size(kSkippedValues))) {
          std::fprintf(stderr, "FAIL: unknown trace skip reason: %s\n",
                       value.c_str());
          std::exit(2);
        }
        continue;
      }
      if (name == "proc") {
        // 进程名允许存在，但不能带特征字母（测试自己的进程名必须干净）。
        for (const char letter : kFeatureLetters) {
          const char lower = (letter >= 'A' && letter <= 'Z')
                                 ? static_cast<char>(letter - 'A' + 'a')
                                 : letter;
          if (value.find(letter) != std::string::npos ||
              value.find(lower) != std::string::npos) {
            std::fprintf(stderr,
                         "FAIL: process name leaks a feature letter: %s\n",
                         value.c_str());
            std::exit(2);
          }
        }
        continue;
      }
    }
  }
}

// 走一遍真实路由，把七种判定都走一遍。
static void RunSequence(WeaselTSF& ime, ITfContext& context) {
  BOOL eaten = FALSE;
  const WORD keys[3] = {'Q', 'J', 'X'};
  const WORD scans[3] = {0x10, 0x25, 0x2D};
  // 1) 三个特征字母：Test/Real/抬起 + Preserved 回调（持有账本分支）。
  for (int i = 0; i < 3; ++i) {
    const LPARAM down = static_cast<LPARAM>(scans[i]) << 16;
    ime._RouteLetterJumpKey(&context, keys[i], down, &eaten, false);
    ime._RouteLetterJumpKey(&context, keys[i], down, &eaten, true);
    const LPARAM up = down | static_cast<LPARAM>(0x80000000u);
    ime._RouteLetterJumpKey(&context, keys[i], up, &eaten, true);
    GUID guid = LetterJumpGuid(0, keys[i] - 'A');
    ime.OnPreservedKey(&context, guid, &eaten);
  }
  // 2) 干净账本 + 授权命中：吞掉并派发（Test 阶段）。
  ime._novaLetterJumpDispatch.clear();
  ime._status.composing = true;
  ime.physicalModifiers = 1;
  ime._RouteLetterJumpKey(&context, 'Q', static_cast<LPARAM>(0x10) << 16, &eaten,
                          false);
  // 3) 没有组字：不吞、路由认领（未授权）。
  ime._novaLetterJumpDispatch.clear();
  ime._status.composing = false;
  ime._RouteLetterJumpKey(&context, 'J', static_cast<LPARAM>(0x25) << 16, &eaten,
                          false);
  ime._status.composing = true;
  // 4) 物理修饰键对不上：放行给宿主（没有 Ctrl/Alt，以及多一个 Shift）。
  ime._novaLetterJumpDispatch.clear();
  ime.physicalModifiers = 0;
  ime._RouteLetterJumpKey(&context, 'X', static_cast<LPARAM>(0x2D) << 16, &eaten,
                          false);
  ime.physicalModifiers = 1 | 4;
  ime._RouteLetterJumpKey(&context, 'X', static_cast<LPARAM>(0x2D) << 16, &eaten,
                          false);
  ime.physicalModifiers = 1;
  // 5) 配置成 Alt 时 Alt 键旁路：武装状态下 Alt 边沿归输入法，down/up 都被吞掉。
  configuredOption = 8;
  ime.physicalModifiers = 2;
  ime._RouteLetterJumpKey(&context, VK_MENU, 0x38, &eaten, false);
  ime._RouteLetterJumpKey(&context, VK_MENU,
                          static_cast<LPARAM>(0x38) | 0x80000000u, &eaten, true);
  // 5b) 配置成 Ctrl 时 Ctrl 边沿同样归输入法：down/up 都被吞掉。
  configuredOption = 4;
  ime.physicalModifiers = 1;
  ime._RouteLetterJumpKey(&context, VK_CONTROL, 0x1d, &eaten, false);
  ime._RouteLetterJumpKey(&context, VK_CONTROL,
                          static_cast<LPARAM>(0x1d) | 0x80000000u, &eaten, true);
  // 6) 非字母键，以及没有配置 Alt 时的 Alt 键。
  ime._RouteLetterJumpKey(&context, VK_SPACE, 0x39, &eaten, false);
  ime._RouteLetterJumpKey(&context, VK_MENU, 0x38, &eaten, false);
  // 6b) 未武装（有候选框之外的状态）时的 Alt 键：放行给宿主。
  ime._status.composing = false;
  ime._RouteLetterJumpKey(&context, VK_MENU, 0x38, &eaten, false);
  ime._status.composing = true;
  // 7) scope all still dispatches an unmatched letter to the plugin.
  ime._novaLetterJumpDispatch.clear();
  configuredScope = 1;
  ime._RouteLetterJumpKey(&context, 'Z', static_cast<LPARAM>(0x2C) << 16, &eaten,
                          false);
  configuredScope = 0;
  // 8) 焦点迁移。
  ime.OnSetFocus(TRUE);
  ime._novaLetterJumpDispatch.clear();
  ime.OnPreservedKey(&context, LetterJumpGuid(0, 'Q' - 'A'), &eaten);
}

int main() {
  // 自己的日志目录：TEMP 指向测试目录，trace 写 <TEMP>/rime.nova/nova_letter_trace.log。
  const std::wstring tempRoot = ExeDirectory() + L"\\trace-temp";
  CreateDirectoryW(tempRoot.c_str(), nullptr);
  const std::wstring logDirectory = tempRoot + L"\\rime.nova";
  CreateDirectoryW(logDirectory.c_str(), nullptr);
  const std::wstring tracePath = logDirectory + L"\\nova_letter_trace.log";
  const std::wstring capturePath = tempRoot + L"\\stdout-capture.txt";
  SetEnvironmentVariableW(L"TEMP", tempRoot.c_str());
  DeleteFileW(tracePath.c_str());
  DeleteFileW(capturePath.c_str());

  // 开关用注入的读取函数：完全不碰本机注册表。
  nova::trace::SetSwitchReader(&FakeTraceSwitch, nullptr);

  ITfContext context;
  ITfDocumentMgr document;
  ITfKeystrokeMgr keys;
  ITfThreadMgr threadMgr;
  WeaselTSF ime;
  threadMgr.keys = &keys;
  threadMgr.focus = &document;
  document.top = &context;
  ime._pThreadMgr = &threadMgr;
  ime._novaLetterJumpMgr = &keys;
  ime._novaLetterJumpContext = &context;
  ime._pTextEditSinkContext = &context;
  ime._novaLetterJumpHasFocus = TRUE;
  ime._novaLetterJumpAborted = FALSE;
  ime._status.composing = true;
  ime.physicalModifiers = 1;  // Ctrl
  configuredOption = 4;       // Ctrl
  configuredScope = 0;
  // 候选集合正好是三个特征字母（trace 只会写 setsize=3）。
  ime._novaLetterJumpCandidates['Q' - 'A'] = true;
  ime._novaLetterJumpCandidates['J' - 'A'] = true;
  ime._novaLetterJumpCandidates['X' - 'A'] = true;

  // --- 场景一：开关为 0（等价于注册表里没有这个值） ---
  SetTraceSwitch(false);
  const int savedStdout = _dup(_fileno(stdout));
  FILE* capture = nullptr;
  check(_wfreopen_s(&capture, capturePath.c_str(), L"w", stdout) == 0 &&
            capture != nullptr,
        "cannot redirect stdout for the noise check");
  RunSequence(ime, context);
  fflush(stdout);
  _dup2(savedStdout, _fileno(stdout));
  _close(savedStdout);
  check(!FileExists(tracePath),
        "switch off must not create the trace file");
  check(DirectoryFileCount(logDirectory) == 0,
        "switch off must not write anything into the log directory");
  check(GetFileAttributesW(capturePath.c_str()) != INVALID_FILE_ATTRIBUTES &&
            FileSize(capturePath) == 0,
        "switch off must not print anything to stdout");
  check(ime.engineCalls > 0, "the locator path must still run while the trace is off");

  // --- 场景二：开关为 1 ---
  SetTraceSwitch(true);
  // 让 Preserve 账本重来一次，preserve 计数才是真实发生的。
  for (unsigned group = 0; group < 3; ++group)
    for (unsigned letter = 0; letter < 26; ++letter)
      ime._novaLetterJumpOwned[group][letter] = false;
  ime._novaLetterJumpAppliedModifier = static_cast<DWORD>(-1);
  RunSequence(ime, context);
  nova::trace::Summary();
  const std::string content = ReadWholeFile(tracePath);
  check(!content.empty(), "switch on must write the trace file");
  check(content.find("decision=") != std::string::npos,
        "trace must record decision= markers");
  check(content.find("dispatch=") != std::string::npos,
        "trace must record dispatch= markers");
  check(content.find("pfEaten=") != std::string::npos,
        "trace must record pfEaten markers");
  check(content.find("dispatch_phase=") != std::string::npos,
        "trace must record the dispatch phase");
  check(content.find("dispatch_owner=ime") != std::string::npos,
        "trace must record the dispatch owner");
  check(content.find("setsize=3") != std::string::npos,
        "trace must record the candidate set size");
  check(content.find("preserved_enter=1") != std::string::npos,
        "trace must record the preserved callback");
  check(content.find("preserved_guid_group=") != std::string::npos,
        "trace must record the preserved guid group");
  check(content.find("preserve_attempt=3") != std::string::npos,
        "trace must record the preserve counters");
  check(content.find("preserve_ok=3") != std::string::npos,
        "trace must record the successful preserve count");
  check(content.find("focus_change") != std::string::npos,
        "trace must record the focus change");
  check(content.find("decision=alt_bypass") != std::string::npos,
        "trace must record the Alt bypass decision");
  check(content.find("decision=alt_bypass authorized=1 allowed=0 pfEaten=1") !=
            std::string::npos,
        "trace must record the armed Alt edge as eaten by the IME");
  check(content.find("decision=ctrl_bypass") != std::string::npos,
        "trace must record the Ctrl bypass decision");
  check(content.find("decision=other authorized=0 allowed=0 pfEaten=0") !=
            std::string::npos,
        "trace must record an unarmed Alt edge as passed to the host");
  check(content.find("decision=letter_passthrough_nomodifier") != std::string::npos,
        "trace must record the passthrough decision");
  check(content.find("decision=letter_eaten_authorized") != std::string::npos,
        "trace must record the authorized decision");
  check(content.find("decision=letter_eaten_not_authorized") != std::string::npos,
        "trace must record the not authorized decision");
  check(content.find("decision=letter_held_branch") != std::string::npos,
        "trace must record the held decision");
  check(content.find("decision=not_a_letter") != std::string::npos,
        "trace must record the non letter decision");
  check(content.find("decision=other") != std::string::npos,
        "trace must record the other decision");
  check(content.find("dispatch_phase=Test") != std::string::npos,
        "trace must record the Test dispatch phase");
  check(content.find("dispatch_phase=Preserved") != std::string::npos,
        "trace must record the Preserved dispatch phase");
  check(content.find("key_route_dispatch") != std::string::npos,
        "trace must record plugin dispatch, including scope-all misses");
  check(content.find("keyclass=letter") != std::string::npos,
        "trace must classify letters without naming them");
  check(content.find("session_summary") != std::string::npos,
        "trace must record the session summary");
  check(content.find("ts_ms_since_process_start=") != std::string::npos,
        "trace must record the process relative timestamp");
  check(content.find("pid=") != std::string::npos,
        "trace must record the process id");
  CheckPrivacy(content);

  // --- 场景三：关掉之后不再写 ---
  const unsigned long long sizeBefore = FileSize(tracePath);
  SetTraceSwitch(false);
  RunSequence(ime, context);
  const unsigned long long sizeAfter = FileSize(tracePath);
  check(sizeBefore == sizeAfter,
        "switch off must stop writing to the trace file");

  std::puts("PASS: trace switch off writes nothing, switch on records anonymous "
            "events, and no feature letter or key identity reaches the log");
  return 0;
}
