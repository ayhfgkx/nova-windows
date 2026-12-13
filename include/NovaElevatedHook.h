#pragma once

#include <windows.h>

// 高权限钩子与 TSF 之间的最小状态共享：只走 HKCU 的 DWORD/QWORD，不用管道、
// 不用鉴权、不留常驻服务。TSF 每次刷新钩子状态时写一次；助手按固定间隔读。
namespace nova {
namespace elevated {

constexpr const wchar_t* kArmed = L"NovaElevatedArmed";
constexpr const wchar_t* kModifier = L"NovaElevatedModifier";
constexpr const wchar_t* kScope = L"NovaElevatedScope";
constexpr const wchar_t* kMask = L"NovaElevatedMask";
constexpr const wchar_t* kWindow = L"NovaElevatedWindow";
constexpr const wchar_t* kStop = L"NovaElevatedStop";

struct State {
  unsigned armed = 0;
  unsigned modifier = 0;  // 4=Ctrl, 8=Alt
  unsigned scope = 0;     // 0=仅命中字母, 1=全部字母
  unsigned mask = 0;      // 26 位候选字母
  unsigned long long window = 0;
};

inline bool ReadValue(const wchar_t* name, DWORD type_wanted, void* buffer,
                      DWORD size) {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Nova", 0, KEY_QUERY_VALUE,
                    &key) != ERROR_SUCCESS)
    return false;
  DWORD type = 0;
  DWORD bytes = size;
  const LSTATUS status =
      RegQueryValueExW(key, name, nullptr, &type,
                       reinterpret_cast<LPBYTE>(buffer), &bytes);
  RegCloseKey(key);
  return status == ERROR_SUCCESS && type == type_wanted && bytes == size;
}

inline bool WriteValue(const wchar_t* name, DWORD type, const void* buffer,
                       DWORD size) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Nova", 0, nullptr, 0,
                      KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
    return false;
  const LSTATUS status = RegSetValueExW(
      key, name, 0, type, reinterpret_cast<const BYTE*>(buffer), size);
  RegCloseKey(key);
  return status == ERROR_SUCCESS;
}

inline bool ReadDword(const wchar_t* name, unsigned& out) {
  unsigned value = 0;
  if (!ReadValue(name, REG_DWORD, &value, sizeof(value)))
    return false;
  out = value;
  return true;
}

inline bool ReadQword(const wchar_t* name, unsigned long long& out) {
  unsigned long long value = 0;
  if (!ReadValue(name, REG_QWORD, &value, sizeof(value)))
    return false;
  out = value;
  return true;
}

inline void WriteDword(const wchar_t* name, unsigned value) {
  WriteValue(name, REG_DWORD, &value, sizeof(value));
}

inline void WriteQword(const wchar_t* name, unsigned long long value) {
  WriteValue(name, REG_QWORD, &value, sizeof(value));
}

// 助手只接受可识别取值：非法输入一律当作未武装 / 不动作。
inline State ReadState() {
  State state;
  unsigned value = 0;
  if (ReadDword(kArmed, value) && value <= 1)
    state.armed = value;
  if (ReadDword(kModifier, value) && (value == 4 || value == 8))
    state.modifier = value;
  if (ReadDword(kScope, value) && value <= 1)
    state.scope = value;
  if (ReadDword(kMask, value) && (value & ~((1u << 26) - 1)) == 0)
    state.mask = value;
  unsigned long long handle = 0;
  if (ReadQword(kWindow, handle))
    state.window = handle;
  return state;
}

inline void WriteState(unsigned armed, unsigned modifier, unsigned scope,
                       unsigned mask, unsigned long long window) {
  WriteDword(kArmed, armed);
  WriteDword(kModifier, modifier);
  WriteDword(kScope, scope);
  WriteDword(kMask, mask);
  WriteQword(kWindow, window);
}

inline void RequestStop() { WriteDword(kStop, 1); }
inline void ClearStop() { WriteDword(kStop, 0); }

inline bool ReadStop() {
  unsigned value = 0;
  return ReadDword(kStop, value) && value != 0;
}

}  // namespace elevated
}  // namespace nova
