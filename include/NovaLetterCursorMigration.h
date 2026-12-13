#pragma once

#include <NovaPlugins.h>
#ifdef _WIN32
#include <NovaOptions.h>
#endif

namespace nova {

// nullopt means the DWORD was absent (or could not be read), never a getter
// default.
struct LegacyLetterCursorSettings {
  std::optional<std::uint32_t> modifier;
  std::optional<std::uint32_t> mode;
  std::optional<std::uint32_t> scope;
  std::optional<std::uint32_t> hook;
  std::optional<std::uint32_t> priority;
};

struct LetterCursorMigrationResult {
  std::map<std::string, std::string> values;
  bool changed = false;
  bool saved = false;
  // True only when a missing TSV modifier was populated from legacy Ctrl+Alt.
  bool legacy_ctrl_alt_disabled = false;
};

// Pure merge: TSV presence wins, including an explicitly empty value.
inline LetterCursorMigrationResult MergeLegacyLetterCursorSettings(
    const std::map<std::string, std::string>& existing,
    const LegacyLetterCursorSettings& legacy) {
  LetterCursorMigrationResult result;
  result.values = existing;
  const auto insert = [&](const char* key, const char* value) {
    const bool added = result.values.emplace(key, value).second;
    result.changed = result.changed || added;
    return added;
  };

  if (legacy.modifier) {
    switch (*legacy.modifier) {
      case 0:
        insert("modifier", "off");
        break;
      case 4:
        insert("modifier", "ctrl");
        break;
      case 8:
        insert("modifier", "alt");
        break;
      case 12:
        result.legacy_ctrl_alt_disabled = insert("modifier", "off");
        break;
    }
  }
  if (legacy.mode && *legacy.mode <= 2) {
    const char* modes[] = {"any", "before", "after"};
    insert("mode", modes[*legacy.mode]);
  }
  if (legacy.scope && *legacy.scope <= 1)
    insert("scope", *legacy.scope == 0 ? "matched" : "all");

  // An explicit Hook DWORD takes precedence; Priority only supplies a missing
  // Hook.
  const auto hook = legacy.hook ? legacy.hook : legacy.priority;
  if (hook && *hook <= 1)
    insert("hook", *hook == 0 ? "off" : "normal");
  // 旧版本把 hook 存成布尔字符串；三态下拉只认 off/normal/elevated，这里就地归一。
  const auto hook_value = result.values.find("hook");
  if (hook_value != result.values.end()) {
    if (hook_value->second == "true") {
      hook_value->second = "normal";
      result.changed = true;
    } else if (hook_value->second == "false") {
      hook_value->second = "off";
      result.changed = true;
    }
  }
  return result;
}

// enabled must mean this installed, usable plugin is in the selected hook list.
// No legacy values means no file; remaining defaults belong to the manifest.
inline LetterCursorMigrationResult MigrateLetterCursorSettings(
    const std::filesystem::path& userRoot,
    bool enabled,
    const LegacyLetterCursorSettings& legacy) {
  if (!enabled || userRoot.empty())
    return {};
  auto result = MergeLegacyLetterCursorSettings(
      nova_plugins::load_plugin_settings(userRoot, "keymap-letter-cursor"),
      legacy);
  if (result.changed)
    result.saved = nova_plugins::save_plugin_settings(
        userRoot, "keymap-letter-cursor", result.values);
  return result;
}

inline LegacyLetterCursorSettings ReadLegacyLetterCursorSettings() {
  LegacyLetterCursorSettings legacy;
#ifdef _WIN32
  const auto read = [](const wchar_t* name) -> std::optional<std::uint32_t> {
    DWORD value = 0;
    for (REGSAM view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY})
      if (read_letter_jump_view(name, view, value))
        return value;
    return std::nullopt;
  };
  legacy.modifier = read(L"NovaLetterJumpModifier");
  legacy.mode = read(L"NovaLetterJumpMode");
  legacy.scope = read(L"NovaLetterJumpScope");
  legacy.hook = read(L"NovaLetterJumpHook");
  legacy.priority = read(L"NovaLetterJumpPriority");
#endif
  return legacy;
}

inline LetterCursorMigrationResult MigrateLetterCursorSettings(
    const std::filesystem::path& userRoot,
    bool enabled) {
  if (!enabled || userRoot.empty())
    return {};
  return MigrateLetterCursorSettings(userRoot, enabled,
                                     ReadLegacyLetterCursorSettings());
}

}  // namespace nova
