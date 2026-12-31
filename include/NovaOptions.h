#pragma once
// Nova 的输入方式和开关（全角、英文标点、全拼补全、模糊音）。存在
// HKCU\Software\Nova 下，安装器写初值， 托盘菜单和语言栏菜单改它；WeaselServer
// 每建一个会话就把它设给 Rime（RimeWithWeasel.cpp）。 对应 Mac 版
// sources/NovaSettings.swift 里的 NovaOptions。
//
// 输入方式（NovaLayout）是双拼插件的 id（zrm flypy mspy sogou abc …，见
// nova-macos docs/plugins.md）或 quanpin。 服务按它设开关
// zrm、quanpin（其余旧单选开关 flypy mspy sogou 一律关）和会话属性
// nova_layout、 nova_layout_dir、nova_plugins_gen，lua/nova_quanpin.lua
// 按插件的 keys.tsv 换成自然码。
// 托盘菜单只列原来的四种双拼和全拼（kLayouts）；别的方案在设置窗口里选。
// 这个头文件也给 WeaselTSF（输入法
// DLL，在别的程序里跑）用，只读写注册表，不扫插件文件夹。
#include <windows.h>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>
#include <vector>
#include <resource.h>
#include <WeaselConstants.h>

namespace nova {

struct Layout {
  UINT menu_id;
  const char* option;
  const wchar_t* key;
};

inline const Layout kLayouts[] = {
    {ID_NOVA_LAYOUT_ZRM, "zrm", L"zrm"},
    {ID_NOVA_LAYOUT_FLYPY, "flypy", L"flypy"},
    {ID_NOVA_LAYOUT_MSPY, "mspy", L"mspy"},
    {ID_NOVA_LAYOUT_SOGOU, "sogou", L"sogou"},
    {ID_NOVA_LAYOUT_QUANPIN, "quanpin", L"quanpin"},
};

struct Toggle {
  UINT menu_id;
  const char* option;
  const wchar_t* value_name;
  // 注册表里没设过时的值。不写就是关。
  bool default_on;
};

inline const Toggle kToggles[] = {
    {ID_NOVA_FULL_SHAPE, "full_shape", L"NovaFullShape"},
    {ID_NOVA_ASCII_PUNCT, "ascii_punct", L"NovaAsciiPunct"},
    // 中英混输、简拼、智能纠错：均默认关。
    {ID_NOVA_ENGLISH, "english", L"NovaEnglish", false},
    {ID_NOVA_JIANPIN, "jianpin", L"NovaJianpin", false},
    {ID_NOVA_TYPO_CORRECT, "typo_correct", L"NovaTypoCorrect", false},
    // 双拼简拼（末尾单打声母当简拼）和始终列出最后一个词的备选（默认关）。
    {ID_NOVA_SP_ABBREV, "sp_abbrev", L"NovaSpAbbrev"},
    {ID_NOVA_LAST_ALTS, "last_alts", L"NovaLastAlts"},
    // 全拼补全和模糊音只在全拼下生效，都默认关（没设过就是关）。和 Mac 版
    // NovaOptions.toggles 同名。
    {ID_NOVA_QUANPIN_PARTIAL, "quanpin_partial", L"NovaQuanpinPartial"},
    {ID_NOVA_FUZZY_ZCS, "fuzzy_zcs", L"NovaFuzzyZcs"},
    {ID_NOVA_FUZZY_NASAL, "fuzzy_nasal", L"NovaFuzzyNasal"},
    {ID_NOVA_FUZZY_NL, "fuzzy_nl", L"NovaFuzzyNl"},
    {ID_NOVA_FUZZY_FH, "fuzzy_fh", L"NovaFuzzyFh"},
    {ID_NOVA_FUZZY_RL, "fuzzy_rl", L"NovaFuzzyRl"},
};

// 插件 id 的写法：小写字母、数字、- 和 _，最多 64 个（和 include/NovaPlugins.h
// 的 valid_id 一样）。
inline bool valid_plugin_id(const std::wstring& id) {
  if (id.empty() || id.size() > 64)
    return false;
  for (wchar_t c : id)
    if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_' ||
          c == L'-'))
      return false;
  return true;
}

// 存着的打法：双拼插件 id 或
// quanpin。没设过（或写法不对）就是自然码。插件还在不在、能不能用由
// 服务和设置窗口查（nova_plugins::find_usable），这里不管。
inline std::wstring layout() {
  wchar_t buf[80] = {0};
  DWORD len = sizeof(buf);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, L"NovaLayout",
                   RRF_RT_REG_SZ, NULL, buf, &len) == ERROR_SUCCESS &&
      valid_plugin_id(buf))
    return buf;
  return L"zrm";
}

inline void set_layout(const wchar_t* key) {
  RegSetKeyValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, L"NovaLayout", REG_SZ, key,
                  (DWORD)((wcslen(key) + 1) * sizeof(wchar_t)));
}

// 仍保留在本体设置界面的核心开关；已迁入插件市场的旧开关（sp_abbrev、last_alts、
// quanpin_partial、fuzzy_*）统一固定下发关闭，避免 1.0.5.5
// 升级用户残留界面无法关闭的幽灵开关。
inline bool is_core_toggle(const char* option) {
  return option &&
         (strcmp(option, "full_shape") == 0 ||
          strcmp(option, "ascii_punct") == 0 ||
          strcmp(option, "english") == 0 ||
          strcmp(option, "jianpin") == 0 ||
          strcmp(option, "typo_correct") == 0);
}

inline bool toggle(const Toggle& t) {
  if (!is_core_toggle(t.option))
    return false;
  DWORD v = 0, len = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, t.value_name,
                   RRF_RT_REG_DWORD, NULL, &v, &len) != ERROR_SUCCESS)
    return t.default_on;
  return v != 0;
}

inline void set_toggle(const Toggle& t, bool on) {
  DWORD v = on ? 1 : 0;
  RegSetKeyValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, t.value_name, REG_DWORD,
                  &v, sizeof(v));
}

// 注册表里的字符串值，没有就是空串。
inline std::wstring reg_string(const wchar_t* name) {
  wchar_t buf[2048] = {0};
  DWORD len = sizeof(buf);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, name, RRF_RT_REG_SZ, NULL,
                   buf, &len) == ERROR_SUCCESS)
    return buf;
  return L"";
}

// 空串就删掉这个值。
inline void set_reg_string(const wchar_t* name, const std::wstring& value) {
  if (value.empty()) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, name);
    return;
  }
  RegSetKeyValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, name, REG_SZ,
                  value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t)));
}

// 辅助码：辅助码插件的 id（aux-zrm aux-flypy aux-moqi aux-tiger …），存在
// NovaAux，没设过就是自然码形码。 1.0.5.4 及以前存的是 zrm flypy
// moqi，迁移（migrate_plugins）换成 aux- 开头的；没迁移前读到也照样认。
// 换辅助码要重新编译词库，由设置窗口（WeaselDeployer /nova，见
// WeaselDeployer/NovaAux.cpp）来做，这里只读。
constexpr wchar_t kNativeAux[] = L"aux-zrm";
constexpr wchar_t kEnginePhonoshape[] = L"engine-phonoshape";
constexpr wchar_t kEngineClassic[] = L"engine-classic";

inline std::wstring legacy_aux_id(const std::wstring& v) {
  if (v == L"zrm" || v == L"flypy" || v == L"moqi")
    return L"aux-" + v;
  return v;
}

inline std::wstring aux() {
  const std::wstring v = legacy_aux_id(reg_string(L"NovaAux"));
  return valid_plugin_id(v) ? v : kNativeAux;
}

inline DWORD reg_dword(const wchar_t* name, DWORD fallback) {
  DWORD v = 0, len = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, name, RRF_RT_REG_DWORD,
                   NULL, &v, &len) != ERROR_SUCCESS)
    return fallback;
  return v;
}

inline void set_reg_dword(const wchar_t* name, DWORD v) {
  RegSetKeyValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, name, REG_DWORD, &v,
                  sizeof(v));
}

inline bool reg_value_exists(const wchar_t* name) {
  return RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, name, RRF_RT_ANY,
                      NULL, NULL, NULL) == ERROR_SUCCESS;
}

inline std::wstring aux_built_scheme() {
  const std::wstring v = legacy_aux_id(reg_string(L"NovaAuxBuiltScheme"));
  if (valid_plugin_id(v))
    return v;
  // 尚未写过 NovaAuxBuiltScheme 的老用户：有 NovaAuxStamp 说明磁盘是 current()，否则仍是预编译自然码。
  if (reg_string(L"NovaAuxStamp").empty())
    return kNativeAux;
  return aux();
}

inline void set_aux_built_scheme(const std::wstring& id) {
  const std::wstring norm = legacy_aux_id(id);
  if (norm.empty() || norm == kNativeAux)
    set_reg_string(L"NovaAuxBuiltScheme", kNativeAux);
  else if (valid_plugin_id(norm))
    set_reg_string(L"NovaAuxBuiltScheme", norm);
}

// 音形下直接改写 NovaAux（不触发词库重编）；首次改写前记下磁盘已编词库的方案名。
inline void set_aux_without_rebuild(const std::wstring& id) {
  const std::wstring norm = legacy_aux_id(id);
  if (!valid_plugin_id(norm))
    return;
  if (reg_string(L"NovaAuxBuiltScheme").empty())
    set_aux_built_scheme(
        reg_string(L"NovaAuxStamp").empty() ? std::wstring(kNativeAux) : aux());
  set_reg_string(L"NovaAux", norm);
}

// 音形单独存储；旧版只读 NovaLayout，降级无需改写偏好。
inline bool ps_active() { return reg_dword(L"NovaPSActive", 0) != 0; }
inline DWORD ps_sp() {
  auto sp = layout();
  DWORD n = reg_dword(L"NovaPSSp", sp == L"flypy" ? 1 : sp == L"mspy" ? 2 :
                                  sp == L"sogou" ? 3 : 0);
  return n < 4 ? n : 0;
}
inline DWORD ps_aux() {
  auto a = aux();
  DWORD n = reg_dword(L"NovaPSAux", a == L"aux-flypy" ? 1 : a == L"aux-moqi" ? 2 : 0);
  return n < 3 ? n : 0;
}
inline std::wstring ps_sp_id() {
  const std::wstring v = reg_string(L"NovaPSSpId");
  if (!v.empty()) return v;
  static const wchar_t* const legacy[] = {L"zrm", L"flypy", L"mspy", L"sogou"};
  return legacy[ps_sp()];
}
inline void set_ps_sp_id(const std::wstring& id) {
  set_reg_string(L"NovaPSSpId", id.c_str());
  // 同步写兼容旧版的 4 套内置编号，降级时旧客户端仍可读。
  DWORD legacy = id == L"flypy" ? 1 : id == L"mspy" ? 2 : id == L"sogou" ? 3 : 0;
  set_reg_dword(L"NovaPSSp", legacy);
}
inline std::wstring ps_aux_id() {
  const std::wstring v = reg_string(L"NovaPSAuxId");
  if (!v.empty()) {
    return v.rfind(L"aux-", 0) == 0 ? v : (L"aux-" + v);
  }
  static const wchar_t* const legacy[] = {L"aux-zrm", L"aux-flypy", L"aux-moqi"};
  return legacy[ps_aux()];
}
inline void set_ps_aux_id(const std::wstring& id) {
  const std::wstring norm = id.rfind(L"aux-", 0) == 0 ? id : (L"aux-" + id);
  set_reg_string(L"NovaPSAuxId", norm.c_str());
  DWORD legacy = norm == L"aux-flypy" ? 1 : norm == L"aux-moqi" ? 2 : 0;
  set_reg_dword(L"NovaPSAux", legacy);
}
inline std::wstring ps_aux_mode() {
  const std::wstring v = reg_string(L"NovaPSAuxMode");
  return v == L"lower" ? L"lower" : L"explicit";
}
inline void set_ps_aux_mode(const std::wstring& mode) {
  set_reg_string(L"NovaPSAuxMode", mode == L"lower" ? L"lower" : L"explicit");
}
inline std::wstring ps_lead_key() {
  const std::wstring v = reg_string(L"NovaPSLeadKey");
  return (v == L";" || v == L"[" || v == L"/") ? v : L"";
}
inline void set_ps_lead_key(const std::wstring& lead) {
  const wchar_t* v = (lead == L";" || lead == L"[" || lead == L"/") ? lead.c_str() : L"";
  set_reg_string(L"NovaPSLeadKey", v);
}
inline std::wstring ps_effective_aux_mode() {
  return layout() == L"quanpin" ? L"explicit" : ps_aux_mode();
}

// MARK: 插件开关（docs/plugins.md「开关的默认值」）
// 只记用户动过的：HKCU\Software\Nova\NovaPluginsEnabled 下每个插件 id 一个
// DWORD（1 开 0 关）。 没动过的按
// nova_plugins::default_on（内置）或默认开（导入的）。
constexpr wchar_t kPluginsEnabledKey[] = WEASEL_REG_KEY L"\\NovaPluginsEnabled";

// 用户动过的开关：id（UTF-16）→ 开/关。
inline std::vector<std::pair<std::wstring, bool>> plugin_choices() {
  std::vector<std::pair<std::wstring, bool>> out;
  HKEY key;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kPluginsEnabledKey, 0, KEY_READ, &key) !=
      ERROR_SUCCESS)
    return out;
  for (DWORD i = 0;; ++i) {
    wchar_t name[128];
    DWORD name_len = (DWORD)std::size(name), type = 0, value = 0,
          size = sizeof(value);
    const LSTATUS st = RegEnumValueW(key, i, name, &name_len, NULL, &type,
                                     (LPBYTE)&value, &size);
    if (st == ERROR_MORE_DATA)
      continue;  // 不是 DWORD 的长值，跳过
    if (st != ERROR_SUCCESS)
      break;
    if (type == REG_DWORD)
      out.emplace_back(name, value != 0);
  }
  RegCloseKey(key);
  return out;
}

inline void set_plugin_enabled(const std::wstring& id, bool on) {
  DWORD v = on ? 1 : 0;
  RegSetKeyValueW(HKEY_CURRENT_USER, kPluginsEnabledKey, id.c_str(), REG_DWORD,
                  &v, sizeof(v));
}

inline bool has_plugin_choice(const wchar_t* id) {
  DWORD v = 0, len = sizeof(v);
  return RegGetValueW(HKEY_CURRENT_USER, kPluginsEnabledKey, id,
                      RRF_RT_REG_DWORD, NULL, &v, &len) == ERROR_SUCCESS;
}

inline std::wstring engine_from_choices() {
  DWORD classic = 0, len = sizeof(classic);
  if (RegGetValueW(HKEY_CURRENT_USER, kPluginsEnabledKey, kEngineClassic,
                   RRF_RT_REG_DWORD, NULL, &classic, &len) == ERROR_SUCCESS &&
      classic != 0) {
    DWORD ps = 0;
    len = sizeof(ps);
    const bool ps_on =
        RegGetValueW(HKEY_CURRENT_USER, kPluginsEnabledKey, kEnginePhonoshape,
                     RRF_RT_REG_DWORD, NULL, &ps, &len) != ERROR_SUCCESS ||
        ps != 0;
    if (!ps_on)
      return kEngineClassic;
  }
  return kEnginePhonoshape;
}

inline bool ps_lower_conflict_active() {
  return engine_from_choices() == kEnginePhonoshape &&
         ps_effective_aux_mode() == L"lower";
}

// 删掉导入的插件后忘掉它的开关（有同 id 的内置插件时不调：开关归内置的）。
inline void forget_plugin(const std::wstring& id) {
  RegDeleteKeyValueW(HKEY_CURRENT_USER, kPluginsEnabledKey, id.c_str());
}

// 导入、删除一次加一。设给 Rime 的会话属性
// nova_plugins_gen，lua/nova_quanpin.lua 看到变了就重读双拼表。
inline DWORD plugins_gen() {
  return reg_dword(L"NovaPluginsGen", 0);
}

inline void bump_plugins_gen() {
  set_reg_dword(L"NovaPluginsGen", plugins_gen() + 1);
}

inline bool missing_glyph_notified() {
  return reg_dword(L"NovaMissingGlyphNotified", 0) != 0;
}

inline void set_missing_glyph_notified() {
  set_reg_dword(L"NovaMissingGlyphNotified", 1);
}

// 一次性无损引擎迁移（和 Mac 版 NovaPluginMigration.migrateEngine 一致），绝不删旧键以保降级兼容：
//   1. 已迁移或已有显式引擎开关：跳过；
//   2. 旧 Beta 已开启 NovaPSActive == 1：启用 engine-phonoshape、停用 engine-classic，
//      并将 NovaPSSp / NovaPSAux 迁入 NovaLayout / NovaAux（不触发词库重编）；
//   3. 已有存量老用户（存在任意非仅安装器写入的旧配置键且 NovaPSActive == 0）：
//      保留原习惯，启用 engine-classic、停用 engine-phonoshape；
//   4. 全新安装：默认启用 engine-phonoshape、停用 engine-classic。
inline void migrate_engine() {
  if (reg_dword(L"NovaEngineMigrated", 0) != 0)
    return;
  const bool has_ps = has_plugin_choice(kEnginePhonoshape);
  const bool has_classic = has_plugin_choice(kEngineClassic);
  if (has_ps || has_classic) {
    if (has_classic && !has_ps) {
      DWORD v = 0, len = sizeof(v);
      const bool classic_on =
          RegGetValueW(HKEY_CURRENT_USER, kPluginsEnabledKey, kEngineClassic,
                       RRF_RT_REG_DWORD, NULL, &v, &len) == ERROR_SUCCESS &&
          v != 0;
      set_plugin_enabled(kEnginePhonoshape, !classic_on);
    } else if (has_ps && !has_classic) {
      DWORD v = 0, len = sizeof(v);
      const bool ps_on =
          RegGetValueW(HKEY_CURRENT_USER, kPluginsEnabledKey, kEnginePhonoshape,
                       RRF_RT_REG_DWORD, NULL, &v, &len) == ERROR_SUCCESS &&
          v != 0;
      set_plugin_enabled(kEngineClassic, !ps_on);
    }
    set_reg_dword(L"NovaEngineMigrated", 1);
    return;
  }
  if (ps_active()) {
    const std::wstring sp_id = ps_sp_id();
    const std::wstring aux_id = ps_aux_id();
    if (valid_plugin_id(sp_id))
      set_layout(sp_id.c_str());
    if (valid_plugin_id(aux_id)) {
      if (reg_string(L"NovaAuxBuiltScheme").empty())
        set_aux_built_scheme(
            reg_string(L"NovaAuxStamp").empty() ? std::wstring(kNativeAux)
                                                : aux());
      set_reg_string(L"NovaAux", aux_id);
    }
    set_plugin_enabled(kEnginePhonoshape, true);
    set_plugin_enabled(kEngineClassic, false);
    set_reg_dword(L"NovaEngineMigrated", 1);
    return;
  }
  const bool existing_user =
      !plugin_choices().empty() ||
      reg_value_exists(L"NovaPluginsMigrated") ||
      reg_value_exists(L"NovaPluginsSwitchesMigrated") ||
      reg_value_exists(L"NovaAux") ||
      reg_value_exists(L"NovaAuxStamp") ||
      reg_value_exists(L"NovaEnglish") ||
      reg_value_exists(L"NovaFullShape") ||
      reg_value_exists(L"NovaAsciiPunct") ||
      reg_value_exists(L"NovaPluginsGen") ||
      reg_value_exists(L"NovaFuzzyMigrated") ||
      reg_value_exists(L"NovaInlineCandidate") ||
      reg_value_exists(L"NovaInputStyle") ||
      reg_value_exists(L"NovaCapsShiftToChinese") ||
      reg_value_exists(L"NovaPSActive");
  if (existing_user) {
    set_plugin_enabled(kEngineClassic, true);
    set_plugin_enabled(kEnginePhonoshape, false);
  } else {
    set_plugin_enabled(kEnginePhonoshape, true);
    set_plugin_enabled(kEngineClassic, false);
  }
  set_reg_dword(L"NovaEngineMigrated", 1);
}

// 升级迁移（和 Mac 版 NovaPluginMigration
// 一样），两步各做一次，做完各记一个标记：
//   1. NovaAux 的 zrm flypy moqi 换成 aux-zrm aux-flypy
//   aux-moqi（打法的旧值和插件 id 同名，原样保留）。
//   2. 正在用的打法和辅助码记成开，哪怕是默认关的新内置方案。
// 设置窗口、部署、服务启动时都调；只读写注册表，很快。
inline void migrate_plugins() {
  migrate_engine();
  if (!reg_dword(L"NovaPluginsMigrated", 0)) {
    const std::wstring old = reg_string(L"NovaAux");
    if (old == L"zrm" || old == L"flypy" || old == L"moqi")
      set_reg_string(L"NovaAux", legacy_aux_id(old));
    set_reg_dword(L"NovaPluginsMigrated", 1);
  }
  if (!reg_dword(L"NovaPluginsSwitchesMigrated", 0)) {
    for (const wchar_t* name : {L"NovaLayout", L"NovaAux"}) {
      const std::wstring id = reg_string(name);
      if (!id.empty() && id != L"quanpin" && valid_plugin_id(id))
        set_plugin_enabled(id, true);
    }
    set_reg_dword(L"NovaPluginsSwitchesMigrated", 1);
  }
}

// MARK: 内置模糊音（和 Mac 版 NovaOptions.fuzzyPairs 同名同序）
// 11 对，各自一个开关，注册表 NovaFuzzy.<对>（DWORD），默认全关。
// 打开的对用逗号连起来设给会话属性 nova_fuzzy
// （lua/nova_quanpin.lua 的 fuzzy_groups），全拼、双拼都生效。
// 旧的 fuzzy_zcs 这些 Rime 选项照旧固定下发关（见 is_core_toggle）。
struct FuzzyPair {
  const char* id;
  const char* a;
  const char* b;
};

inline const FuzzyPair kFuzzyPairs[] = {
    {"z-zh", "z", "zh"},         {"c-ch", "c", "ch"},
    {"s-sh", "s", "sh"},         {"an-ang", "an", "ang"},
    {"en-eng", "en", "eng"},     {"in-ing", "in", "ing"},
    {"ian-iang", "ian", "iang"}, {"uan-uang", "uan", "uang"},
    {"n-l", "n", "l"},           {"f-h", "f", "h"},
    {"r-l", "r", "l"},
};

inline std::wstring fuzzy_value_name(const char* id) {
  std::wstring name = L"NovaFuzzy.";
  for (const char* c = id; *c; ++c)
    name += (wchar_t)*c;
  return name;
}

inline bool fuzzy_pair(const char* id) {
  return reg_dword(fuzzy_value_name(id).c_str(), 0) != 0;
}

inline void set_fuzzy_pair(const char* id, bool on) {
  set_reg_dword(fuzzy_value_name(id).c_str(), on ? 1 : 0);
}

inline std::string fuzzy_property() {
  std::string out;
  for (const auto& p : kFuzzyPairs) {
    if (!fuzzy_pair(p.id))
      continue;
    if (!out.empty())
      out += ',';
    out += p.id;
  }
  return out;
}

// 迁移时换成内置开关的模糊音插件 id
// （逗号分隔，存在 NovaFuzzySuperseded）。插件保持开着，
// 退回 1.0.6.2 时模糊音照旧有；这个版本不再加载它，
// 设置里也不列出。和 Mac 版一样。
inline bool fuzzy_superseded(const std::string& id) {
  const std::wstring all = reg_string(L"NovaFuzzySuperseded");
  std::string list;
  for (wchar_t c : all)
    list += (char)c;  // 插件 id 只有 ASCII
  size_t from = 0;
  while (from <= list.size()) {
    size_t comma = list.find(',', from);
    if (comma == std::string::npos)
      comma = list.size();
    if (list.compare(from, comma - from, id) == 0 && comma - from == id.size())
      return true;
    from = comma + 1;
  }
  return false;
}

inline void add_fuzzy_superseded(const std::string& id) {
  if (fuzzy_superseded(id))
    return;
  std::wstring all = reg_string(L"NovaFuzzySuperseded");
  if (!all.empty())
    all += L',';
  for (char c : id)
    all += (wchar_t)(unsigned char)c;
  set_reg_string(L"NovaFuzzySuperseded", all);
}

// 一个 algebra 插件的 rules.tsv 如果每条规则都是内置的某一对
// （两边不分先后），把这些对写进 out 返回 true；
// 有任何一条不是（syllable 规则、不在 11 对里的声母韵母、
// 罚分不是 1）返回 false，插件照旧按自己的规则生效。
// 和 Mac 版 NovaPluginMigration.builtinFuzzyPairs 一样。
inline bool builtin_fuzzy_pairs(const std::string& rules,
                                std::vector<std::string>* out) {
  out->clear();
  size_t start = 0;
  while (start <= rules.size()) {
    size_t end = rules.find('\n', start);
    if (end == std::string::npos)
      end = rules.size();
    std::string line = rules.substr(start, end - start);
    start = end + 1;
    const char* ws = " \t\r";
    const size_t first = line.find_first_not_of(ws);
    if (first == std::string::npos)
      continue;
    line = line.substr(first, line.find_last_not_of(ws) - first + 1);
    if (line[0] == '#')
      continue;
    std::vector<std::string> parts;
    size_t from = 0;
    for (;;) {
      const size_t tab = line.find('\t', from);
      parts.push_back(
          line.substr(from, tab == std::string::npos ? tab : tab - from));
      if (tab == std::string::npos)
        break;
      from = tab + 1;
    }
    if ((parts.size() != 3 && parts.size() != 4) ||
        (parts[0] != "initial" && parts[0] != "final"))
      return false;
    // 第 4 列是罚分（没写是 1，内置的每对也是 1）；写了别的罚分算自己写的规则。
    if (parts.size() == 4 && !parts[3].empty()) {
      char* end = nullptr;
      const double cost = strtod(parts[3].c_str(), &end);
      if (end == parts[3].c_str() || *end != '\0' || cost != 1.0)
        return false;
    }
    const FuzzyPair* hit = nullptr;
    for (const auto& p : kFuzzyPairs)
      if ((parts[1] == p.a && parts[2] == p.b) ||
          (parts[1] == p.b && parts[2] == p.a))
        hit = &p;
    if (!hit)
      return false;
    bool seen = false;
    for (const auto& id : *out)
      seen = seen || id == hit->id;
    if (!seen)
      out->push_back(hit->id);
  }
  return !out->empty();
}

// MARK: 前端自己处理的开关（不是 Rime 选项）
// 内嵌候选（nova-macos#26）：首选直接显示在输入框里。存在
// NovaInlineCandidate（DWORD）， 没设过时照旧按 weasel.yaml / 方案的
// style/inline_preedit；设过就按它：开 = inline_preedit + preedit_type
// preview。 返回 -1 没设过，0 关，1 开。
inline int inline_candidate() {
  const DWORD v = reg_dword(L"NovaInlineCandidate", 2);
  return v == 2 ? -1 : (v ? 1 : 0);
}

inline void set_inline_candidate(bool on) {
  set_reg_dword(L"NovaInlineCandidate", on ? 1 : 0);
}

// 大写锁定开着时单按 Shift：关掉大写锁定，切回中文（nova-macos#27）。默认关。
// 由输入法 DLL（WeaselTSF/KeyEventSink.cpp）处理，见 include/NovaCapsShift.h。
inline bool caps_shift_to_chinese() {
  return reg_dword(L"NovaCapsShiftToChinese", 0) != 0;
}

inline void set_caps_shift_to_chinese(bool on) {
  set_reg_dword(L"NovaCapsShiftToChinese", on ? 1 : 0);
}

// 中英切换键预设（nova-windows#34、#46）：shift / lshift / lctrl / rctrl /
// ctrl / off。实际由 default.custom.yaml 的 ascii_composer/switch_key 生效，
// 这里存选中项 id 供设置页回显。
inline std::wstring ascii_switch_key() {
  const std::wstring v = reg_string(L"NovaAsciiSwitchKey");
  return v.empty() ? L"shift" : v;
}

inline void set_ascii_switch_key(const std::wstring& id) {
  set_reg_string(L"NovaAsciiSwitchKey", id.empty() ? L"shift" : id);
}

// 自动展开备选：auto（默认）/ focus_only（仅焦点或辅码）/ off（关闭）。
inline std::wstring overview_mode() {
  // 备选展开策略已迁至插件市场（idle-reveal / last-word-alts），核心固定下发
  // auto，防止旧版残留幽灵配置。
  return L"auto";
}

inline void set_overview_mode(const std::wstring& mode) {
  const std::wstring v =
      (mode == L"focus_only" || mode == L"off") ? mode : L"auto";
  set_reg_string(L"NovaOverviewMode", v);
}

// 每页最大候选词数量（对应 Mac 版 NovaOptions.candidateCount），设给会话属性
// nova_candidate_count：默认 8，钳制在 3..9 之间。
inline DWORD candidate_count() {
  const DWORD v = reg_dword(L"NovaCandidateCount", 8);
  if (v < 3)
    return 3;
  if (v > 9)
    return 9;
  return v;
}

inline void set_candidate_count(DWORD count) {
  if (count < 3)
    count = 3;
  else if (count > 9)
    count = 9;
  set_reg_dword(L"NovaCandidateCount", count);
}

// 自定义短语默认位置（对应 Mac 版 NovaOptions.phrasesMode），设给会话属性
// nova_phrases_mode：top（默认置顶，适合快速输入）| alt（排在常用字后，挂树备选）。
inline std::wstring phrases_mode() {
  const std::wstring v = reg_string(L"NovaPhrasesMode");
  return v == L"alt" ? v : L"top";
}

inline void set_phrases_mode(const std::wstring& mode) {
  set_reg_string(L"NovaPhrasesMode", mode == L"alt" ? L"alt" : L"top");
}

// 整句输入风格（对应 Mac 版 NovaOptions.inputStyle），设给会话属性
// nova_lm_input_style，nova_lm 每一键读： edit_as_you_go
// 一边输一边选（默认，显示过的字不再被后文改掉，只标橙）；pick_at_end
// 输入完再选（每一键都可以改整句）。
inline std::wstring input_style() {
  const std::wstring v = reg_string(L"NovaInputStyle");
  return v == L"pick_at_end" ? v : L"edit_as_you_go";
}

inline void set_input_style(const std::wstring& style) {
  set_reg_string(L"NovaInputStyle",
                 style == L"pick_at_end" ? style : L"edit_as_you_go");
}

// 自动改字范围（对应 Mac 版
// NovaOptions.autoFixChars）：一边输一边选时，后文还能自动改最近几个字，
// 设给会话属性 nova_lm_auto_fix。只认 2、3、4、6，默认 2。
inline DWORD auto_fix_chars() {
  const DWORD v = reg_dword(L"NovaAutoFixChars", 2);
  return (v == 2 || v == 3 || v == 4 || v == 6) ? v : 2;
}

inline void set_auto_fix_chars(DWORD chars) {
  set_reg_dword(L"NovaAutoFixChars",
                (chars == 3 || chars == 4 || chars == 6) ? chars : 2);
}

// 推理后端（默认 cpu，不碰 GPU 驱动）：cpu / vulkan / auto。
// 环境变量 NOVA_BACKEND 可在单进程内覆盖注册表值。
inline std::wstring inference_backend() {
  const std::wstring v = reg_string(L"NovaBackend");
  if (v == L"vulkan" || v == L"auto")
    return v;
  return L"cpu";
}

inline void set_inference_backend(const std::wstring& mode) {
  const std::wstring v = (mode == L"vulkan" || mode == L"auto") ? mode : L"cpu";
  set_reg_string(L"NovaBackend", v);
}

// Vulkan GPU 设备选择策略（默认 igpu 避免唤醒笔记本独显）：
// igpu / igpu-only / dgpu / <设备序号> / <设备名子串>。
// 环境变量 NOVA_GPU_DEVICE 可在单进程内覆盖注册表值。
inline std::wstring gpu_device() {
  const std::wstring v = reg_string(L"NovaGpuDevice");
  return v.empty() ? L"igpu" : v;
}

inline void set_gpu_device(const std::wstring& dev) {
  set_reg_string(L"NovaGpuDevice", dev.empty() ? L"igpu" : dev);
}

// 候选里的光标移动：每个动作从几组键里选一组，存在注册表字符串值
// NovaKey<动作>， 设给 Rime 的是 kb_<动作>_<预设>（lua/nova_hotkeys.lua），lua
// 认的预设全都设，选中的为真。 和 Mac 版 NovaOptions.hotkeyActions 对应：Mac 用
// Option，Windows 用 Ctrl。
struct HotkeyPreset {
  const char* id;
  const wchar_t* name;
};

struct HotkeyAction {
  const char* id;
  const wchar_t* value_name;
  const wchar_t* name;
  const HotkeyPreset* presets;
  size_t preset_count;
  const char* fallback;
  // lua 认的全部预设（包括这里不提供的），没选的都设成假。
  const char* const* rime_presets;
  size_t rime_preset_count;
};

inline const HotkeyPreset kArrowPresets[] = {{"plain", L"← →"},
                                             {"ctrl", L"Ctrl+← →"},
                                             {"shift", L"Shift+← →"}};
inline const HotkeyPreset kFocusPresets[] = {{"tab", L"Tab（只往后）"},
                                             {"plain", L"→ / ←"},
                                             {"ctrl", L"Ctrl+→ / Ctrl+←"},
                                             {"shift", L"Shift+→ / Shift+←"}};
inline const HotkeyPreset kResizePresets[] = {
    {"brackets", L"[ ]"},
    {"comma", L", .（这时 , . 不翻页）"}};
inline const char* const kRimeArrow[] = {"plain", "alt", "ctrl", "shift"};
inline const char* const kRimeFocus[] = {"tab", "shift", "alt", "ctrl",
                                         "plain"};
inline const char* const kRimeResize[] = {"brackets", "comma", "shift"};

inline const HotkeyAction kHotkeys[] = {
    {"letter", L"NovaKeyLetter", L"移一个字母", kArrowPresets,
     std::size(kArrowPresets), "plain", kRimeArrow, std::size(kRimeArrow)},
    {"syllable", L"NovaKeySyllable", L"移一个音节", kArrowPresets,
     std::size(kArrowPresets), "ctrl", kRimeArrow, std::size(kRimeArrow)},
    {"focus", L"NovaKeyFocus", L"移到后一个 / 前一个词", kFocusPresets,
     std::size(kFocusPresets), "tab", kRimeFocus, std::size(kRimeFocus)},
    {"resize", L"NovaKeyResize", L"候选列中词组切分调整", kResizePresets,
     std::size(kResizePresets), "brackets", kRimeResize,
     std::size(kRimeResize)},
};

// 选中的预设下标；注册表没设过或值不认识就是默认。
inline size_t hotkey(const HotkeyAction& a) {
  const std::wstring v = reg_string(a.value_name);
  for (size_t i = 0; i < a.preset_count; ++i)
    if (v == std::wstring(a.presets[i].id,
                          a.presets[i].id + strlen(a.presets[i].id)))
      return i;
  for (size_t i = 0; i < a.preset_count; ++i)
    if (strcmp(a.presets[i].id, a.fallback) == 0)
      return i;
  return 0;
}

// 被别的动作占着时返回那个动作，不改。
inline const HotkeyAction* set_hotkey(const HotkeyAction& a, size_t preset) {
  if (preset >= a.preset_count)
    return nullptr;
  const char* id = a.presets[preset].id;
  for (const auto& other : kHotkeys)
    if (&other != &a && strcmp(other.presets[hotkey(other)].id, id) == 0)
      return &other;
  set_reg_string(a.value_name, std::wstring(id, id + strlen(id)));
  return nullptr;
}

// 菜单命令是 Nova 的选项就改注册表并返回 true。
inline bool handle_menu(UINT id) {
  for (const auto& l : kLayouts)
    if (l.menu_id == id) {
      set_layout(l.key);
      return true;
    }
  for (const auto& t : kToggles)
    if (is_core_toggle(t.option) && t.menu_id == id) {
      set_toggle(t, !toggle(t));
      return true;
    }
  return false;
}

// 弹出菜单前按注册表打勾。CheckMenuItem 按命令号找，子菜单里的也找得到。
inline void check_menu(HMENU menu) {
  // 用的是菜单里没有的方案（智能ABC、导入的……）时一项都不勾。
  const std::wstring cur = layout();
  UINT cur_id = 0;
  for (const auto& l : kLayouts)
    if (cur == l.key)
      cur_id = l.menu_id;
  if (cur_id)
    CheckMenuRadioItem(menu, ID_NOVA_LAYOUT_ZRM, ID_NOVA_LAYOUT_QUANPIN, cur_id,
                       MF_BYCOMMAND);
  else
    for (const auto& l : kLayouts)
      CheckMenuItem(menu, l.menu_id, MF_BYCOMMAND | MF_UNCHECKED);
  for (const auto& t : kToggles)
    if (is_core_toggle(t.option))
      CheckMenuItem(menu, t.menu_id,
                    MF_BYCOMMAND | (toggle(t) ? MF_CHECKED : MF_UNCHECKED));
}

// 即时造短语快捷键（仅在预编辑态生效；vk == 0 表示禁用；默认 Ctrl+Shift+;，避开
// Alt 防误唤菜单快捷键提示）。
struct AddPhraseHotkey {
  static constexpr UINT kDefaultVk = VK_OEM_1;
  static constexpr UINT kDefaultMod = MOD_CONTROL | MOD_SHIFT;
  UINT vk = kDefaultVk;
  UINT mod = kDefaultMod;
  bool enabled() const {
    return vk != 0 && (mod & (MOD_CONTROL | MOD_ALT)) != 0;
  }
};

inline AddPhraseHotkey add_phrase_hotkey() {
  AddPhraseHotkey hk;
  HKEY h = NULL;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, WEASEL_REG_KEY, 0, KEY_READ, &h) ==
      ERROR_SUCCESS) {
    DWORD v = 0, sz = sizeof(v), type = 0;
    if (RegQueryValueExW(h, L"AddPhraseHotkeyVk", nullptr, &type, (LPBYTE)&v,
                         &sz) == ERROR_SUCCESS &&
        type == REG_DWORD) {
      hk.vk = static_cast<UINT>(v);
    }
    sz = sizeof(v);
    if (RegQueryValueExW(h, L"AddPhraseHotkeyMod", nullptr, &type, (LPBYTE)&v,
                         &sz) == ERROR_SUCCESS &&
        type == REG_DWORD) {
      hk.mod = static_cast<UINT>(v);
    }
    RegCloseKey(h);
  }
  return hk;
}

inline void set_add_phrase_hotkey(UINT vk, UINT mod) {
  HKEY h = NULL;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, WEASEL_REG_KEY, 0, nullptr, 0,
                      KEY_WRITE, nullptr, &h, nullptr) == ERROR_SUCCESS) {
    DWORD v1 = vk, v2 = mod;
    RegSetValueExW(h, L"AddPhraseHotkeyVk", 0, REG_DWORD, (const BYTE*)&v1,
                   sizeof(v1));
    RegSetValueExW(h, L"AddPhraseHotkeyMod", 0, REG_DWORD, (const BYTE*)&v2,
                   sizeof(v2));
    RegCloseKey(h);
  }
}

inline std::wstring format_add_phrase_hotkey(const AddPhraseHotkey& hk) {
  if (!hk.enabled())
    return L"已禁用";
  std::wstring s;
  if (hk.mod & MOD_CONTROL)
    s += L"Ctrl+";
  if (hk.mod & MOD_ALT)
    s += L"Alt+";
  if (hk.mod & MOD_SHIFT)
    s += L"Shift+";
  if ((hk.vk >= 'A' && hk.vk <= 'Z') || (hk.vk >= '0' && hk.vk <= '9')) {
    s.push_back(static_cast<wchar_t>(hk.vk));
  } else {
    const wchar_t* oem = nullptr;
    switch (hk.vk) {
      case VK_OEM_1:
        oem = L";";
        break;
      case VK_OEM_7:
        oem = L"'";
        break;
      case VK_OEM_COMMA:
        oem = L",";
        break;
      case VK_OEM_PERIOD:
        oem = L".";
        break;
      case VK_OEM_2:
        oem = L"/";
        break;
      case VK_OEM_MINUS:
        oem = L"-";
        break;
      case VK_OEM_PLUS:
        oem = L"=";
        break;
      case VK_OEM_4:
        oem = L"[";
        break;
      case VK_OEM_6:
        oem = L"]";
        break;
      default:
        break;
    }
    if (oem) {
      s += oem;
    } else {
      wchar_t buf[32] = {};
      UINT sc = MapVirtualKeyW(hk.vk, MAPVK_VK_TO_VSC);
      if (GetKeyNameTextW(static_cast<LONG>(sc << 16), buf, 32) > 0)
        s += buf;
      else
        s += L"VK(" + std::to_wstring(hk.vk) + L")";
    }
  }
  return s;
}

// 离线语音输入（NovaVoice.exe，独立进程，宿主零音频/零推理/零联网）。
inline bool voice_enabled() {
  DWORD v = 0, len = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, L"NovaVoiceEnabled",
                   RRF_RT_REG_DWORD, NULL, &v, &len) == ERROR_SUCCESS)
    return v != 0;
  return false;
}

inline void set_voice_enabled(bool on) {
  HKEY h = NULL;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, WEASEL_REG_KEY, 0, NULL, 0, KEY_WRITE,
                      NULL, &h, NULL) == ERROR_SUCCESS) {
    DWORD v = on ? 1 : 0;
    RegSetValueExW(h, L"NovaVoiceEnabled", 0, REG_DWORD, (const BYTE*)&v,
                   sizeof(v));
    RegCloseKey(h);
  }
}

inline std::wstring voice_hotkey() {
  wchar_t buf[32] = {0};
  DWORD len = sizeof(buf);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, L"NovaVoiceHotkey",
                   RRF_RT_REG_SZ, NULL, buf, &len) == ERROR_SUCCESS &&
      (wcscmp(buf, L"right_alt") == 0 || wcscmp(buf, L"right_ctrl") == 0))
    return buf;
  return L"right_alt";
}

inline void set_voice_hotkey(const wchar_t* key) {
  if (!key || (wcscmp(key, L"right_alt") != 0 && wcscmp(key, L"right_ctrl") != 0))
    return;
  HKEY h = NULL;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, WEASEL_REG_KEY, 0, NULL, 0, KEY_WRITE,
                      NULL, &h, NULL) == ERROR_SUCCESS) {
    RegSetValueExW(h, L"NovaVoiceHotkey", 0, REG_SZ, (const BYTE*)key,
                   (DWORD)((wcslen(key) + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
  }
}

inline bool voice_use_learned() {
  DWORD v = 0, len = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, L"NovaVoiceUseLearned",
                   RRF_RT_REG_DWORD, NULL, &v, &len) == ERROR_SUCCESS)
    return v != 0;
  return true;
}

inline void set_voice_use_learned(bool on) {
  HKEY h = NULL;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, WEASEL_REG_KEY, 0, NULL, 0, KEY_WRITE,
                      NULL, &h, NULL) == ERROR_SUCCESS) {
    DWORD v = on ? 1 : 0;
    RegSetValueExW(h, L"NovaVoiceUseLearned", 0, REG_DWORD, (const BYTE*)&v,
                   sizeof(v));
    RegCloseKey(h);
  }
}

inline bool voice_polish() {
  DWORD v = 0, len = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER, WEASEL_REG_KEY, L"NovaVoicePolish",
                   RRF_RT_REG_DWORD, NULL, &v, &len) == ERROR_SUCCESS)
    return v != 0;
  return true;
}

inline void set_voice_polish(bool on) {
  HKEY h = NULL;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, WEASEL_REG_KEY, 0, NULL, 0, KEY_WRITE,
                      NULL, &h, NULL) == ERROR_SUCCESS) {
    DWORD v = on ? 1 : 0;
    RegSetValueExW(h, L"NovaVoicePolish", 0, REG_DWORD, (const BYTE*)&v,
                   sizeof(v));
    RegCloseKey(h);
  }
}

}  // namespace nova
