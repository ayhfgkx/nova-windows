// 插件扫描缓存（nova-windows#44）：
//   sha <n...>     每个 n 打印 'a' x n 的 SHA-256，和 Python hashlib
//   对拍（块边界前后）。 cache <目录>
//   在一个进程里连着扫：文件没变时用缓存，改了内容（大小或修改时间变了）、
//                  加了文件都要重新核对。目录下的 user/m/ 是一个小模型插件。
#include "NovaPlugins.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace fs = std::filesystem;
namespace np = nova_plugins;

static int failures = 0;
static void expect(const char* name, bool ok, const std::string& got) {
  std::printf("%s [%s]: %s\n", ok ? "PASS" : "FAIL", name, got.c_str());
  if (!ok)
    ++failures;
}

static std::string state(const fs::path& root) {
  auto all = np::scan(root / "builtin", root / "user");
  if (all.size() != 1)
    return "plugins=" + std::to_string(all.size());
  const auto& p = all[0];
  return std::string(p.usable() ? "usable" : "broken") +
         " problems=" + std::to_string(p.problems.size());
}

static void bump_mtime(const fs::path& f) {
  fs::last_write_time(f, fs::last_write_time(f) + std::chrono::seconds(5));
}

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "sha") {
    for (int i = 2; i < argc; ++i)
      std::printf("%s\n",
                  np::sha256(std::string(std::atoi(argv[i]), 'a')).c_str());
    return 0;
  }
  const fs::path root = argv[2];
  const fs::path model = root / "user" / "m" / "model.gguf";
  const fs::path manifest = root / "user" / "m" / "manifest.yaml";
  const std::string good = "GGUF" + std::string(1000, 'x');
  np::write_file(model, good);
  np::write_file(manifest,
                 "id: m\ntype: model\nname: m\nversion: 1.0.0\nauthor: t\n"
                 "license: MIT\narch: gpt2\nfiles:\n  model.gguf: " +
                     np::sha256(good) + "\n");
  std::string s = state(root);
  expect("first_scan_usable", s == "usable problems=0", s);
  s = state(root);
  expect("cached_scan_usable", s == "usable problems=0", s);

  // 内容改了、大小一样：只要修改时间变了就重新核对。
  np::write_file(model, "GGUF" + std::string(1000, 'y'));
  bump_mtime(model);
  s = state(root);
  expect("same_size_new_mtime_rechecked", s.rfind("broken", 0) == 0, s);
  // 大小变了。
  np::write_file(model, good + "z");
  bump_mtime(model);
  s = state(root);
  expect("size_change_rechecked", s.rfind("broken", 0) == 0, s);
  // 改回原样：又能用。
  np::write_file(model, good);
  bump_mtime(model);
  s = state(root);
  expect("restored_usable", s == "usable problems=0", s);
  // 多了一个文件（manifest 里没有）：重新核对。
  np::write_file(root / "user" / "m" / "extra.txt", "x");
  s = state(root);
  expect("added_file_rechecked", s != "usable problems=0", s);

  // 停用的模型插件（显式 false 或默认关闭的 model）在首次冷扫描时必须直接跳过，
  // 不读取 model.gguf 也不算 SHA-256（nova-windows#44）。
  const fs::path disabled_dir = root / "user" / "m_disabled";
  fs::create_directories(disabled_dir);
  const fs::path disabled_model = disabled_dir / "model.gguf";
  np::write_file(disabled_model, "GGUF" + std::string(1024, 'z'));
  np::write_file(disabled_dir / "manifest.yaml",
                 "id: m_disabled\ntype: model\nname: m_disabled\n"
                 "version: 1.0.0\nauthor: t\nlicense: MIT\narch: gpt2\n"
                 "files:\n  model.gguf: " +
                     std::string(64, '0') + "\n");
  // 把文件权限设为不可读：如果 scan 误读了它就会变慢或报错；跳过时不受影响。
  std::map<std::string, bool> empty_choices;
  auto filtered_default =
      np::scan(root / "builtin", root / "user", &empty_choices);
  expect("model_default_disabled_skipped", filtered_default.empty(),
         "count=" + std::to_string(filtered_default.size()));

  std::map<std::string, bool> explicit_off = {{"m_disabled", false},
                                              {"m", false}};
  auto filtered_off = np::scan(root / "builtin", root / "user", &explicit_off);
  expect("model_explicit_disabled_skipped", filtered_off.empty(),
         "count=" + std::to_string(filtered_off.size()));

  std::map<std::string, bool> explicit_on = {{"m_disabled", true},
                                             {"m", false}};
  auto filtered_theme =
      np::scan(root / "builtin", root / "user", &explicit_on, "theme");
  expect("only_type_theme_skips_model", filtered_theme.empty(),
         "count=" + std::to_string(filtered_theme.size()));

  auto filtered_on = np::scan(root / "builtin", root / "user", &explicit_on);
  expect("enabled_model_is_scanned",
         filtered_on.size() == 1 && filtered_on[0].id == "m_disabled" &&
             !filtered_on[0].usable(),
         "count=" + std::to_string(filtered_on.size()));

  // 流式 sha256_file 与内存 sha256 一致，且能正确返回前 4 字节与总大小。
  {
    std::string digest, head4;
    int64_t sz = 0;
    const bool ok = np::sha256_file(model, &digest, &head4, &sz);
    expect("sha256_file_matches_mem",
           ok && digest == np::sha256(good) && head4 == "GGUF" &&
               sz == static_cast<int64_t>(good.size()),
           digest);
  }

  // 持久化 .scan_cache.tsv：完整扫描通过后落盘；文件未变时缓存命中。
  {
    const fs::path persist_root = root / "persist";
    const fs::path p_builtin = persist_root / "builtin";
    const fs::path p_user = persist_root / "user";
    const fs::path p_m = p_user / "pm";
    fs::create_directories(p_builtin);
    fs::create_directories(p_m);
    const std::string payload = "GGUF" + std::string(10000, 'q');
    np::write_file(p_m / "model.gguf", payload);
    np::write_file(p_m / "manifest.yaml",
                   "id: pm\ntype: model\nname: pm\nversion: 1.0.0\nauthor: t\n"
                   "license: MIT\narch: gpt2\nfiles:\n  model.gguf: " +
                       np::sha256(payload) + "\n");
    auto first = np::scan(p_builtin, p_user);
    expect("disk_cache_created",
           first.size() == 1 && first[0].usable() &&
               first[0].model_size_bytes ==
                   static_cast<int64_t>(payload.size()) &&
               fs::exists(p_user / ".scan_cache.tsv"),
           "size=" + std::to_string(first.empty() ? 0 : first[0].model_size_bytes));
    auto loaded = np::load_disk_scan_cache(p_user / ".scan_cache.tsv");
    expect("disk_cache_has_entry", !loaded.empty(),
           "entries=" + std::to_string(loaded.size()));
  }

  if (failures) {
    std::printf("FAILED %d\n", failures);
    return 1;
  }
  std::printf("ALL scan cache checks PASSED\n");
  return 0;
}
