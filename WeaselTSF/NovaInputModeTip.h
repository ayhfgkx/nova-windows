#pragma once

#include <WeaselUtility.h>
#include <atlcomcli.h>
#include <UIAutomationClient.h>
#include <oleacc.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <cwchar>
#include <cwctype>
#include <string>
#include <utility>
#include <vector>

namespace nova_input_mode_tip {

struct Settings {
  std::wstring position = L"caret";
  std::wstring provider = L"auto";
  std::wstring display = L"mode_caps";
  std::wstring font_face = L"Microsoft YaHei UI";
  COLORREF background = RGB(0x1F, 0x29, 0x37);
  COLORREF text = RGB(0xFF, 0xFF, 0xFF);
  COLORREF border = RGB(0, 0, 0);
  int duration = 1000;
  int font_size = 18;
  int border_width = 0;
  int radius = 8;
  int padding = 8;
};

struct Rule {
  std::wstring process;
  std::wstring window_class;
  std::wstring focus_class;
  std::wstring action;
  std::wstring provider;
  std::wstring position;
};

class Tip {
 public:
  using FocusCallback = std::function<void(ITfContext*, bool, bool)>;
  Tip() = default;
  ~Tip() { Destroy(); }

  void Initialize(HINSTANCE instance, FocusCallback callback = {}) {
    instance_ = instance;
    focus_callback_ = std::move(callback);
  }

  void Hide() {
    pending_context_.Release();
    if (!hwnd_) return;
    if (!IsWindow(hwnd_)) {
      hwnd_ = nullptr;
      return;
    }
    KillTimer(hwnd_, kFocusTimer);
    KillTimer(hwnd_, kHideTimer);
    ShowWindow(hwnd_, SW_HIDE);
  }

  void Destroy() {
    pending_context_.Release();
    if (hwnd_) {
      KillTimer(hwnd_, kFocusTimer);
      KillTimer(hwnd_, kHideTimer);
      if (IsWindow(hwnd_)) DestroyWindow(hwnd_);
      hwnd_ = nullptr;
    }
  }

  void Schedule(ITfContext* context, bool ascii_mode, bool caps_lock) {
    try {
    if (!context || !focus_callback_) {
      Show(context, ascii_mode, caps_lock);
      return;
    }
    Settings settings;
    if (!Load(settings) || settings.position == L"off") {
      Hide();
      return;
    }
    EnsureWindow();
    if (!hwnd_) return;
    pending_context_ = context;
    pending_ascii_mode_ = ascii_mode;
    pending_caps_lock_ = caps_lock;
    KillTimer(hwnd_, kFocusTimer);
    SetTimer(hwnd_, kFocusTimer, kFocusDelayMs, nullptr);
    } catch (...) {
      Hide();
    }
  }

  void Show(ITfContext* context, bool ascii_mode, bool caps_lock) {
    ShowResolved(context, ascii_mode, caps_lock, nullptr);
  }

  void ShowResolved(ITfContext* context, bool ascii_mode, bool caps_lock,
                    const RECT* preferred_caret) {
    Settings settings;
    if (!Load(settings) || settings.position == L"off") {
      Hide();
      return;
    }
    std::wstring text;
    if (settings.display == L"caps") {
      if (!caps_lock) {
        Hide();
        return;
      }
      text = L"A";
    } else if (settings.display == L"mode") {
      text = ascii_mode ? L"英" : L"中";
    } else {
      text = caps_lock ? L"A" : (ascii_mode ? L"英" : L"中");
    }
    if (text.empty()) {
      Hide();
      return;
    }

    HWND view = nullptr;
    if (context) {
      TF_STATUS status = {};
      if (FAILED(context->GetStatus(&status)) ||
          (status.dwDynamicFlags & TF_SD_READONLY) != 0) {
        Hide();
        return;
      }
      CComPtr<ITfContextView> context_view;
      if (SUCCEEDED(context->GetActiveView(&context_view)) && context_view)
        context_view->GetWnd(&view);
    }
    HWND focus = FocusedWindow(view);
    Rule rule;
    if (FindRule(focus, &rule)) {
      if (rule.action == L"hide") {
        Hide();
        return;
      }
      if (!rule.position.empty()) settings.position = rule.position;
      if (!rule.provider.empty()) settings.provider = rule.provider;
    }
    if (settings.position == L"off") {
      Hide();
      return;
    }
    if (!IsEditableFocus(focus, context != nullptr)) {
      Hide();
      return;
    }
    if (!focus) focus = view ? view : GetFocus();

    RECT input = {};
    if (focus) GetWindowRect(focus, &input);
    RECT anchor = input;
    bool have_caret = preferred_caret && ValidRect(*preferred_caret);
    if (have_caret) anchor = *preferred_caret;
    if (!have_caret && settings.position == L"caret")
      have_caret = CaretRect(focus, &anchor, settings.provider);
    if (!have_caret && (anchor.right <= anchor.left || anchor.bottom <= anchor.top)) {
      Hide();
      return;
    }

    owner_ = focus ? focus : view;
    settings_ = settings;
    text_ = std::move(text);
    EnsureWindow();
    if (!hwnd_) return;
    SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner_));

    const int dpi = Dpi();
    const int gap = Scale(4, dpi);
    const int padding = Scale(settings_.padding, dpi);
    const SIZE size = Measure(dpi, padding);
    int x = 0;
    int y = 0;
    if (settings_.position == L"input") {
      x = input.left + padding;
      y = input.top + padding;
    } else {
      x = anchor.right + gap;
      y = anchor.bottom + gap;
    }
    ClampToWorkArea(x, y, size, anchor);
    if (!SetWindowPos(hwnd_, HWND_TOPMOST, x, y, size.cx, size.cy,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
      Hide();
      return;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
    KillTimer(hwnd_, kHideTimer);
    if (!SetTimer(hwnd_, kHideTimer, static_cast<UINT>(settings_.duration), nullptr))
      Hide();
  }

 private:
  static constexpr UINT_PTR kHideTimer = 1;
  static constexpr UINT_PTR kFocusTimer = 2;
  static constexpr UINT kFocusDelayMs = 120;
  static constexpr wchar_t kClassName[] = L"NovaInputModeTipWindow";
  HINSTANCE instance_ = nullptr;
  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  Settings settings_;
  std::wstring text_;
  FocusCallback focus_callback_;
  CComPtr<ITfContext> pending_context_;
  bool pending_ascii_mode_ = false;
  bool pending_caps_lock_ = false;

  static std::wstring Lower(std::wstring value) {
    for (auto& c : value) c = static_cast<wchar_t>(towlower(c));
    return value;
  }

  static bool WildcardMatch(const std::wstring& pattern, const std::wstring& value) {
    const std::wstring p = Lower(pattern);
    const std::wstring v = Lower(value);
    size_t pi = 0, vi = 0, star = std::wstring::npos, mark = 0;
    while (vi < v.size()) {
      if (pi < p.size() && (p[pi] == L'?' || p[pi] == v[vi])) { ++pi; ++vi; continue; }
      if (pi < p.size() && p[pi] == L'*') { star = pi++; mark = vi; continue; }
      if (star != std::wstring::npos) { pi = star + 1; vi = ++mark; continue; }
      return false;
    }
    while (pi < p.size() && p[pi] == L'*') ++pi;
    return pi == p.size();
  }

  static std::wstring ClassName(HWND hwnd) {
    wchar_t value[256] = {};
    return hwnd && GetClassNameW(hwnd, value, _countof(value)) ? value : L"";
  }

  static std::wstring ProcessName(HWND hwnd) {
    if (!hwnd) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t path[1024] = {};
    DWORD size = _countof(path);
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    if (!ok) return {};
    std::wstring result(path, size);
    const size_t slash = result.find_last_of(L"\\/");
    return slash == std::wstring::npos ? result : result.substr(slash + 1);
  }

  static bool SplitTabs(const std::string& line, std::vector<std::wstring>* result) {
    if (!result) return false;
    result->clear();
    size_t start = 0;
    while (true) {
      const size_t tab = line.find('\t', start);
      std::wstring field;
      const std::string raw = line.substr(start, tab == std::string::npos ? std::string::npos : tab - start);
      if (!Utf8ToWideStrict(raw, &field)) return false;
      result->push_back(std::move(field));
      if (tab == std::string::npos) break;
      start = tab + 1;
    }
    return true;
  }

  static bool FindRule(HWND focus, Rule* matched) {
    if (!focus || !matched) return false;
    const HWND root = GetAncestor(focus, GA_ROOT);
    const std::wstring process = ProcessName(root ? root : focus);
    const std::wstring window_class = ClassName(root ? root : focus);
    const std::wstring focus_class = ClassName(focus);
    std::ifstream file(UserDataPath() / L"plugin_settings" / L"input-mode-tip-rules.tsv");
    std::string line;
    size_t line_count = 0;
    while (line_count++ < 512 && std::getline(file, line)) {
      if (line.size() > 4096) continue;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line_count == 1 && line.size() >= 3 &&
          static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB &&
          static_cast<unsigned char>(line[2]) == 0xBF)
        line.erase(0, 3);
      if (line.empty() || line[0] == '#') continue;
      std::vector<std::wstring> fields;
      if (!SplitTabs(line, &fields) || fields.size() != 6) continue;
      const auto broad = [](const std::wstring& field) {
        return field.empty() || field == L"*";
      };
      if (broad(fields[0]) && broad(fields[1]) && broad(fields[2])) continue;
      if (!fields[0].empty() && (process.empty() || !WildcardMatch(fields[0], process))) continue;
      if (!fields[1].empty() && (window_class.empty() || !WildcardMatch(fields[1], window_class))) continue;
      if (!fields[2].empty() && (focus_class.empty() || !WildcardMatch(fields[2], focus_class))) continue;
      matched->process = fields[0]; matched->window_class = fields[1];
      matched->focus_class = fields[2]; matched->action = Lower(fields[3]);
      matched->provider = Lower(fields[4]); matched->position = Lower(fields[5]);
      if (matched->action.empty()) matched->action = L"show";
      if (matched->action != L"show" && matched->action != L"hide") continue;
      if (!matched->provider.empty() && matched->provider != L"auto" &&
          matched->provider != L"win32" && matched->provider != L"uia" &&
          matched->provider != L"msaa") continue;
      if (!matched->position.empty() && matched->position != L"input" &&
          matched->position != L"caret" && matched->position != L"off") continue;
      return true;
    }
    return false;
  }
  static bool ValidRect(const RECT& rect) {
    return rect.right > rect.left && rect.bottom > rect.top &&
           rect.left > -10000 && rect.top > -10000 &&
           rect.left < 30000 && rect.top < 30000;
  }

  static HWND FocusedWindow(HWND view) {
    HWND reference = view ? view : GetForegroundWindow();
    if (!reference) return nullptr;
    DWORD thread = GetWindowThreadProcessId(reference, nullptr);
    GUITHREADINFO info = {sizeof(info)};
    if (GetGUIThreadInfo(thread, &info) && info.hwndFocus)
      return info.hwndFocus;
    return reference;
  }

  static bool NativeEditable(HWND hwnd, bool* known) {
    if (known) *known = false;
    if (!hwnd) return false;
    wchar_t class_name[128] = {};
    if (!GetClassNameW(hwnd, class_name, _countof(class_name))) return false;
    if (_wcsicmp(class_name, L"Edit") == 0 ||
        _wcsnicmp(class_name, L"RichEdit", 8) == 0) {
      if (known) *known = true;
      return (GetWindowLongPtrW(hwnd, GWL_STYLE) & ES_READONLY) == 0;
    }
    if (_wcsicmp(class_name, L"Scintilla") == 0) {
      DWORD_PTR result = 0;
      if (SendMessageTimeoutW(hwnd, 2140, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK,
                             100, &result)) {
        if (known) *known = true;
        return result == 0;
      }
    }
    return false;
  }

  static bool UiAEditable(HWND hwnd, bool* known) {
    if (known) *known = false;
    if (!hwnd) return false;
    GUID clsid = {}, iid = {};
    if (FAILED(CLSIDFromString(L"{E22AD333-B25F-460C-83D0-0581107395C9}", &clsid)) ||
        FAILED(IIDFromString(L"{30CBE57D-D9D0-452A-AB13-7AC5AC4825EE}", &iid)) )
      return false;
    IUIAutomation* automation_raw = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, iid,
                                reinterpret_cast<void**>(&automation_raw))))
      return false;
    CComPtr<IUIAutomation> automation;
    automation.Attach(automation_raw);
    CComPtr<IUIAutomationElement> element;
    if (FAILED(automation->ElementFromHandle(hwnd, &element)) || !element) return false;
    BOOL has_focus = FALSE, keyboard_focusable = FALSE;
    int control_type = 0;
    if (FAILED(element->get_CurrentHasKeyboardFocus(&has_focus)) ||
        FAILED(element->get_CurrentIsKeyboardFocusable(&keyboard_focusable)) ||
        FAILED(element->get_CurrentControlType(&control_type)))
      return false;
    if (known) *known = true;
    if (!has_focus || !keyboard_focusable) return false;
    const bool text_control = control_type == UIA_EditControlTypeId ||
        control_type == UIA_DocumentControlTypeId ||
        control_type == UIA_TextControlTypeId;
    if (!text_control) return false;
    IUIAutomationValuePattern* value_raw = nullptr;
    const bool has_value = SUCCEEDED(element->GetCurrentPatternAs(
        UIA_ValuePatternId, __uuidof(IUIAutomationValuePattern),
        reinterpret_cast<void**>(&value_raw)));
    bool read_only = false;
    if (has_value) {
      CComPtr<IUIAutomationValuePattern> value_pattern;
      value_pattern.Attach(value_raw);
      BOOL value_read_only = FALSE;
      if (FAILED(value_pattern->get_CurrentIsReadOnly(&value_read_only))) return false;
      read_only = value_read_only != FALSE;
    }
    if (read_only) return false;
    CComPtr<IUnknown> text_pattern;
    const bool has_text = SUCCEEDED(element->GetCurrentPattern(UIA_TextPatternId,
                                                              &text_pattern));
    text_pattern.Release();
    return has_text || has_value;
  }

  static bool IsEditableFocus(HWND hwnd, bool allow_unknown) {
    if (!hwnd) return false;
    bool known = false;
    const bool native = NativeEditable(hwnd, &known);
    if (known) return native;
    const bool uia = UiAEditable(hwnd, &known);
    if (known) return uia;
    return allow_unknown;
  }

  static bool UiACaretRect(HWND hwnd, RECT* out) {
    if (!hwnd || !out) return false;
    GUID clsid = {}, iid = {};
    if (FAILED(CLSIDFromString(L"{E22AD333-B25F-460C-83D0-0581107395C9}", &clsid)) ||
        FAILED(IIDFromString(L"{30CBE57D-D9D0-452A-AB13-7AC5AC4825EE}", &iid)) )
      return false;
    IUIAutomation* automation_raw = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, iid,
                                reinterpret_cast<void**>(&automation_raw))))
      return false;
    CComPtr<IUIAutomation> automation;
    automation.Attach(automation_raw);
    CComPtr<IUIAutomationElement> element;
    if (FAILED(automation->ElementFromHandle(hwnd, &element)) || !element) return false;
    IUIAutomationTextPattern2* text_pattern_raw = nullptr;
    if (FAILED(element->GetCurrentPatternAs(UIA_TextPattern2Id,
                                            __uuidof(IUIAutomationTextPattern2),
                                            reinterpret_cast<void**>(&text_pattern_raw))))
      return false;
    CComPtr<IUIAutomationTextPattern2> text_pattern;
    text_pattern.Attach(text_pattern_raw);
    BOOL active = FALSE;
    CComPtr<IUIAutomationTextRange> range;
    if (FAILED(text_pattern->GetCaretRange(&active, &range)) || !range) return false;
    SAFEARRAY* rectangles = nullptr;
    if (FAILED(range->GetBoundingRectangles(&rectangles)) || !rectangles) return false;
    bool result = false;
    LONG lower = 0, upper = -1;
    if (SafeArrayGetDim(rectangles) == 1 &&
        SUCCEEDED(SafeArrayGetLBound(rectangles, 1, &lower)) &&
        SUCCEEDED(SafeArrayGetUBound(rectangles, 1, &upper)) && upper - lower + 1 >= 4) {
      double values[4] = {};
      result = true;
      for (LONG i = 0; i < 4; ++i) {
        LONG index = lower + i;
        if (FAILED(SafeArrayGetElement(rectangles, &index, &values[i]))) result = false;
      }
      if (result) {
        out->left = static_cast<LONG>(std::lround(values[0]));
        out->top = static_cast<LONG>(std::lround(values[1]));
        out->right = static_cast<LONG>(std::lround(values[2]));
        out->bottom = static_cast<LONG>(std::lround(values[3]));
        if (out->right <= out->left) out->right = out->left + 1;
        if (out->bottom <= out->top) out->bottom = out->top + 20;
        result = ValidRect(*out);
      }
    }
    SafeArrayDestroy(rectangles);
    return result;
  }

  static bool MsaaCaretRect(HWND hwnd, RECT* out) {
    if (!hwnd || !out) return false;
    HMODULE module = GetModuleHandleW(L"oleacc.dll");
    if (!module) module = LoadLibraryW(L"oleacc.dll");
    if (!module) return false;
    using AccessibleObjectFromWindowFn = HRESULT(WINAPI*)(HWND, DWORD, REFIID, void**);
    auto fn = reinterpret_cast<AccessibleObjectFromWindowFn>(
        GetProcAddress(module, "AccessibleObjectFromWindow"));
    if (!fn) return false;
    IAccessible* accessible_raw = nullptr;
    if (FAILED(fn(hwnd, OBJID_CARET, IID_IAccessible,
                 reinterpret_cast<void**>(&accessible_raw))))
      return false;
    CComPtr<IAccessible> accessible;
    accessible.Attach(accessible_raw);
    VARIANT child;
    VariantInit(&child);
    child.vt = VT_I4;
    child.lVal = CHILDID_SELF;
    long left = 0, top = 0, width = 0, height = 0;
    const HRESULT hr = accessible->accLocation(&left, &top, &width, &height, child);
    VariantClear(&child);
    if (FAILED(hr) || width < 0 || height < 0) return false;
    *out = {left, top, left + (std::max)(1L, width), top + (std::max)(20L, height)};
    return ValidRect(*out);
  }

  static bool Utf8ToWideStrict(const std::string& value, std::wstring* out) {
    if (!out) return false;
    out->clear();
    if (value.empty()) return true;
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                        static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return false;
    out->resize(size);
    MultiByteToWideChar(CP_UTF8, 0, value.data(),
                        static_cast<int>(value.size()), out->data(), size);
    return true;
  }

  static std::wstring Utf8ToWide(const std::string& value) {
    std::wstring result;
    Utf8ToWideStrict(value, &result);
    return result;
  }

  static std::filesystem::path UserDataPath() {
    std::wstring value;
    if (RegGetStringValue(HKEY_CURRENT_USER, L"Software\\Nova",
                          L"RimeUserDir", value) == ERROR_SUCCESS &&
        !value.empty())
      return std::filesystem::path(value);
    wchar_t expanded[MAX_PATH] = {};
    ExpandEnvironmentStringsW(L"%AppData%\\Nova", expanded,
                             _countof(expanded));
    return std::filesystem::path(expanded);
  }

  static COLORREF ParseColor(const std::wstring& value, COLORREF fallback) {
    if (value.size() != 7 || value[0] != L'#') return fallback;
    wchar_t* end = nullptr;
    const unsigned long rgb = std::wcstoul(value.c_str() + 1, &end, 16);
    if (!end || *end != L'\0' || rgb > 0xFFFFFF) return fallback;
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
  }

  static int Number(const std::map<std::wstring, std::wstring>& values,
                    const wchar_t* key, int fallback, int minimum, int maximum) {
    auto it = values.find(key);
    if (it == values.end()) return fallback;
    wchar_t* end = nullptr;
    const long value = std::wcstol(it->second.c_str(), &end, 10);
    if (!end || *end != L'\0') return fallback;
    return static_cast<int>((std::max)(static_cast<long>(minimum),
                              (std::min)(static_cast<long>(maximum), value)));
  }

  static bool Load(Settings& out) {
    // shortcut: this first bridge binds one Windows plugin id and the user plugin dir;
    // upgrade to generic capability metadata when the host exposes it.
    const auto root = UserDataPath() / L"plugins" / L"input-mode-tip";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(root / L"manifest.yaml", ec))
      return false;
    DWORD enabled = 1;
    DWORD size = sizeof(enabled);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Nova\\NovaPluginsEnabled",
                     L"input-mode-tip", RRF_RT_REG_DWORD, nullptr, &enabled, &size) ==
            ERROR_SUCCESS &&
        enabled == 0)
      return false;

    std::map<std::wstring, std::wstring> values;
    std::ifstream file(UserDataPath() / L"plugin_settings" / L"input-mode-tip.tsv");
    std::string line;
    size_t line_count = 0;
    while (line_count++ < 512 && std::getline(file, line)) {
      if (line.size() > 4096) continue;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line_count == 1 && line.size() >= 3 &&
          static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB &&
          static_cast<unsigned char>(line[2]) == 0xBF)
        line.erase(0, 3);
      const size_t tab = line.find('\t');
      if (tab == std::string::npos || tab == 0) continue;
      std::wstring key, value;
      if (!Utf8ToWideStrict(line.substr(0, tab), &key) ||
          !Utf8ToWideStrict(line.substr(tab + 1), &value) || key.empty())
        continue;
      if (!line.empty() && line[0] == '#') continue;
      values[key] = value;
    }
    auto get = [&](const wchar_t* key, const wchar_t* fallback) {
      auto it = values.find(key);
      return it == values.end() ? std::wstring(fallback) : it->second;
    };
    out.position = get(L"position", L"caret");
    out.provider = Lower(get(L"provider", L"auto"));
    if (out.position != L"off" && out.position != L"input" &&
        out.position != L"caret")
      out.position = L"caret";
    if (out.provider != L"auto" && out.provider != L"win32" &&
        out.provider != L"uia" && out.provider != L"msaa")
      out.provider = L"auto";
    out.display = get(L"display", L"mode_caps");
    out.font_face = get(L"font_face", L"Microsoft YaHei UI");
    out.background = ParseColor(get(L"background", L"#1F2937"), out.background);
    out.text = ParseColor(get(L"text_color", L"#FFFFFF"), out.text);
    out.border = ParseColor(get(L"border_color", L"#000000"), out.border);
    out.duration = Number(values, L"duration", 1000, 100, 5000);
    out.font_size = Number(values, L"font_size", 18, 10, 48);
    out.border_width = Number(values, L"border_width", 0, 0, 3);
    out.radius = Number(values, L"radius", 8, 0, 24);
    out.padding = Number(values, L"padding", 8, 2, 24);
    return true;
  }

  static bool GuiCaretRect(HWND reference, RECT* out) {
    if (!reference || !out) return false;
    const DWORD thread = GetWindowThreadProcessId(reference, nullptr);
    GUITHREADINFO info = {sizeof(info)};
    if (!GetGUIThreadInfo(thread, &info) || !info.hwndCaret) return false;
    POINT points[2] = {{info.rcCaret.left, info.rcCaret.top},
                      {info.rcCaret.right, info.rcCaret.bottom}};
    MapWindowPoints(info.hwndCaret, HWND_DESKTOP, points, 2);
    *out = {points[0].x, points[0].y, points[1].x, points[1].y};
    if (out->bottom <= out->top) out->bottom = out->top + 20;
    if (out->right <= out->left) out->right = out->left + 1;
    return ValidRect(*out);
  }

  static bool GetCaretPosRect(HWND reference, RECT* out) {
    if (!reference || !out) return false;
    if (GetWindowThreadProcessId(reference, nullptr) != GetCurrentThreadId())
      return false;
    POINT point = {};
    if (!GetCaretPos(&point) || !ClientToScreen(reference, &point)) return false;
    *out = {point.x, point.y, point.x + 1, point.y + 20};
    return ValidRect(*out);
  }

  static bool CaretRect(HWND view, RECT* out, const std::wstring& provider) {
    if (!out) return false;
    HWND reference = FocusedWindow(view);
    std::vector<std::wstring> modes;
    if (provider == L"uia")
      modes = {L"uia", L"gui", L"caret", L"msaa"};
    else if (provider == L"msaa")
      modes = {L"msaa", L"gui", L"caret", L"uia"};
    else if (provider == L"win32")
      modes = {L"gui", L"caret", L"msaa"};
    else
      modes = {L"gui", L"caret", L"uia", L"msaa"};
    for (const auto& mode : modes) {
      if (mode == L"gui" && GuiCaretRect(reference, out)) return true;
      if (mode == L"caret" && GetCaretPosRect(reference, out)) return true;
      if (mode == L"uia" && UiACaretRect(reference, out)) return true;
      if (mode == L"msaa" && MsaaCaretRect(reference, out)) return true;
    }
    return false;
  }

  int Dpi() const {
    if (!hwnd_) return 96;
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    const auto get_dpi = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    const UINT dpi = get_dpi ? get_dpi(hwnd_) : 96;
    return dpi ? static_cast<int>(dpi) : 96;
  }

  static int Scale(int value, int dpi) { return MulDiv(value, dpi, 96); }

  SIZE Measure(int dpi, int padding) const {
    HDC dc = CreateCompatibleDC(nullptr);
    const int size = Scale(settings_.font_size, dpi);
    HFONT font = CreateFontW(-size, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             settings_.font_face.c_str());
    HGDIOBJ old = SelectObject(dc, font);
    SIZE text = {};
    GetTextExtentPoint32W(dc, text_.c_str(), static_cast<int>(text_.size()), &text);
    SelectObject(dc, old);
    DeleteObject(font);
    DeleteDC(dc);
    return {text.cx + padding * 2, text.cy + padding * 2};
  }

  static void ClampToWorkArea(int& x, int& y, SIZE size, const RECT& anchor) {
    HMONITOR monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return;
    const int left = static_cast<int>(info.rcWork.left);
    const int top = static_cast<int>(info.rcWork.top);
    const int max_x = static_cast<int>(info.rcWork.right - size.cx);
    const int max_y = static_cast<int>(info.rcWork.bottom - size.cy);
    x = (std::max)(left, (std::min)(x, max_x));
    y = (std::max)(top, (std::min)(y, max_y));
  }

  void EnsureWindow() {
    if (hwnd_ && IsWindow(hwnd_)) return;
    hwnd_ = nullptr;
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.hInstance = instance_;
    wc.lpfnWndProc = &Tip::WndProc;
    wc.lpszClassName = kClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      return;
    HWND created = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                           kClassName, L"Nova input mode tip", WS_POPUP, 0, 0, 0, 0,
                           owner_, nullptr, instance_, this);
    if (created) hwnd_ = created;
  }

  void Paint(HDC dc) {
    RECT client = {};
    GetClientRect(hwnd_, &client);
    const int dpi = Dpi();
    const int radius = Scale(settings_.radius, dpi);
    const int border = Scale(settings_.border_width, dpi);
    HBRUSH brush = CreateSolidBrush(settings_.background);
    HPEN pen = border > 0 ? CreatePen(PS_SOLID, border, settings_.border)
                          : static_cast<HPEN>(GetStockObject(NULL_PEN));
    const bool own_pen = border > 0;
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    if (radius > 0) RoundRect(dc, client.left, client.top, client.right, client.bottom,
                              radius * 2, radius * 2);
    else Rectangle(dc, client.left, client.top, client.right, client.bottom);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    if (own_pen) DeleteObject(pen);
    DeleteObject(brush);
    const int size = Scale(settings_.font_size, dpi);
    HFONT font = CreateFontW(-size, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             settings_.font_face.c_str());
    HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, settings_.text);
    DrawTextW(dc, text_.c_str(), -1, &client, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old_font);
    DeleteObject(font);
  }

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* self = reinterpret_cast<Tip*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
      self = static_cast<Tip*>(create->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
    switch (message) {
      case WM_PAINT: {
        PAINTSTRUCT paint = {};
        HDC dc = BeginPaint(hwnd, &paint);
        self->Paint(dc);
        EndPaint(hwnd, &paint);
        return 0;
      }
      case WM_ERASEBKGND:
        return 1;
      case WM_TIMER:
        if (wparam == kHideTimer) {
          self->Hide();
        } else if (wparam == kFocusTimer) {
          KillTimer(hwnd, kFocusTimer);
          CComPtr<ITfContext> context = self->pending_context_;
          self->pending_context_.Release();
          if (context && self->focus_callback_)
            try {
              self->focus_callback_(context, self->pending_ascii_mode_,
                                   self->pending_caps_lock_);
            } catch (...) {
              self->Hide();
            }
        }
        return 0;
      case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
      case WM_NCHITTEST:
        return HTTRANSPARENT;
      case WM_NCDESTROY:
        if (self->hwnd_ == hwnd) {
          self->pending_context_.Release();
          self->hwnd_ = nullptr;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
      default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
  }
};

}  // namespace nova_input_mode_tip
