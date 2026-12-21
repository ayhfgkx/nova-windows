// include/NovaPlugins.h 的命令行版，输出格式和 nova-macos 的 scripts/novaplugin.py check 一样，
// 给 run.sh 比对两边的校验结果。只认插件文件夹（zip 在 Windows 上由设置窗口用 tar.exe 解开）。
//
//   novaplugin_check <插件文件夹>... [--quanpin nova_quanpin.txt] [--base nova_wx.base.txt]
//   novaplugin_check --scan <内置目录> <用户目录>     列出 scan() 的结果（id、类型、能不能用）
//   novaplugin_check --install <插件文件夹> <内置目录> <用户目录> <nova_quanpin.txt>   install_folder()
#include <NovaPlugins.h>

#include <iostream>

namespace np = nova_plugins;

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  if (args.size() == 3 && args[0] == "--scan") {
    for (const auto& p : np::scan(args[1], args[2])) {
      std::cout << p.key() << " " << p.type << " " << p.name << (p.overrides ? " overrides" : "")
                << (p.usable() ? " ok" : " broken") << "\n";
      for (const auto& e : p.problems)
        std::cout << "    " << e << "\n";
    }
    return 0;
  }
  if (args.size() == 5 && args[0] == "--install") {
    std::vector<np::Plugin> builtins;
    for (const auto& p : np::scan(args[2], ""))
      builtins.push_back(p);
    const auto syl = np::load_syllables(args[4]);
    const auto r = np::install_folder(np::plugin_root(args[1]), args[3], builtins, syl ? &*syl : nullptr,
                                      [] { return std::optional<np::BaseChars>(); });
    std::cout << (r.ok ? "installed " + r.plugin.id : "rejected") << "\n" << r.message() << "\n";
    return r.ok ? 0 : 1;
  }
  std::optional<np::Syllables> syllables;
  std::optional<np::BaseChars> base;
  std::vector<std::string> paths;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--quanpin" && i + 1 < args.size()) {
      syllables = np::load_syllables(args[++i]);
    } else if (args[i] == "--base" && i + 1 < args.size()) {
      std::string data;
      if (np::read_file(args[++i], &data))
        base.emplace(data);
    } else {
      paths.push_back(args[i]);
    }
  }
  int failed = 0;
  for (const auto& path : paths) {
    np::fs::path p(path);
    np::Folder f = np::read_folder(p);
    std::vector<std::string> errors = f.errors, warnings;
    std::string id = "?", type = "?";
    if (!f.manifest) {
      errors.push_back(u8"没有 manifest.yaml");
    } else {
      const std::string folder = np::u8name(p);
      np::Check check(f.files, *f.manifest, &folder,
                      syllables ? &*syllables : nullptr,
                      base ? &*base : nullptr,
                      np::resolve_nova_version(np::kRawNovaVersion), &f.hashes);
      errors.insert(errors.end(), check.errors.begin(), check.errors.end());
      warnings = check.warnings;
      if (check.manifest.has("id"))
        id = check.manifest.str("id");
      if (check.manifest.has("type"))
        type = check.manifest.str("type");
    }
    std::cout << (errors.empty() ? u8"✓ " : u8"✗ ") << path << u8"（" << id << u8"，" << type << u8"）\n";
    for (const auto& e : errors)
      std::cout << u8"    错误：" << e << "\n";
    for (const auto& w : warnings)
      std::cout << u8"    提示：" << w << "\n";
    failed += !errors.empty();
  }
  return failed ? 1 : 0;
}
