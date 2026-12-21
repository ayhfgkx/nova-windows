#pragma once
// 中英切换键预设与 default.custom.yaml 无损补丁（nova-windows#34、#46）。
// 纯标准库实现，不依赖 Windows / Rime 头文件，可直接跑跨平台单元测试。
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace nova_switch_key {

struct Preset {
  const char* id;
  const wchar_t* label;
  const char* shift_l;
  const char* shift_r;
  const char* control_l;
  const char* control_r;
};

inline constexpr Preset kPresets[] = {
    {"shift", L"Shift（默认）", "commit_code", "commit_text", "noop", "noop"},
    {"lshift", L"仅左 Shift", "commit_code", "noop", "noop", "noop"},
    {"lctrl", L"左 Ctrl", "noop", "noop", "commit_code", "noop"},
    {"rctrl", L"右 Ctrl", "noop", "noop", "noop", "commit_code"},
    {"ctrl", L"左右 Ctrl", "noop", "noop", "commit_code", "commit_text"},
    {"off", L"关闭（不用修饰键）", "noop", "noop", "noop", "noop"},
};

inline size_t preset_index(const std::string& id) {
  for (size_t i = 0; i < std::size(kPresets); ++i) {
    if (id == kPresets[i].id)
      return i;
  }
  return 0;
}

inline const Preset& find_preset(const std::string& id) {
  return kPresets[preset_index(id)];
}

namespace detail {

inline std::string trim_left(const std::string& s) {
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
    ++i;
  return s.substr(i);
}

inline size_t indent_width(const std::string& s) {
  size_t i = 0;
  while (i < s.size() && s[i] == ' ')
    ++i;
  return i;
}

inline bool is_managed_line(const std::string& trimmed) {
  static constexpr const char* kKeys[] = {
      "ascii_composer/switch_key/Shift_L:",
      "ascii_composer/switch_key/Shift_R:",
      "ascii_composer/switch_key/Control_L:",
      "ascii_composer/switch_key/Control_R:",
  };
  for (const char* k : kKeys) {
    if (trimmed.rfind(k, 0) == 0)
      return true;
  }
  return false;
}

inline bool is_patch_header(const std::string& line) {
  if (line.empty() || line[0] == ' ' || line[0] == '\t' || line[0] == '#')
    return false;
  if (line.rfind("patch:", 0) != 0)
    return false;
  // "patch:" 后面只允许空白、注释或 "{}"。
  const std::string rest = trim_left(line.substr(6));
  return rest.empty() || rest[0] == '#' || rest == "{}";
}

}  // namespace detail

// 更新 default.custom.yaml 中的
// patch/ascii_composer/switch_key/{Shift,Control}_{L,R}，
// 保留用户原有的其它配置与注释。
inline std::string apply_to_default_custom_yaml(const std::string& content,
                                                const Preset& preset) {
  std::string bom;
  std::string body = content;
  if (body.size() >= 3 && body[0] == '\xEF' && body[1] == '\xBB' &&
      body[2] == '\xBF') {
    bom = "\xEF\xBB\xBF";
    body.erase(0, 3);
  }

  const bool use_crlf = body.find("\r\n") != std::string::npos;
  const std::string nl = use_crlf ? "\r\n" : "\n";

  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos < body.size()) {
    size_t end = body.find('\n', pos);
    if (end == std::string::npos)
      end = body.size();
    std::string line = body.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    lines.push_back(std::move(line));
    pos = (end < body.size()) ? end + 1 : body.size();
  }

  // 查找顶层 patch: 块（[patch_start, patch_end)）。
  size_t patch_start = std::string::npos;
  size_t patch_end = lines.size();
  std::string child_indent = "  ";
  for (size_t i = 0; i < lines.size(); ++i) {
    if (detail::is_patch_header(lines[i])) {
      patch_start = i;
      // 如果是 "patch: {}"，规整为 "patch:" 以便追加子项。
      if (detail::trim_left(lines[i].substr(6)) == "{}")
        lines[i] = "patch:";
      patch_end = i + 1;
      for (size_t j = i + 1; j < lines.size(); ++j) {
        const std::string t = detail::trim_left(lines[j]);
        if (!t.empty() && t[0] != '#' && detail::indent_width(lines[j]) == 0 &&
            lines[j][0] != '\t') {
          break;
        }
        if (!t.empty() && t[0] != '#' && detail::indent_width(lines[j]) > 0 &&
            child_indent == "  ") {
          child_indent.assign(detail::indent_width(lines[j]), ' ');
        }
        patch_end = j + 1;
      }
      break;
    }
  }

  auto make_entries = [&](const std::string& ind) {
    std::vector<std::string> e;
    e.push_back(ind + "ascii_composer/switch_key/Shift_L: " + preset.shift_l);
    e.push_back(ind + "ascii_composer/switch_key/Shift_R: " + preset.shift_r);
    e.push_back(ind +
                "ascii_composer/switch_key/Control_L: " + preset.control_l);
    e.push_back(ind +
                "ascii_composer/switch_key/Control_R: " + preset.control_r);
    return e;
  };

  std::vector<std::string> out;
  if (patch_start == std::string::npos) {
    out = lines;
    if (!out.empty() && !out.back().empty())
      out.push_back("");
    out.push_back("patch:");
    for (const auto& e : make_entries("  "))
      out.push_back(e);
  } else {
    for (size_t i = 0; i <= patch_start; ++i)
      out.push_back(lines[i]);
    // 保留 patch 块内其它用户项，去掉旧的 4 个 switch_key 行。
    std::vector<std::string> trailing_blanks;
    for (size_t i = patch_start + 1; i < patch_end; ++i) {
      const std::string t = detail::trim_left(lines[i]);
      if (detail::is_managed_line(t))
        continue;
      if (t.empty()) {
        trailing_blanks.push_back(lines[i]);
      } else {
        for (auto& b : trailing_blanks)
          out.push_back(std::move(b));
        trailing_blanks.clear();
        out.push_back(lines[i]);
      }
    }
    for (const auto& e : make_entries(child_indent))
      out.push_back(e);
    for (auto& b : trailing_blanks)
      out.push_back(std::move(b));
    for (size_t i = patch_end; i < lines.size(); ++i)
      out.push_back(lines[i]);
  }

  std::ostringstream oss;
  oss << bom;
  for (const auto& l : out)
    oss << l << nl;
  return oss.str();
}

inline bool write_default_custom_yaml(const std::filesystem::path& file_path,
                                      const Preset& preset) {
  std::string existing;
  {
    std::ifstream in(file_path, std::ios::binary);
    if (in) {
      existing.assign(std::istreambuf_iterator<char>(in),
                      std::istreambuf_iterator<char>());
    }
  }
  const std::string updated = apply_to_default_custom_yaml(existing, preset);
  std::error_code ec;
  if (file_path.has_parent_path())
    std::filesystem::create_directories(file_path.parent_path(), ec);
  const auto tmp = file_path.wstring() + L".tmp";
  {
    std::ofstream out(std::filesystem::path(tmp),
                      std::ios::binary | std::ios::trunc);
    if (!out)
      return false;
    out.write(updated.data(), static_cast<std::streamsize>(updated.size()));
    if (!out.good())
      return false;
  }
  std::filesystem::rename(tmp, file_path, ec);
  if (ec) {
    // Windows 上目标已存在时 rename 可能失败，退回到覆盖写。
    std::filesystem::remove(tmp, ec);
    std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
    if (!out)
      return false;
    out.write(updated.data(), static_cast<std::streamsize>(updated.size()));
    return out.good();
  }
  return true;
}

}  // namespace nova_switch_key
