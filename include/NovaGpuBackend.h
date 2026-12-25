#pragma once
// Optional Windows Vulkan GPU inference backend selector & pre-flight prober.
//
// Design goals:
//   - Header-only, zero Vulkan SDK header or import-library link dependency.
//   - Default mode is "cpu": never loads vulkan-1.dll or ggml-vulkan.dll.
//   - Never searches %APPDATA%\Nova or any plugin directory.
//   - Probe uses only vkCreateInstance / vkEnumeratePhysicalDevices /
//     vkGetPhysicalDeviceProperties (never vkCreateDevice) to avoid waking
//     hybrid-laptop discrete GPUs.
//   - Any missing DLL, missing driver, unsupported device, or load failure
//     logs a diagnostic line to %TEMP%\rime.nova\nova_ui.log and falls back
//     cleanly to CPU.
//   - Safe under /Zc:threadSafeInit- (no function-local non-trivial statics).

#include <windows.h>
#include <NovaDiagLog.h>
#include <NovaOptions.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace nova {
namespace gpu {

// Minimal Vulkan 1.0 C ABI declarations (no SDK header required).
struct VkDeviceInfo {
  uint32_t index = 0;
  uint32_t api_version = 0;
  uint32_t driver_version = 0;
  uint32_t vendor_id = 0;
  uint32_t device_id = 0;
  uint32_t device_type = 0;  // VkPhysicalDeviceType
  std::string name;
};

namespace detail {

using VkResult = int32_t;
using VkInstance = void*;
using VkPhysicalDevice = void*;

constexpr VkResult kVkSuccess = 0;
constexpr VkResult kVkIncomplete = 5;
constexpr uint32_t kVkStructureTypeApplicationInfo = 0;
constexpr uint32_t kVkStructureTypeInstanceCreateInfo = 1;
constexpr uint32_t kVkApiVersion10 = (1u << 22);

constexpr uint32_t kVkDeviceTypeOther = 0;
constexpr uint32_t kVkDeviceTypeIntegratedGpu = 1;
constexpr uint32_t kVkDeviceTypeDiscreteGpu = 2;
constexpr uint32_t kVkDeviceTypeVirtualGpu = 3;
constexpr uint32_t kVkDeviceTypeCpu = 4;

struct VkApplicationInfoMini {
  uint32_t sType;
  const void* pNext;
  const char* pApplicationName;
  uint32_t applicationVersion;
  const char* pEngineName;
  uint32_t engineVersion;
  uint32_t apiVersion;
};

struct VkInstanceCreateInfoMini {
  uint32_t sType;
  const void* pNext;
  uint32_t flags;
  const VkApplicationInfoMini* pApplicationInfo;
  uint32_t enabledLayerCount;
  const char* const* ppEnabledLayerNames;
  uint32_t enabledExtensionCount;
  const char* const* ppEnabledExtensionNames;
};

// Generous zeroed buffer so future VkPhysicalDeviceLimits growth never
// overflows.
struct alignas(16) VkPhysicalDevicePropertiesBuf {
  uint32_t apiVersion;
  uint32_t driverVersion;
  uint32_t vendorID;
  uint32_t deviceID;
  uint32_t deviceType;
  char deviceName[256];
  uint8_t pipelineCacheUUID[16];
  uint8_t padding[4096 - 292];
};

using PfnVoid = void(WINAPI*)();
using PfnVkGetInstanceProcAddr = PfnVoid(WINAPI*)(VkInstance, const char*);
using PfnVkCreateInstance = VkResult(WINAPI*)(const VkInstanceCreateInfoMini*,
                                              const void*,
                                              VkInstance*);
using PfnVkDestroyInstance = void(WINAPI*)(VkInstance, const void*);
using PfnVkEnumeratePhysicalDevices = VkResult(WINAPI*)(VkInstance,
                                                        uint32_t*,
                                                        VkPhysicalDevice*);
using PfnVkGetPhysicalDeviceProperties =
    void(WINAPI*)(VkPhysicalDevice, VkPhysicalDevicePropertiesBuf*);

inline std::string ToLowerAscii(std::string s) {
  for (char& c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

inline std::string WideToUtf8(const std::wstring& w) {
  if (w.empty())
    return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                              nullptr, 0, nullptr, nullptr);
  if (n <= 0)
    return {};
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), n, nullptr, nullptr);
  return out;
}

inline std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty())
    return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                              nullptr, 0);
  if (n <= 0)
    return {};
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                      out.data(), n);
  return out;
}

inline bool GetEnvUtf8(const wchar_t* name, std::string* out) {
  DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
  if (need == 0)
    return false;
  std::wstring buf(need, L'\0');
  DWORD got = GetEnvironmentVariableW(name, buf.data(), need);
  if (got == 0 || got >= need)
    return false;
  buf.resize(got);
  if (out)
    *out = WideToUtf8(buf);
  return true;
}

inline void SetEnvUtf8(const wchar_t* name, const std::string& value) {
  const std::wstring wval = Utf8ToWide(value);
  SetEnvironmentVariableW(name, value.empty() ? nullptr : wval.c_str());
  // Also update MSVC CRT getenv() table inside the same binary (and any
  // statically linked CRT copy won't hurt because ggml.dll uses Win32 or CRT).
  _wputenv_s(name, value.empty() ? L"" : wval.c_str());
}

inline std::filesystem::path ExeDir() {
  wchar_t path[MAX_PATH * 2] = {};
  DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(MAX_PATH * 2));
  if (n == 0 || n >= MAX_PATH * 2)
    return {};
  return std::filesystem::path(std::wstring(path, n)).parent_path();
}

inline const char* DeviceTypeLabel(uint32_t t) {
  switch (t) {
    case kVkDeviceTypeIntegratedGpu:
      return "iGPU";
    case kVkDeviceTypeDiscreteGpu:
      return "dGPU";
    case kVkDeviceTypeVirtualGpu:
      return "vGPU";
    case kVkDeviceTypeCpu:
      return "CPU";
    default:
      return "other";
  }
}

inline const wchar_t* DeviceTypeLabelZh(uint32_t t) {
  switch (t) {
    case kVkDeviceTypeIntegratedGpu:
      return L"核显";
    case kVkDeviceTypeDiscreteGpu:
      return L"独显";
    case kVkDeviceTypeVirtualGpu:
      return L"虚拟GPU";
    case kVkDeviceTypeCpu:
      return L"软渲染";
    default:
      return L"其他";
  }
}

inline std::string FormatApiVersion(uint32_t v) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%u.%u.%u", (v >> 22) & 0x7fu, (v >> 12) & 0x3ffu,
           v & 0xfffu);
  return buf;
}

inline void LogMsg(const std::string& msg) {
#ifndef NOVA_GPU_NO_DIAG_LOG
  nova_diag::Write(msg);
#else
  (void)msg;
#endif
}

inline bool TryParseNonNegativeInt(const std::string& s, uint32_t* out) {
  if (s.empty())
    return false;
  uint64_t val = 0;
  for (char c : s) {
    if (c < '0' || c > '9')
      return false;
    val = val * 10 + static_cast<uint64_t>(c - '0');
    if (val > 0xffffffffull)
      return false;
  }
  if (out)
    *out = static_cast<uint32_t>(val);
  return true;
}

#ifdef _WIN64
// Plain C/SEH helper (no C++ objects with destructors in this function).
inline int GuardedGgmlVulkanPreload(const wchar_t* ggml_dll_path,
                                    const char* vulkan_dll_utf8,
                                    size_t* out_dev_count) {
  if (out_dev_count)
    *out_dev_count = 0;
  using LoadFn = void* (*)(const char*);
  using DevCountFn = size_t (*)(void*);
  using UnloadFn = void (*)(void*);

  HMODULE ggml =
      LoadLibraryExW(ggml_dll_path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!ggml)
    return 1;  // ggml.dll load failed

  auto load_fn =
      reinterpret_cast<LoadFn>(GetProcAddress(ggml, "ggml_backend_load"));
  auto unload_fn =
      reinterpret_cast<UnloadFn>(GetProcAddress(ggml, "ggml_backend_unload"));
  // ggml_backend_reg_dev_count is exported by ggml-base.dll in ggml v1.0.0.
  HMODULE ggml_base = GetModuleHandleW(L"ggml-base.dll");
  auto count_fn = ggml_base ? reinterpret_cast<DevCountFn>(GetProcAddress(
                                  ggml_base, "ggml_backend_reg_dev_count"))
                            : nullptr;
  if (!load_fn || !count_fn)
    return 2;  // missing symbols

  int rc = 0;
  __try {
    void* reg = load_fn(vulkan_dll_utf8);
    if (!reg) {
      rc = 3;  // ggml_backend_load returned null
    } else {
      size_t n = count_fn(reg);
      if (out_dev_count)
        *out_dev_count = n;
      if (n == 0) {
        if (unload_fn)
          unload_fn(reg);
        rc = 4;  // zero Vulkan devices registered
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    rc = 5;  // SEH exception inside Vulkan driver / backend DLL
  }
  return rc;
}
#endif

inline std::string NormalizeMode(const std::string& raw) {
  const std::string lo = ToLowerAscii(raw);
  if (lo == "vulkan" || lo == "auto")
    return lo;
  return "cpu";
}

}  // namespace detail

inline std::filesystem::path FindVulkanBackendDll(
    const std::filesystem::path& install_dir = {}) {
  const auto base = install_dir.empty() ? detail::ExeDir() : install_dir;
  if (base.empty())
    return {};
  std::error_code ec;
  const auto preferred = base / L"backends" / L"vulkan" / L"ggml-vulkan.dll";
  if (std::filesystem::is_regular_file(preferred, ec))
    return preferred;
  ec.clear();
  const auto fallback = base / L"ggml-vulkan.dll";
  if (std::filesystem::is_regular_file(fallback, ec))
    return fallback;
  return {};
}

// Lightweight Vulkan physical-device enumeration (no vkCreateDevice call).
inline std::vector<VkDeviceInfo> ProbeVulkanDevices(
    std::string* out_error = nullptr) {
  std::vector<VkDeviceInfo> result;
  HMODULE vk = LoadLibraryW(L"vulkan-1.dll");
  if (!vk) {
    if (out_error)
      *out_error = "vulkan-1.dll not found";
    return result;
  }

  auto get_proc = reinterpret_cast<detail::PfnVkGetInstanceProcAddr>(
      GetProcAddress(vk, "vkGetInstanceProcAddr"));
  if (!get_proc) {
    if (out_error)
      *out_error = "vkGetInstanceProcAddr missing";
    FreeLibrary(vk);
    return result;
  }

  auto create_inst = reinterpret_cast<detail::PfnVkCreateInstance>(
      get_proc(nullptr, "vkCreateInstance"));
  if (!create_inst) {
    if (out_error)
      *out_error = "vkCreateInstance missing";
    FreeLibrary(vk);
    return result;
  }

  detail::VkApplicationInfoMini app = {};
  app.sType = detail::kVkStructureTypeApplicationInfo;
  app.pApplicationName = "NovaIMEProbe";
  app.applicationVersion = 1;
  app.pEngineName = "NovaIME";
  app.engineVersion = 1;
  app.apiVersion = detail::kVkApiVersion10;

  detail::VkInstanceCreateInfoMini ci = {};
  ci.sType = detail::kVkStructureTypeInstanceCreateInfo;
  ci.pApplicationInfo = &app;

  detail::VkInstance inst = nullptr;
  detail::VkResult vr = create_inst(&ci, nullptr, &inst);
  if (vr != detail::kVkSuccess || !inst) {
    if (out_error)
      *out_error = "vkCreateInstance failed rc=" + std::to_string(vr);
    FreeLibrary(vk);
    return result;
  }

  auto destroy_inst = reinterpret_cast<detail::PfnVkDestroyInstance>(
      get_proc(inst, "vkDestroyInstance"));
  auto enum_devs = reinterpret_cast<detail::PfnVkEnumeratePhysicalDevices>(
      get_proc(inst, "vkEnumeratePhysicalDevices"));
  auto get_props = reinterpret_cast<detail::PfnVkGetPhysicalDeviceProperties>(
      get_proc(inst, "vkGetPhysicalDeviceProperties"));

  if (enum_devs && get_props) {
    uint32_t count = 0;
    vr = enum_devs(inst, &count, nullptr);
    if ((vr == detail::kVkSuccess || vr == detail::kVkIncomplete) &&
        count > 0 && count <= 64) {
      std::vector<detail::VkPhysicalDevice> devs(count, nullptr);
      vr = enum_devs(inst, &count, devs.data());
      if (vr == detail::kVkSuccess || vr == detail::kVkIncomplete) {
        result.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
          if (!devs[i])
            continue;
          detail::VkPhysicalDevicePropertiesBuf props = {};
          get_props(devs[i], &props);
          props.deviceName[sizeof(props.deviceName) - 1] = '\0';
          VkDeviceInfo info;
          info.index = i;
          info.api_version = props.apiVersion;
          info.driver_version = props.driverVersion;
          info.vendor_id = props.vendorID;
          info.device_id = props.deviceID;
          info.device_type = props.deviceType;
          info.name = props.deviceName;
          result.push_back(std::move(info));
        }
      }
    } else if (vr != detail::kVkSuccess && out_error) {
      *out_error = "vkEnumeratePhysicalDevices failed rc=" + std::to_string(vr);
    }
  } else if (out_error) {
    *out_error = "Vulkan device query entrypoints missing";
  }

  if (destroy_inst)
    destroy_inst(inst, nullptr);
  FreeLibrary(vk);
  return result;
}

// Select an eligible physical device (never CPU software rasterizer).
inline int SelectVulkanDevice(const std::vector<VkDeviceInfo>& devices,
                              const std::string& policy_raw) {
  if (devices.empty())
    return -1;
  const std::string policy =
      detail::ToLowerAscii(policy_raw.empty() ? "igpu" : policy_raw);

  // Explicit numeric index.
  uint32_t wanted_idx = 0;
  if (detail::TryParseNonNegativeInt(policy, &wanted_idx)) {
    for (const auto& d : devices) {
      if (d.index == wanted_idx && d.device_type != detail::kVkDeviceTypeCpu)
        return static_cast<int>(d.index);
    }
    return -1;
  }

  if (policy == "igpu" || policy == "igpu-only") {
    for (const auto& d : devices)
      if (d.device_type == detail::kVkDeviceTypeIntegratedGpu)
        return static_cast<int>(d.index);
    if (policy == "igpu-only")
      return -1;
    for (const auto& d : devices)
      if (d.device_type == detail::kVkDeviceTypeDiscreteGpu)
        return static_cast<int>(d.index);
    return -1;
  }

  if (policy == "dgpu") {
    for (const auto& d : devices)
      if (d.device_type == detail::kVkDeviceTypeDiscreteGpu)
        return static_cast<int>(d.index);
    for (const auto& d : devices)
      if (d.device_type == detail::kVkDeviceTypeIntegratedGpu)
        return static_cast<int>(d.index);
    return -1;
  }

  // Case-insensitive substring match against device name.
  for (const auto& d : devices) {
    if (d.device_type == detail::kVkDeviceTypeCpu)
      continue;
    if (detail::ToLowerAscii(d.name).find(policy) != std::string::npos)
      return static_cast<int>(d.index);
  }
  return -1;
}

struct BackendConfigResult {
  std::string requested_mode = "cpu";
  std::string effective_mode = "cpu";
  std::string source = "default";
  std::string device_policy = "igpu";
  int selected_device_index = -1;
  std::string selected_device_name;
  std::string selected_device_type;
  std::string vulkan_dll_path;
  std::string fallback_reason;
  std::vector<VkDeviceInfo> detected_devices;
};

// Call once in NovaServer.exe before rime_api->initialize().
inline BackendConfigResult ConfigureProcessBackend(
    const std::filesystem::path& install_dir = {}) {
  BackendConfigResult res;

  std::string env_mode;
  if (detail::GetEnvUtf8(L"NOVA_BACKEND", &env_mode) && !env_mode.empty()) {
    res.requested_mode = detail::NormalizeMode(env_mode);
    res.source = "env:NOVA_BACKEND";
  } else {
    const std::wstring reg_mode = nova::inference_backend();
    res.requested_mode = detail::NormalizeMode(detail::WideToUtf8(reg_mode));
    res.source =
        (res.requested_mode == "cpu") ? "default/reg" : "reg:NovaBackend";
  }

  std::string env_dev;
  if (detail::GetEnvUtf8(L"NOVA_GPU_DEVICE", &env_dev) && !env_dev.empty()) {
    res.device_policy = env_dev;
  } else {
    res.device_policy = detail::WideToUtf8(nova::gpu_device());
  }

  auto apply_cpu = [&](const std::string& reason) {
    res.effective_mode = "cpu";
    res.fallback_reason = reason;
    detail::SetEnvUtf8(L"NOVA_EFFECTIVE_BACKEND", "cpu");
    detail::SetEnvUtf8(L"NOVA_VULKAN_DLL", "");
  };

  if (res.requested_mode == "cpu") {
    apply_cpu("");
    detail::LogMsg("gpu_backend: mode=cpu effective=cpu source=" + res.source);
    return res;
  }

  const auto base_dir = install_dir.empty() ? detail::ExeDir() : install_dir;
  const auto vk_dll = FindVulkanBackendDll(base_dir);
  if (vk_dll.empty()) {
    apply_cpu("missing_dll");
    detail::LogMsg("gpu_backend: mode=" + res.requested_mode +
                   " fallback=cpu reason=missing_dll source=" + res.source);
    return res;
  }

  std::string probe_err;
  res.detected_devices = ProbeVulkanDevices(&probe_err);
  if (res.detected_devices.empty()) {
    apply_cpu(probe_err.empty() ? "no_vulkan_devices" : probe_err);
    detail::LogMsg("gpu_backend: mode=" + res.requested_mode +
                   " fallback=cpu reason=" + res.fallback_reason);
    return res;
  }

  std::string dev_list;
  for (const auto& d : res.detected_devices) {
    if (!dev_list.empty())
      dev_list += "; ";
    dev_list += "[" + std::to_string(d.index) + "] " + d.name +
                " type=" + detail::DeviceTypeLabel(d.device_type) +
                " api=" + detail::FormatApiVersion(d.api_version);
  }
  detail::LogMsg("gpu_backend: detected=" + dev_list);

  const int chosen =
      SelectVulkanDevice(res.detected_devices, res.device_policy);
  if (chosen < 0) {
    apply_cpu("no_eligible_device(policy=" + res.device_policy + ")");
    detail::LogMsg("gpu_backend: mode=" + res.requested_mode +
                   " fallback=cpu reason=" + res.fallback_reason);
    return res;
  }

  res.selected_device_index = chosen;
  for (const auto& d : res.detected_devices) {
    if (static_cast<int>(d.index) == chosen) {
      res.selected_device_name = d.name;
      res.selected_device_type = detail::DeviceTypeLabel(d.device_type);
      break;
    }
  }

  // Restrict ggml-vulkan to the single chosen GPU before loading the DLL so it
  // never creates a Vulkan device on an unwanted dGPU.
  std::string existing_vis;
  if (!detail::GetEnvUtf8(L"GGML_VK_VISIBLE_DEVICES", &existing_vis) ||
      existing_vis.empty()) {
    detail::SetEnvUtf8(L"GGML_VK_VISIBLE_DEVICES", std::to_string(chosen));
  }

  const std::string vk_dll_utf8 = detail::WideToUtf8(vk_dll.wstring());
  // ggml v1.0.0 ggml_backend_load(const char*) constructs fs::path from char*,
  // which MSVC decodes using the active code page (ACP), not UTF-8.
  const std::string vk_dll_acp = vk_dll.string();
#ifdef _WIN64
  // In explicit "vulkan" mode, eagerly pre-validate and load ggml-vulkan.dll
  // under SEH so bad drivers fail cleanly to CPU at startup. In "auto" mode,
  // defer DLL loading until a large general-BPE or reranker model requests GPU.
  if (res.requested_mode == "vulkan") {
    const auto ggml_dll = base_dir / L"ggml.dll";
    std::error_code ec;
    if (std::filesystem::is_regular_file(ggml_dll, ec)) {
      size_t reg_devs = 0;
      const int rc = detail::GuardedGgmlVulkanPreload(
          ggml_dll.c_str(), vk_dll_acp.c_str(), &reg_devs);
      if (rc != 0) {
        apply_cpu("preload_failed_rc=" + std::to_string(rc));
        detail::LogMsg("gpu_backend: mode=" + res.requested_mode +
                       " fallback=cpu reason=" + res.fallback_reason);
        return res;
      }
    }
  }
#endif

  res.effective_mode = res.requested_mode;
  res.vulkan_dll_path = vk_dll_utf8;
  detail::SetEnvUtf8(L"NOVA_EFFECTIVE_BACKEND", res.effective_mode);
  detail::SetEnvUtf8(L"NOVA_VULKAN_DLL", vk_dll_utf8);

  detail::LogMsg("gpu_backend: mode=" + res.requested_mode +
                 " effective=" + res.effective_mode + " source=" + res.source +
                 " policy=" + res.device_policy + " device=[" +
                 std::to_string(res.selected_device_index) + "] " +
                 res.selected_device_name + " (" + res.selected_device_type +
                 ") dll=" + detail::WideToUtf8(vk_dll.filename().wstring()));
  return res;
}

}  // namespace gpu
}  // namespace nova
