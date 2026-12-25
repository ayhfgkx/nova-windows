// Minimal benchmark & fallback verification harness for Nova Windows GPU backend.
// Build into C:\nova\bench\bench_gpu_backend.exe (see bench_gpu_backend.ps1).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <NovaGpuBackend.h>
#include "nova_backend_win.h"
#include "tree_lm.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <numeric>
#include <string>
#include <vector>

#pragma comment(lib, "psapi.lib")

static double pct(std::vector<double> v, double p) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  double idx = (p / 100.0) * static_cast<double>(v.size() - 1);
  size_t lo = static_cast<size_t>(std::floor(idx));
  size_t hi = std::min(lo + 1, v.size() - 1);
  double f = idx - static_cast<double>(lo);
  return v[lo] * (1.0 - f) + v[hi] * f;
}

static std::string json_escape(const std::string &s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  return out;
}

int wmain(int argc, wchar_t **argv) {
  std::string model_path =
      R"(C:\Program Files\Nova\nova-1.0.6.2\data\nova_lm\gpt2.gguf)";
  int threads = 4;
  int steps = 100;
  int branches = 16;
  int logp_per_step = 4;
  int wait_ms = 0;
  bool is_general_bpe = false;

  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    if (a == L"--model" && i + 1 < argc) {
      model_path = nova::gpu::detail::WideToUtf8(argv[++i]);
    } else if (a == L"--threads" && i + 1 < argc) {
      threads = _wtoi(argv[++i]);
    } else if (a == L"--steps" && i + 1 < argc) {
      steps = _wtoi(argv[++i]);
    } else if (a == L"--branches" && i + 1 < argc) {
      branches = _wtoi(argv[++i]);
    } else if (a == L"--logp-per-step" && i + 1 < argc) {
      logp_per_step = std::max(1, _wtoi(argv[++i]));
    } else if (a == L"--wait-ms" && i + 1 < argc) {
      wait_ms = _wtoi(argv[++i]);
    } else if (a == L"--general-bpe") {
      is_general_bpe = true;
    }
  }

  wchar_t exe_buf[MAX_PATH * 2] = {};
  GetModuleFileNameW(nullptr, exe_buf, MAX_PATH * 2);
  std::filesystem::path exe_dir = std::filesystem::path(exe_buf).parent_path();
  std::string exe_dir_u8 = nova::gpu::detail::WideToUtf8(exe_dir.wstring());

  auto cfg = nova::gpu::ConfigureProcessBackend(exe_dir);
  bool prefer_gpu =
      nova_backend_win::want_gpu(is_general_bpe, false, true, true);

  auto t_load0 = std::chrono::steady_clock::now();
  nova_lm::TreeLM lm;
  bool ok = lm.load(model_path, threads, 4096, exe_dir_u8, false, false, true,
                    prefer_gpu, true);
  double load_ms = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - t_load0)
                       .count();
  if (!ok) {
    fprintf(stderr, "ERROR: TreeLM::load failed for %s\n", model_path.c_str());
    return 2;
  }

  const int vocab = static_cast<int>(lm.tokens().size());
  int root_tok = 0;
  for (int i = 0; i < vocab; ++i) {
    if (lm.tokens()[i] == "[CLS]" || lm.tokens()[i] == "<s>" ||
        lm.tokens()[i] == "<|endoftext|>") {
      root_tok = i;
      break;
    }
  }

  // Deterministic pseudo-random candidate token IDs within valid vocabulary.
  std::vector<int> tok_pool;
  tok_pool.reserve(64);
  for (int i = 100; i < vocab && static_cast<int>(tok_pool.size()) < 64;
       i += std::max(1, vocab / 128)) {
    tok_pool.push_back(i);
  }
  if (tok_pool.empty()) tok_pool.push_back(0);

  // First flush measures cold/warm GPU shader pipeline compilation overhead.
  int root = lm.add(-1, root_tok);
  int seed = lm.add(root, tok_pool[0]);
  auto t_first0 = std::chrono::steady_clock::now();
  lm.flush();
  double first_flush_ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t_first0)
                              .count();
  double checksum = 0.0;
  int nan_count = 0;
  for (int b = 0; b < std::min(4, static_cast<int>(tok_pool.size())); ++b) {
    float lp = lm.logp(seed, tok_pool[b]);
    if (!std::isfinite(lp)) ++nan_count;
    else checksum += static_cast<double>(lp);
  }

  // Incremental keystroke loop: simulate 10-char sentences, each adding
  // `branches` candidate nodes off the active prefix and calling `logp()`
  // `logp_per_step` times across BOTH older prefix nodes and newly flushed nodes.
  std::vector<double> step_ms, flush_ms_vec, logp_ms_vec;
  step_ms.reserve(steps);
  flush_ms_vec.reserve(steps);
  logp_ms_vec.reserve(steps);
  const int sent_len = 10;
  int old_node = root;
  for (int s = 0; s < steps; ++s) {
    if (s % sent_len == 0) {
      lm.truncate(0);
      root = lm.add(-1, root_tok);
      lm.flush(true);
      old_node = root;
    }
    int parent = (s % sent_len == 0) ? root : seed;
    auto t0 = std::chrono::steady_clock::now();
    std::vector<int> added;
    added.reserve(branches);
    for (int b = 0; b < branches; ++b) {
      int tid = tok_pool[(s * 7 + b * 3) % tok_pool.size()];
      int nd = lm.add(parent, tid);
      if (nd >= 0) added.push_back(nd);
    }
    lm.flush();
    auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < logp_per_step; ++i) {
      // Mix older cached-prefix node and newly flushed nodes (matches bpe_v3).
      int qnode = (i % 2 == 0) ? old_node
                               : (added.empty() ? seed : added[i % added.size()]);
      int qtok = tok_pool[(s * 5 + i * 11) % tok_pool.size()];
      float lp = lm.logp(qnode, qtok);
      if (!std::isfinite(lp)) ++nan_count;
      else checksum += static_cast<double>(lp);
    }
    auto t2 = std::chrono::steady_clock::now();
    flush_ms_vec.push_back(
        std::chrono::duration<double, std::milli>(t1 - t0).count());
    logp_ms_vec.push_back(
        std::chrono::duration<double, std::milli>(t2 - t1).count());
    step_ms.push_back(
        std::chrono::duration<double, std::milli>(t2 - t0).count());
    if (!added.empty()) {
      if (s % sent_len == 1) old_node = seed;
      seed = added[0];
    }
  }

  double sum_ms = std::accumulate(step_ms.begin(), step_ms.end(), 0.0);
  double avg_ms = step_ms.empty() ? 0.0 : sum_ms / step_ms.size();
  double p50_ms = pct(step_ms, 50.0);
  double p90_ms = pct(step_ms, 90.0);
  double p99_ms = pct(step_ms, 99.0);
  double flush_p50_ms = pct(flush_ms_vec, 50.0);
  double logp_p50_ms = pct(logp_ms_vec, 50.0);

  PROCESS_MEMORY_COUNTERS_EX pmc = {};
  pmc.cb = sizeof(pmc);
  GetProcessMemoryInfo(GetCurrentProcess(),
                       reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc),
                       sizeof(pmc));
  double private_mb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
  double ws_mb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);

  bool vk1_loaded = GetModuleHandleW(L"vulkan-1.dll") != nullptr;
  bool ggml_vk_loaded = GetModuleHandleW(L"ggml-vulkan.dll") != nullptr;

  if (wait_ms > 0) {
    Sleep(static_cast<DWORD>(wait_ms));
  }

  printf(
      "{\"pid\":%lu,\"requested\":\"%s\",\"effective\":\"%s\","
      "\"fallback_reason\":\"%s\",\"prefer_gpu\":%s,"
      "\"selected_index\":%d,\"selected_name\":\"%s\","
      "\"selected_type\":\"%s\",\"lm_backend\":\"%s\",\"lm_is_gpu\":%s,"
      "\"arch\":\"%s\",\"quant\":\"%s\","
      "\"vulkan1_loaded\":%s,\"ggml_vulkan_loaded\":%s,"
      "\"load_ms\":%.2f,\"first_flush_ms\":%.2f,"
      "\"flush_p50_ms\":%.3f,\"logp_p50_ms\":%.3f,"
      "\"avg_ms\":%.3f,\"p50_ms\":%.3f,\"p90_ms\":%.3f,\"p99_ms\":%.3f,"
      "\"logp_per_step\":%d,\"private_mb\":%.2f,\"working_set_mb\":%.2f,"
      "\"weight_mb\":%.2f,\"kv_mb\":%.2f,"
      "\"checksum\":%.4f,\"nan_count\":%d}\n",
      GetCurrentProcessId(), json_escape(cfg.requested_mode).c_str(),
      json_escape(cfg.effective_mode).c_str(),
      json_escape(cfg.fallback_reason).c_str(), prefer_gpu ? "true" : "false",
      cfg.selected_device_index,
      json_escape(cfg.selected_device_name).c_str(),
      json_escape(cfg.selected_device_type).c_str(),
      json_escape(lm.backend_name()).c_str(), lm.is_gpu() ? "true" : "false",
      json_escape(lm.arch()).c_str(),
      json_escape(lm.main_quant_type_name()).c_str(),
      vk1_loaded ? "true" : "false", ggml_vk_loaded ? "true" : "false",
      load_ms, first_flush_ms, flush_p50_ms, logp_p50_ms, avg_ms, p50_ms,
      p90_ms, p99_ms, logp_per_step, private_mb,
      ws_mb, static_cast<double>(lm.weight_bytes()) / (1024.0 * 1024.0),
      static_cast<double>(lm.kv_bytes()) / (1024.0 * 1024.0), checksum,
      nan_count);
  fflush(stdout);
  return 0;
}
