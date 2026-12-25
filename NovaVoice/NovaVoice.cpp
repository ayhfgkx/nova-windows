// NovaVoice.exe: standalone offline voice dictation helper for Nova Windows IME.
// Zero network, zero audio/ONNX in NovaServer.exe / weasel*.dll.
// Architecture mirrors macOS NovaVoice.app:
//   - Hold hotkey (default Right Alt; configurable Right Ctrl) to speak, release to commit, Esc to cancel.
//   - WASAPI shared-mode mic capture + 16 kHz linear resampler + 400 ms pause / 8-10 s PhraseSplitter.
//   - Spawns NovaVoiceEngine.exe via anonymous binary pipes (same C++17 dual-ASR + TreeLM + Polish engine).
//   - Reads %APPDATA%\Nova\nova_learned.txt (read-only) for dynamic 3-8 hotword retrieval.
//   - Non-activating 5-bar teal waveform floating HUD pill at bottom-center of active monitor.
//   - Commits final UTF-16 text into the focused window via SendInput(KEYEVENTF_UNICODE).

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "json_mini.h"

namespace nova_voice {

inline std::vector<uint32_t> utf8_decode(const std::string &s) {
  std::vector<uint32_t> out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp = 0;
    if (c < 0x80) { cp = c; i += 1; }
    else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
      cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F); i += 2;
    } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
      cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
           (static_cast<unsigned char>(s[i + 2]) & 0x3F); i += 3;
    } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
      cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
           ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
           (static_cast<unsigned char>(s[i + 3]) & 0x3F); i += 4;
    } else { ++i; continue; }
    out.push_back(cp);
  }
  return out;
}

inline std::string utf8_encode(const std::vector<uint32_t> &cps, size_t start = 0, size_t count = std::string::npos) {
  std::string out;
  size_t end = (count == std::string::npos) ? cps.size() : (std::min)(cps.size(), start + count);
  for (size_t i = start; i < end; ++i) {
    uint32_t cp = cps[i];
    if (cp < 0x80) out.push_back(static_cast<char>(cp));
    else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  return out;
}

}  // namespace nova_voice

namespace fs = std::filesystem;
using nova_voice::Json;

namespace {

constexpr UINT kMsgStart = WM_APP + 101;
constexpr UINT kMsgStop = WM_APP + 102;
constexpr UINT kMsgCancel = WM_APP + 103;
constexpr UINT kMsgHudUpdate = WM_APP + 104;
constexpr UINT kMsgHudHide = WM_APP + 105;
constexpr UINT kTimerIdle = 1;
constexpr UINT kTimerHud = 2;

std::string wide_to_utf8(const std::wstring &w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring utf8_to_wide(const std::string &s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

DWORD reg_dword(const wchar_t *name, DWORD def) {
  DWORD v = 0, sz = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Nova", name, RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS) {
    return v;
  }
  return def;
}

std::wstring reg_str(const wchar_t *name, const wchar_t *def) {
  wchar_t buf[64] = {0};
  DWORD sz = sizeof(buf);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Nova", name, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) {
    return buf;
  }
  return def;
}

fs::path appdata_nova() {
  PWSTR p = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p)) && p) {
    out = fs::path(p) / L"Nova";
    CoTaskMemFree(p);
  }
  return out;
}

fs::path exe_dir() {
  wchar_t buf[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, buf, MAX_PATH);
  return fs::path(buf).parent_path();
}

// Read-only loader for %APPDATA%\Nova\nova_learned.txt (matches macOS LearnedVocab.swift).
std::string load_learned_vocab(const fs::path &user_dir, size_t limit = 256) {
  std::ifstream f(user_dir / L"nova_learned.txt");
  if (!f) return "";
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (!line.empty()) lines.push_back(std::move(line));
  }
  std::unordered_set<std::string> seen;
  std::string result;
  size_t count = 0;
  for (auto it = lines.rbegin(); it != lines.rend() && count < limit; ++it) {
    auto t1 = it->find('\t');
    if (t1 == std::string::npos) continue;
    auto t2 = it->find('\t', t1 + 1);
    std::string word = (t2 == std::string::npos) ? it->substr(t1 + 1) : it->substr(t1 + 1, t2 - t1 - 1);
    // Check rejected column (4th column == "1")
    if (t2 != std::string::npos) {
      auto t3 = it->find('\t', t2 + 1);
      if (t3 != std::string::npos) {
        auto t4 = it->find('\t', t3 + 1);
        std::string rej = (t4 == std::string::npos) ? it->substr(t3 + 1) : it->substr(t3 + 1, t4 - t3 - 1);
        if (rej == "1") continue;
      }
    }
    // Keep 2..6 CJK char words (each 3-byte UTF-8 CJK char: 0xE4..0xE9)
    if (word.size() < 6 || word.size() > 18 || word.size() % 3 != 0) continue;
    bool all_cjk = true;
    for (size_t i = 0; i < word.size(); i += 3) {
      unsigned char b0 = static_cast<unsigned char>(word[i]);
      if (b0 < 0xE4 || b0 > 0xE9) { all_cjk = false; break; }
    }
    if (!all_cjk || !seen.insert(word).second) continue;
    if (!result.empty()) result.push_back(' ');
    result += word;
    ++count;
  }
  return result;
}

// Linear resampler to 16 kHz mono float32
std::vector<float> resample_to_16k(const std::vector<float> &in, int src_rate) {
  if (in.empty() || src_rate <= 0 || src_rate == 16000) return in;
  const double ratio = static_cast<double>(src_rate) / 16000.0;
  const size_t out_n = static_cast<size_t>(std::floor(in.size() / ratio));
  std::vector<float> out(out_n);
  for (size_t i = 0; i < out_n; ++i) {
    double pos = i * ratio;
    size_t idx = static_cast<size_t>(pos);
    double frac = pos - idx;
    float a = in[idx];
    float b = (idx + 1 < in.size()) ? in[idx + 1] : a;
    out[i] = static_cast<float>(a + (b - a) * frac);
  }
  return out;
}

// Same 400ms pause / 8-10s quiet-frame segmentation as macOS PhraseSplitter
struct PhraseSplitter {
  std::vector<float> pending;
  int rate = 0;
  size_t cursor = 0;
  int quiet = 0;
  float minimum = 1e30f;
  size_t boundary = 0;

  void reset() { pending.clear(); rate = 0; cursor = 0; quiet = 0; minimum = 1e30f; boundary = 0; }

  std::vector<std::vector<float>> push(const float *samples, size_t n, int sr) {
    std::vector<std::vector<float>> ready;
    if (sr < 8000 || sr > 192000) return ready;
    if (rate != 0 && rate != sr) return ready;
    rate = sr;
    pending.insert(pending.end(), samples, samples + n);
    const size_t frame = static_cast<size_t>(sr / 50);
    while (cursor + frame <= pending.size()) {
      const size_t end = cursor + frame;
      float sum = 0.0f;
      for (size_t i = cursor; i < end; ++i) sum += pending[i] * pending[i];
      const float energy = sum / static_cast<float>(frame);
      quiet = (energy < 0.000016f) ? (quiet + 1) : 0;
      cursor = end;
      if (cursor >= 400 * frame && energy <= minimum) {
        minimum = energy;
        boundary = cursor - frame / 2;
      }
      const bool paused = (cursor >= 150 * frame && quiet >= 20);
      if (!paused && cursor < 500 * frame) continue;
      const size_t cut = paused ? (cursor - 10 * frame) : std::min(boundary, cursor - 10 * frame);
      ready.push_back(resample_to_16k(std::vector<float>(pending.begin(), pending.begin() + cut), sr));
      pending.erase(pending.begin(), pending.begin() + cut);
      cursor = 0; quiet = 0; minimum = 1e30f; boundary = 0;
    }
    return ready;
  }

  std::vector<float> flush() {
    if (pending.empty() || rate <= 0) { reset(); return {}; }
    auto out = resample_to_16k(pending, rate);
    reset();
    return out;
  }
};

// Pipe client for NovaVoiceEngine.exe
class EngineProcess {
 public:
  ~EngineProcess() { stop(); }

  void stop() {
    std::lock_guard<std::mutex> lk(mu_);
    if (in_wr_) { CloseHandle(in_wr_); in_wr_ = nullptr; }
    if (out_rd_) { CloseHandle(out_rd_); out_rd_ = nullptr; }
    if (proc_) { TerminateProcess(proc_, 0); CloseHandle(proc_); proc_ = nullptr; }
  }

  bool has_models() const {
    auto m = models_dir();
    return fs::is_regular_file(m / L"model.int8.onnx") &&
           fs::is_regular_file(m / L"tokens.txt") &&
           fs::is_regular_file(m / L"silero_vad.onnx");
  }

  bool request(const Json &hdr, const float *pcm, size_t n, Json &out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!ensure_started()) return false;
    std::string line = hdr.dump();
    line.push_back('\n');
    if (!write_all(line.data(), line.size())) { stop_unlocked(); return false; }
    if (pcm && n > 0 && !write_all(pcm, n * sizeof(float))) { stop_unlocked(); return false; }
    std::string resp;
    if (!read_line(resp)) { stop_unlocked(); return false; }
    try {
      out = Json::parse(resp);
      return true;
    } catch (...) {
      return false;
    }
  }

 private:
  fs::path models_dir() const {
    wchar_t env[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"NOVA_VOICE_MODELS_DIR", env, MAX_PATH) > 0) return fs::path(env);
    return appdata_nova() / L"plugins" / L"nova-voice-pack";
  }

  void stop_unlocked() {
    if (in_wr_) { CloseHandle(in_wr_); in_wr_ = nullptr; }
    if (out_rd_) { CloseHandle(out_rd_); out_rd_ = nullptr; }
    if (proc_) { TerminateProcess(proc_, 0); CloseHandle(proc_); proc_ = nullptr; }
  }

  bool ensure_started() {
    if (proc_ && WaitForSingleObject(proc_, 0) == WAIT_TIMEOUT) return true;
    stop_unlocked();
    if (!has_models()) return false;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_rd = nullptr, out_wr = nullptr;
    if (!CreatePipe(&in_rd, &in_wr_, &sa, 0)) return false;
    if (!CreatePipe(&out_rd_, &out_wr, &sa, 0)) { CloseHandle(in_rd); stop_unlocked(); return false; }
    SetHandleInformation(in_wr_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_rd_, HANDLE_FLAG_INHERIT, 0);

    auto dir = exe_dir();
    auto udir = appdata_nova();
    auto mdir = models_dir();
    auto lm_large = udir / L"plugins" / L"nova-1-large" / L"model.gguf";
    auto lm_ultra = udir / L"plugins" / L"nova-1-ultra" / L"model.gguf";
    auto charmap = dir / L"data" / L"nova_lm" / L"charmap.tsv";

    std::wstring cmd = L"\"" + (dir / L"NovaVoiceEngine.exe").wstring() + L"\"";
    cmd += L" --models-dir \"" + mdir.wstring() + L"\"";
    cmd += L" --ggml-backends \"" + dir.wstring() + L"\"";
    cmd += L" --charmap \"" + charmap.wstring() + L"\"";
    cmd += L" --lm-large \"" + lm_large.wstring() + L"\"";
    cmd += L" --lm-ultra \"" + lm_ultra.wstring() + L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = in_rd;
    si.hStdOutput = out_wr;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
    CloseHandle(in_rd);
    CloseHandle(out_wr);
    if (!ok) { stop_unlocked(); return false; }
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;

    std::string ready_line;
    if (!read_line(ready_line)) { stop_unlocked(); return false; }
    try {
      auto j = Json::parse(ready_line);
      if (!j.get_bool("ready", false)) { stop_unlocked(); return false; }
    } catch (...) { stop_unlocked(); return false; }
    return true;
  }

  bool write_all(const void *buf, size_t len) {
    const char *p = static_cast<const char *>(buf);
    size_t sent = 0;
    while (sent < len) {
      DWORD w = 0;
      if (!WriteFile(in_wr_, p + sent, static_cast<DWORD>(std::min<size_t>(len - sent, 65536)), &w, nullptr) || w == 0) {
        return false;
      }
      sent += w;
    }
    return true;
  }

  bool read_line(std::string &out) {
    out.clear();
    char ch = 0;
    DWORD r = 0;
    while (ReadFile(out_rd_, &ch, 1, &r, nullptr) && r == 1) {
      if (ch == '\n') return true;
      out.push_back(ch);
      if (out.size() > 4 * 1024 * 1024) return false;
    }
    return false;
  }

  std::mutex mu_;
  HANDLE proc_ = nullptr;
  HANDLE in_wr_ = nullptr;
  HANDLE out_rd_ = nullptr;
};

// Commit UTF-16 text into the currently focused application
void commit_unicode_text(const std::wstring &text) {
  if (text.empty()) return;
  std::vector<INPUT> inputs;
  inputs.reserve(text.size() * 2);
  for (wchar_t ch : text) {
    INPUT down{};
    down.type = INPUT_KEYBOARD;
    down.ki.wScan = ch;
    down.ki.dwFlags = KEYEVENTF_UNICODE;
    INPUT up = down;
    up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    inputs.push_back(down);
    inputs.push_back(up);
  }
  SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

// Global app state
HWND g_hwnd = nullptr;
HHOOK g_hook = nullptr;
EngineProcess g_engine;
std::atomic<bool> g_recording{false};
std::atomic<bool> g_cancelled{false};
std::atomic<float> g_level{0.0f};
std::atomic<bool> g_processing{false};
std::atomic<bool> g_error{false};
std::mutex g_hud_mu;
std::wstring g_hud_status = L"正在听写…（松开上屏，Esc 取消）";
std::wstring g_hud_preview;
std::thread g_worker;

void set_hud(const std::wstring &status, const std::wstring &preview, bool proc, bool err) {
  {
    std::lock_guard<std::mutex> lk(g_hud_mu);
    g_hud_status = status;
    g_hud_preview = preview;
  }
  g_processing.store(proc);
  g_error.store(err);
  if (g_hwnd) PostMessageW(g_hwnd, kMsgHudUpdate, 0, 0);
}

void run_recording_session() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool use_learned = reg_dword(L"NovaVoiceUseLearned", 1) != 0;
  const bool polish = reg_dword(L"NovaVoicePolish", 1) != 0;
  const std::string custom = use_learned ? load_learned_vocab(appdata_nova()) : "";

  IMMDeviceEnumerator *enumerator = nullptr;
  IMMDevice *device = nullptr;
  IAudioClient *client = nullptr;
  IAudioCaptureClient *capture = nullptr;
  WAVEFORMATEX *fmt = nullptr;

  auto cleanup = [&]() {
    if (client) { client->Stop(); client->Release(); }
    if (capture) capture->Release();
    if (fmt) CoTaskMemFree(fmt);
    if (device) device->Release();
    if (enumerator) enumerator->Release();
    CoUninitialize();
  };

  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))) ||
      FAILED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device)) ||
      FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client))) ||
      FAILED(client->GetMixFormat(&fmt)) ||
      FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, fmt, nullptr)) ||
      FAILED(client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&capture))) ||
      FAILED(client->Start())) {
    set_hud(L"无法打开麦克风", L"请检查系统麦克风权限与默认录音设备", false, true);
    Sleep(2000);
    if (g_hwnd) PostMessageW(g_hwnd, kMsgHudHide, 0, 0);
    cleanup();
    return;
  }

  const int sr = static_cast<int>(fmt->nSamplesPerSec);
  const int ch = static_cast<int>(fmt->nChannels);
  const bool is_float = (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                        (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->wBitsPerSample == 32);

  PhraseSplitter splitter;
  struct Pending { std::string raw, alt, left; };
  bool has_pending = false;
  Pending pend;
  std::string context;
  std::vector<std::string> chosen_parts;

  auto resolve_pending = [&](const std::string &right, const Json *precomp) {
    if (!has_pending) return;
    has_pending = false;
    std::string chosen = pend.raw;
    std::string alt = !pend.alt.empty() ? pend.alt : (!custom.empty() ? pend.raw : "");
    if (!alt.empty()) {
      Json sel;
      bool ok = false;
      if (precomp && precomp->type == Json::Object) { sel = *precomp; ok = true; }
      else {
        Json req = Json::obj_v();
        Json s = Json::obj_v();
        s.obj["raw"] = Json::str_v(pend.raw);
        s.obj["alt"] = Json::str_v(alt);
        s.obj["left"] = Json::str_v(pend.left);
        s.obj["right"] = Json::str_v(right);
        s.obj["custom"] = Json::str_v(custom);
        s.obj["ultra"] = Json::bool_v(false);
        req.obj["semantic"] = std::move(s);
        ok = g_engine.request(req, nullptr, 0, sel);
      }
      if (ok && sel.get_bool("useAlt", false)) {
        std::string merged = sel.get_str("text");
        chosen = !merged.empty() ? merged : alt;
      }
    }
    chosen_parts.push_back(chosen);
  };

  auto process_seg = [&](const std::vector<float> &pcm, bool is_tail) {
    if (g_cancelled.load() || pcm.size() < 2400) return;
    Json req = Json::obj_v();
    req.obj["samples"] = Json::num_v(static_cast<double>(pcm.size()));
    req.obj["vad"] = Json::bool_v(true);
    req.obj["adaptive"] = Json::bool_v(true);
    req.obj["ultra"] = Json::bool_v(false);
    req.obj["tail"] = Json::bool_v(is_tail);
    req.obj["streamX"] = Json::bool_v(false);
    req.obj["custom"] = Json::str_v(custom);
    if (has_pending && !pend.alt.empty()) {
      req.obj["pendingRaw"] = Json::str_v(pend.raw);
      req.obj["pendingAlt"] = Json::str_v(pend.alt);
      req.obj["pendingLeft"] = Json::str_v(pend.left);
    }
    Json resp;
    if (!g_engine.request(req, pcm.data(), pcm.size(), resp) || resp.has("error")) return;
    std::string raw = resp.get_str("raw");
    const Json *pre = resp.has("prevSelection") ? &resp.at("prevSelection") : nullptr;
    auto rcps = nova_voice::utf8_decode(raw);
    resolve_pending(nova_voice::utf8_encode(rcps, 0, 16), pre);
    pend = {raw, resp.get_str("alternate"), context};
    has_pending = true;
    auto ccps = nova_voice::utf8_decode(context + raw);
    size_t st = ccps.size() > 32 ? ccps.size() - 32 : 0;
    context = nova_voice::utf8_encode(ccps, st);

    std::string prev_all;
    for (const auto &p : chosen_parts) prev_all += p;
    prev_all += raw;
    set_hud(L"正在听写…（松开上屏，Esc 取消）", utf8_to_wide(prev_all), false, false);
  };

  std::vector<float> mono;
  while (g_recording.load() && !g_cancelled.load()) {
    UINT32 pkt = 0;
    while (SUCCEEDED(capture->GetNextPacketSize(&pkt)) && pkt > 0) {
      BYTE *data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
      mono.resize(frames);
      float sq = 0.0f;
      if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
        std::fill(mono.begin(), mono.end(), 0.0f);
      } else if (is_float) {
        const float *f = reinterpret_cast<const float *>(data);
        for (UINT32 i = 0; i < frames; ++i) {
          float v = f[i * ch];
          mono[i] = v;
          sq += v * v;
        }
      } else {
        const int16_t *s = reinterpret_cast<const int16_t *>(data);
        for (UINT32 i = 0; i < frames; ++i) {
          float v = static_cast<float>(s[i * ch]) / 32768.0f;
          mono[i] = v;
          sq += v * v;
        }
      }
      capture->ReleaseBuffer(frames);
      g_level.store(frames ? std::sqrt(sq / frames) : 0.0f);
      for (auto &seg : splitter.push(mono.data(), mono.size(), sr)) {
        process_seg(seg, false);
      }
    }
    Sleep(15);
  }

  cleanup();
  if (g_cancelled.load()) {
    if (g_hwnd) PostMessageW(g_hwnd, kMsgHudHide, 0, 0);
    return;
  }

  set_hud(L"整理中…", g_hud_preview, true, false);
  auto tail = splitter.flush();
  if (!tail.empty()) process_seg(tail, true);
  resolve_pending("", nullptr);

  std::string final_text;
  if (!chosen_parts.empty()) {
    if (polish) {
      Json req = Json::obj_v();
      Json p = Json::obj_v();
      Json arr = Json::arr_v();
      for (const auto &s : chosen_parts) arr.arr.push_back(Json::str_v(s));
      p.obj["parts"] = std::move(arr);
      p.obj["final"] = Json::bool_v(true);
      req.obj["polish"] = std::move(p);
      Json res;
      final_text = g_engine.request(req, nullptr, 0, res) ? res.get_str("text") : "";
    }
    if (final_text.empty()) {
      for (const auto &s : chosen_parts) final_text += s;
    }
  }

  if (g_hwnd) PostMessageW(g_hwnd, kMsgHudHide, 0, 0);
  if (!final_text.empty()) {
    commit_unicode_text(utf8_to_wide(final_text));
  }
}

// Low-level keyboard hook for push-to-talk (default Right Alt; optional Right Ctrl)
LRESULT CALLBACK KeyboardProc(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION && reg_dword(L"NovaVoiceEnabled", 0) != 0) {
    const auto *kb = reinterpret_cast<KBDLLHOOKSTRUCT *>(lp);
    const std::wstring hk = reg_str(L"NovaVoiceHotkey", L"right_alt");
    const DWORD target_vk = (hk == L"right_ctrl") ? VK_RCONTROL : VK_RMENU;
    const bool down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
    const bool up = (wp == WM_KEYUP || wp == WM_SYSKEYUP);

    if (kb->vkCode == target_vk) {
      if (down && !g_recording.load()) {
        PostMessageW(g_hwnd, kMsgStart, 0, 0);
      } else if (up && g_recording.load()) {
        PostMessageW(g_hwnd, kMsgStop, 0, 0);
      }
    } else if (down && kb->vkCode == VK_ESCAPE && g_recording.load()) {
      PostMessageW(g_hwnd, kMsgCancel, 0, 0);
      return 1;
    }
  }
  return CallNextHookEx(g_hook, code, wp, lp);
}

void paint_hud(HWND hwnd) {
  PAINTSTRUCT ps;
  HDC hdc = BeginPaint(hwnd, &ps);
  RECT rc;
  GetClientRect(hwnd, &rc);

  HBRUSH bg = CreateSolidBrush(RGB(246, 247, 249));
  HPEN pen = CreatePen(PS_SOLID, 1, RGB(215, 220, 224));
  SelectObject(hdc, bg);
  SelectObject(hdc, pen);
  RoundRect(hdc, 0, 0, rc.right, rc.bottom, 22, 22);
  DeleteObject(bg);
  DeleteObject(pen);

  // 5-bar teal waveform (matches macOS HUD.swift)
  const float weights[5] = {0.45f, 0.85f, 1.0f, 0.75f, 0.50f};
  const float lv = g_level.load();
  const bool proc = g_processing.load();
  const bool err = g_error.load();
  if (err) {
    HBRUSH ob = CreateSolidBrush(RGB(245, 158, 11));
    SelectObject(hdc, ob);
    SelectObject(hdc, GetStockObject(NULL_PEN));
    Ellipse(hdc, 22, rc.bottom / 2 - 5, 32, rc.bottom / 2 + 5);
    DeleteObject(ob);
  } else {
    HBRUSH tb = CreateSolidBrush(proc ? RGB(100, 175, 168) : RGB(10, 135, 125));
    SelectObject(hdc, tb);
    SelectObject(hdc, GetStockObject(NULL_PEN));
    int cy = rc.bottom / 2;
    for (int i = 0; i < 5; ++i) {
      float amp = proc ? 0.35f : std::min(1.0f, std::max(0.18f, lv * 4.2f * weights[i]));
      int h = static_cast<int>(6 + amp * 16);
      int x = 16 + i * 6;
      RoundRect(hdc, x, cy - h / 2, x + 3, cy + h / 2, 3, 3);
    }
    DeleteObject(tb);
  }

  std::wstring status, preview;
  {
    std::lock_guard<std::mutex> lk(g_hud_mu);
    status = g_hud_status;
    preview = g_hud_preview;
  }
  SetBkMode(hdc, TRANSPARENT);
  HFONT f_sub = CreateFontW(-12, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
  SelectObject(hdc, f_sub);
  SetTextColor(hdc, RGB(110, 110, 115));
  RECT r1{54, preview.empty() ? (rc.bottom / 2 - 8) : 10, rc.right - 14, 28};
  DrawTextW(hdc, status.c_str(), -1, &r1, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
  DeleteObject(f_sub);

  if (!preview.empty()) {
    HFONT f_main = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    SelectObject(hdc, f_main);
    SetTextColor(hdc, RGB(29, 29, 31));
    RECT r2{54, 29, rc.right - 14, rc.bottom - 8};
    DrawTextW(hdc, preview.c_str(), -1, &r2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    DeleteObject(f_main);
  }
  EndPaint(hwnd, &ps);
}

void show_hud_centered() {
  RECT wa{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
  const int w = 360;
  int h = 48;
  {
    std::lock_guard<std::mutex> lk(g_hud_mu);
    if (!g_hud_preview.empty()) h = 62;
  }
  int x = (wa.left + wa.right - w) / 2;
  int y = wa.bottom - h - 48;
  HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, 22, 22);
  SetWindowRgn(g_hwnd, rgn, TRUE);
  SetWindowPos(g_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  InvalidateRect(g_hwnd, nullptr, TRUE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_PAINT:
      paint_hud(hwnd);
      return 0;
    case WM_TIMER:
      if (wp == kTimerIdle) {
        KillTimer(hwnd, kTimerIdle);
        g_engine.stop();
      } else if (wp == kTimerHud && IsWindowVisible(hwnd)) {
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case kMsgStart:
      KillTimer(hwnd, kTimerIdle);
      if (!g_engine.has_models()) {
        set_hud(L"未安装语音模型包", L"请在星语插件中心安装语音模型包", false, true);
        SetTimer(hwnd, kTimerIdle, 2500, nullptr);
        return 0;
      }
      if (g_worker.joinable()) g_worker.join();
      g_cancelled.store(false);
      g_recording.store(true);
      set_hud(L"正在听写…（松开上屏，Esc 取消）", L"", false, false);
      SetTimer(hwnd, kTimerHud, 60, nullptr);
      g_worker = std::thread(run_recording_session);
      return 0;
    case kMsgStop:
      g_recording.store(false);
      SetTimer(hwnd, kTimerIdle, 300000, nullptr);  // 5 min idle unload
      return 0;
    case kMsgCancel:
      g_cancelled.store(true);
      g_recording.store(false);
      KillTimer(hwnd, kTimerHud);
      ShowWindow(hwnd, SW_HIDE);
      return 0;
    case kMsgHudUpdate:
      show_hud_centered();
      return 0;
    case kMsgHudHide:
      KillTimer(hwnd, kTimerHud);
      ShowWindow(hwnd, SW_HIDE);
      return 0;
    case WM_DESTROY:
      g_cancelled.store(true);
      g_recording.store(false);
      if (g_worker.joinable()) g_worker.join();
      g_engine.stop();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
  HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\NovaVoiceHelperMutex");
  if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
    if (mutex) CloseHandle(mutex);
    return 0;
  }

  WNDCLASSW wc{};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hInst;
  wc.lpszClassName = L"NovaVoiceHudClass";
  RegisterClassW(&wc);

  g_hwnd = CreateWindowExW(
      WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
      wc.lpszClassName, L"NovaVoice", WS_POPUP,
      0, 0, 360, 48, nullptr, nullptr, hInst, nullptr);

  g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, hInst, 0);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  if (g_hook) UnhookWindowsHookEx(g_hook);
  CloseHandle(mutex);
  return 0;
}
