#pragma once
// Windows GPU backend helper for nova-lm (compiled into rime.dll with /MT).
//
// Reads process environment via Win32 GetEnvironmentVariableW (NOT std::getenv)
// because rime.dll links a static CRT (/MT) and may be loaded before
// NovaServer.exe calls nova::gpu::ConfigureProcessBackend().
//
// Also writes concise backend status lines directly to
// %TEMP%\rime.nova\nova_ui.log so GPU selection / fallback events are always
// observable even without nova_lm/debug.on.
#ifdef _WIN32

#include <windows.h>
#include <ggml-backend.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

namespace nova_backend_win {

inline std::atomic<bool> g_gpu_runtime_failed{false};

inline void mark_gpu_failed() {
  g_gpu_runtime_failed.store(true, std::memory_order_release);
}

inline bool gpu_runtime_failed() {
  return g_gpu_runtime_failed.load(std::memory_order_acquire);
}

inline std::string wide_to_utf8(const std::wstring &w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                              nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), n, nullptr, nullptr);
  return out;
}

inline std::string get_env_utf8(const wchar_t *name) {
  DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
  if (need == 0) return {};
  std::wstring buf(need, L'\0');
  DWORD got = GetEnvironmentVariableW(name, buf.data(), need);
  if (got == 0 || got >= need) return {};
  buf.resize(got);
  return wide_to_utf8(buf);
}

inline std::string to_lower_ascii(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

inline void diag_log(const std::string &msg) {
  const DWORD saved = GetLastError();
  wchar_t dir[MAX_PATH] = {};
  ExpandEnvironmentStringsW(L"%TEMP%\\rime.nova", dir, MAX_PATH);
  CreateDirectoryW(dir, nullptr);
  std::wstring path = std::wstring(dir) + L"\\nova_ui.log";
  HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f != INVALID_HANDLE_VALUE) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t *base = wcsrchr(exe, L'\\');
    base = base ? base + 1 : exe;
    std::string proc = wide_to_utf8(base);
    char hdr[320];
    snprintf(hdr, sizeof(hdr),
             "I%04u%02u%02u %02u:%02u:%02u.%03u %5lu %s] ", t.wYear, t.wMonth,
             t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
             GetCurrentProcessId(), proc.c_str());
    std::string line = std::string(hdr) + msg + "\r\n";
    DWORD written = 0;
    WriteFile(f, line.data(), static_cast<DWORD>(line.size()), &written,
              nullptr);
    CloseHandle(f);
  }
  SetLastError(saved);
}

// Returns "cpu" (default), "vulkan", or "auto".
inline std::string effective_backend_mode() {
  std::string raw = get_env_utf8(L"NOVA_EFFECTIVE_BACKEND");
  if (raw.empty()) raw = get_env_utf8(L"NOVA_BACKEND");
  raw = to_lower_ascii(raw);
  if (raw == "vulkan" || raw == "auto") return raw;
  return "cpu";
}

// Decides whether a model load should attempt GPU on Windows.
inline bool want_gpu(bool is_general_bpe, bool is_reranker,
                     bool cfg_primary_gpu, bool cfg_reranker_gpu) {
  if (gpu_runtime_failed()) return false;
  const std::string mode = effective_backend_mode();
  if (mode == "cpu") return false;
  if (mode == "vulkan") return true;
  if (mode == "auto") {
    return is_reranker ? cfg_reranker_gpu : (cfg_primary_gpu && is_general_bpe);
  }
  return false;
}

// Plain C/SEH wrapper (no C++ objects with destructors in this function).
inline ggml_backend_reg_t guarded_ggml_backend_load(const char *dll_path,
                                                    int *out_seh_error) {
  if (out_seh_error) *out_seh_error = 0;
  ggml_backend_reg_t reg = nullptr;
  __try {
    reg = ggml_backend_load(dll_path);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    reg = nullptr;
    if (out_seh_error) *out_seh_error = 1;
  }
  return reg;
}

// Loads ggml-vulkan.dll (from NOVA_VULKAN_DLL or <backend_dir>\backends\vulkan\)
// and initializes the first registered IGPU or GPU device.
// Assumes GGML_VK_VISIBLE_DEVICES has already pinned the desired device when
// ConfigureProcessBackend() ran.
inline ggml_backend_t load_and_init_gpu_backend(const std::string &backend_dir,
                                                std::string *out_name) {
  if (gpu_runtime_failed()) return nullptr;
  std::string dll_path = get_env_utf8(L"NOVA_VULKAN_DLL");
  if (dll_path.empty() && !backend_dir.empty()) {
    std::error_code ec;
    std::filesystem::path p =
        std::filesystem::u8path(backend_dir) / L"backends" / L"vulkan" /
        L"ggml-vulkan.dll";
    if (std::filesystem::is_regular_file(p, ec)) {
      dll_path = wide_to_utf8(p.wstring());
    } else {
      ec.clear();
      std::filesystem::path p2 =
          std::filesystem::u8path(backend_dir) / L"ggml-vulkan.dll";
      if (std::filesystem::is_regular_file(p2, ec)) {
        dll_path = wide_to_utf8(p2.wstring());
      }
    }
  }

  ggml_backend_dev_t dev =
      ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU);
  if (!dev) dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
  if (!dev && !dll_path.empty()) {
    int seh_err = 0;
    // ggml v1.0.0 ggml_backend_load(const char*) constructs fs::path from
    // char*, which MSVC decodes using the active code page (ACP), not UTF-8.
    const std::string dll_acp = std::filesystem::u8path(dll_path).string();
    ggml_backend_reg_t reg =
        guarded_ggml_backend_load(dll_acp.c_str(), &seh_err);
    if (!reg || seh_err) {
      diag_log(std::string("nova_lm: ggml_backend_load failed") +
               (seh_err ? " (SEH)" : "") + " dll=" + dll_path);
      return nullptr;
    }
    dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU);
    if (!dev) dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
  }
  if (!dev) {
    diag_log("nova_lm: no Vulkan GPU/iGPU device registered; fallback=cpu");
    return nullptr;
  }

  try {
    ggml_backend_t be = ggml_backend_dev_init(dev, nullptr);
    if (!be) {
      diag_log("nova_lm: ggml_backend_dev_init returned null; fallback=cpu");
      return nullptr;
    }
    const char *dname = ggml_backend_dev_name(dev);
    const char *ddesc = ggml_backend_dev_description(dev);
    const char *dtype =
        ggml_backend_dev_type(dev) == GGML_BACKEND_DEVICE_TYPE_IGPU ? "iGPU"
                                                                    : "GPU";
    std::string label = (dname ? dname : "Vulkan");
    if (ddesc && ddesc[0]) {
      label += " (";
      label += ddesc;
      label += ")";
    }
    if (out_name) *out_name = label;
    diag_log(std::string("nova_lm: initialized ") + dtype + " backend=" +
             label);
    return be;
  } catch (const std::exception &e) {
    diag_log(std::string("nova_lm: GPU init exception: ") + e.what() +
             "; fallback=cpu");
    return nullptr;
  } catch (...) {
    diag_log("nova_lm: GPU init unknown exception; fallback=cpu");
    return nullptr;
  }
}

}  // namespace nova_backend_win

#endif  // _WIN32
