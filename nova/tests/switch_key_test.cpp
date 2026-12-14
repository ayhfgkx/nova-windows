// 中英切换键 default.custom.yaml 补丁单测（nova-windows#34、#46）。
#include "NovaSwitchKey.h"

#include <cstdio>
#include <string>

static int failures = 0;
static void expect(const char* name, bool ok, const std::string& got = "") {
  std::printf("%s [%s]%s%s\n", ok ? "PASS" : "FAIL", name,
              got.empty() ? "" : ": ", got.c_str());
  if (!ok)
    ++failures;
}

static size_t count_sub(const std::string& s, const std::string& sub) {
  size_t n = 0, pos = 0;
  while ((pos = s.find(sub, pos)) != std::string::npos) {
    ++n;
    pos += sub.size();
  }
  return n;
}

int main() {
  using namespace nova_switch_key;

  // 1. 空文件生成标准 patch 块
  const std::string empty_out =
      apply_to_default_custom_yaml("", find_preset("lctrl"));
  expect("empty_has_patch", empty_out.find("patch:\n") == 0, empty_out);
  expect("empty_lctrl_commit",
         empty_out.find("  ascii_composer/switch_key/Control_L: commit_code\n") !=
             std::string::npos);
  expect("empty_lshift_noop",
         empty_out.find("  ascii_composer/switch_key/Shift_L: noop\n") !=
             std::string::npos);

  // 2. 已有 patch 和用户自定义配置/注释：全部保留且不重复写入
  const std::string existing =
      "# my custom\n"
      "patch:\n"
      "  menu/page_size: 9\n"
      "  ascii_composer/switch_key/Shift_L: commit_code\n"
      "  switcher/caption: Nova\n";
  const std::string u1 =
      apply_to_default_custom_yaml(existing, find_preset("rctrl"));
  expect("keep_comment", u1.find("# my custom\n") != std::string::npos);
  expect("keep_page_size", u1.find("  menu/page_size: 9\n") != std::string::npos);
  expect("keep_caption",
         u1.find("  switcher/caption: Nova\n") != std::string::npos);
  expect("rctrl_set",
         u1.find("  ascii_composer/switch_key/Control_R: commit_code\n") !=
             std::string::npos);
  expect("single_shift_l", count_sub(u1, "ascii_composer/switch_key/Shift_L:") == 1);

  // 3. 连续切换回默认 shift：不重复、正确恢复
  const std::string u2 = apply_to_default_custom_yaml(u1, find_preset("shift"));
  expect("shift_restored",
         u2.find("  ascii_composer/switch_key/Shift_L: commit_code\n") !=
                 std::string::npos &&
             u2.find("  ascii_composer/switch_key/Shift_R: commit_text\n") !=
                 std::string::npos &&
             u2.find("  ascii_composer/switch_key/Control_R: noop\n") !=
                 std::string::npos);
  expect("no_dup_after_toggle",
         count_sub(u2, "ascii_composer/switch_key/Control_R:") == 1);

  // 4. patch: {} 与 CRLF 与 UTF-8 BOM
  const std::string bom_crlf = "\xEF\xBB\xBFpatch: {}\r\n";
  const std::string u3 =
      apply_to_default_custom_yaml(bom_crlf, find_preset("ctrl"));
  expect("preserve_bom", u3.rfind("\xEF\xBB\xBFpatch:\r\n", 0) == 0);
  expect("preserve_crlf",
         u3.find("  ascii_composer/switch_key/Control_L: commit_code\r\n") !=
             std::string::npos);

  // 5. 未知 id 回退到默认 shift
  expect("unknown_fallback", std::string(find_preset("unknown").id) == "shift");

  if (failures) {
    std::printf("FAILED %d\n", failures);
    return 1;
  }
  std::printf("ALL switch_key checks PASSED\n");
  return 0;
}
