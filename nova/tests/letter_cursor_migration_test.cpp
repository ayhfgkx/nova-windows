// VS Developer Prompt: cl /utf-8 /std:c++17 /EHsc /W4 /WX /wd4310 /Iinclude /Iresource
//   nova/tests/letter_cursor_migration_test.cpp advapi32.lib /Fe:migration-test.exe
// /wd4310 permits the existing SHA-256 padding byte cast in NovaPlugins.h.
// Run with an absent scratch directory argument; tests never query the registry.
#include <NovaLetterCursorMigration.h>

#include <cstdio>

namespace fs = std::filesystem;
using Legacy = nova::LegacyLetterCursorSettings;
using Values = std::map<std::string, std::string>;

static int checks = 0, failures = 0;
#define EXPECT(condition)                                                \
  do {                                                                   \
    ++checks;                                                            \
    if (!(condition)) {                                                  \
      std::printf("FAIL line %d: %s\n", __LINE__, #condition);           \
      ++failures;                                                        \
    }                                                                    \
  } while (0)

static void test_merge() {
  const auto absent = nova::MergeLegacyLetterCursorSettings({}, {});
  EXPECT(absent.values.empty() && !absent.changed && !absent.saved);
  EXPECT(!absent.legacy_ctrl_alt_disabled);

  const std::pair<std::uint32_t, const char*> modifiers[] = {
      {0, "off"}, {4, "ctrl"}, {8, "alt"}, {12, "off"}};
  for (const auto& item : modifiers) {
    Legacy source;
    source.modifier = item.first;
    const auto result = nova::MergeLegacyLetterCursorSettings({}, source);
    EXPECT(result.changed && result.values.size() == 1);
    EXPECT(result.values.at("modifier") == item.second);
    EXPECT(result.legacy_ctrl_alt_disabled == (item.first == 12));
  }
  const char* modes[] = {"any", "before", "after"};
  for (std::uint32_t mode = 0; mode < 3; ++mode) {
    Legacy source;
    source.mode = mode;
    const auto result = nova::MergeLegacyLetterCursorSettings({}, source);
    EXPECT(result.values.size() == 1 && result.values.at("mode") == modes[mode]);
  }
  for (std::uint32_t scope = 0; scope < 2; ++scope) {
    Legacy source;
    source.scope = scope;
    const auto result = nova::MergeLegacyLetterCursorSettings({}, source);
    EXPECT(result.values.size() == 1);
    EXPECT(result.values.at("scope") == (scope == 0 ? "matched" : "all"));
  }

  Legacy source;
  source.modifier = 12;
  source.mode = 2;
  source.scope = 1;
  source.hook = 1;
  source.priority = 1;
  const Values existing = {{"modifier", "alt"}, {"mode", ""},
                           {"scope", "matched"}, {"hook", "off"},
                           {"elevated", "false"}, {"custom", "keep"}};
  const auto kept = nova::MergeLegacyLetterCursorSettings(existing, source);
  EXPECT(kept.values == existing && !kept.changed);
  EXPECT(!kept.legacy_ctrl_alt_disabled);
  const auto partial = nova::MergeLegacyLetterCursorSettings({{"mode", "before"}}, source);
  EXPECT(partial.changed && partial.values.at("mode") == "before");
  EXPECT(partial.values.at("modifier") == "off" && partial.legacy_ctrl_alt_disabled);
  EXPECT(partial.values.count("elevated") == 0 && partial.values.count("admin") == 0);
  EXPECT(!nova::MergeLegacyLetterCursorSettings(partial.values, source).changed);

  Legacy invalid;
  invalid.modifier = 99;
  invalid.mode = 3;
  invalid.scope = 2;
  invalid.hook = 2;
  invalid.priority = 1;
  EXPECT(nova::MergeLegacyLetterCursorSettings({}, invalid).values.empty());

  Legacy hook;
  hook.hook = 0;
  hook.priority = 1;
  EXPECT(nova::MergeLegacyLetterCursorSettings({}, hook).values.at("hook") == "off");
  hook.hook = 1;
  hook.priority = 0;
  EXPECT(nova::MergeLegacyLetterCursorSettings({}, hook).values.at("hook") == "normal");
  hook.hook.reset();
  EXPECT(nova::MergeLegacyLetterCursorSettings({}, hook).values.at("hook") == "off");
  hook.priority = 1;
  const auto fallback = nova::MergeLegacyLetterCursorSettings({}, hook);
  EXPECT(fallback.values == Values({{"hook", "normal"}}));
  hook.priority = 2;
  EXPECT(nova::MergeLegacyLetterCursorSettings({}, hook).values.empty());
}

static void test_storage(const fs::path& root) {
  Legacy source;
  source.modifier = 12;
  source.mode = 0;
  source.scope = 0;
  source.priority = 1;
  const auto disabledRoot = root / "disabled";
  const auto disabled = nova::MigrateLetterCursorSettings(disabledRoot, false, source);
  EXPECT(!disabled.changed && !disabled.saved && !fs::exists(disabledRoot));
  // The public entry must return before its registry reader when disabled.
  EXPECT(!nova::MigrateLetterCursorSettings(disabledRoot, false).changed);
  EXPECT(!fs::exists(disabledRoot));
  EXPECT(!nova::MigrateLetterCursorSettings({}, true, source).changed);

  const auto freshRoot = root / "fresh";
  const auto absent = nova::MigrateLetterCursorSettings(freshRoot, true, Legacy{});
  EXPECT(!absent.changed && !absent.saved && !fs::exists(freshRoot));

  const auto migratedRoot = root / "migrated";
  const auto migrated = nova::MigrateLetterCursorSettings(migratedRoot, true, source);
  EXPECT(migrated.changed && migrated.saved && migrated.legacy_ctrl_alt_disabled);
  const Values expected = {{"modifier", "off"}, {"mode", "any"},
                           {"scope", "matched"}, {"hook", "normal"}};
  EXPECT(nova_plugins::load_plugin_settings(migratedRoot, "keymap-letter-cursor") == expected);
  const auto repeated = nova::MigrateLetterCursorSettings(migratedRoot, true, source);
  EXPECT(!repeated.changed && !repeated.saved && !repeated.legacy_ctrl_alt_disabled);

  const auto oneRoot = root / "one-setting";
  Legacy one;
  one.mode = 1;
  EXPECT(nova::MigrateLetterCursorSettings(oneRoot, true, one).saved);
  EXPECT(nova_plugins::load_plugin_settings(oneRoot, "keymap-letter-cursor") ==
         Values({{"mode", "before"}}));

  const auto existingRoot = root / "existing";
  const Values existing = {{"modifier", "ctrl"}, {"mode", "after"},
                           {"scope", "all"}, {"hook", "false"},
                           {"elevated", "true"}, {"custom", "untouched"}};
  EXPECT(nova_plugins::save_plugin_settings(existingRoot, "keymap-letter-cursor", existing));
  const auto file = existingRoot / "plugin_settings" / "keymap-letter-cursor.tsv";
  std::string before, after;
  EXPECT(nova_plugins::read_file(file, &before));
  // 旧布尔值会被就地归一成三态值，所以这里必须发生一次写入。
  const auto kept = nova::MigrateLetterCursorSettings(existingRoot, true, source);
  EXPECT(kept.changed && kept.saved && !kept.legacy_ctrl_alt_disabled);
  EXPECT(nova_plugins::read_file(file, &after) && before != after);
  EXPECT(kept.values.at("hook") == "off" &&
         kept.values.at("custom") == "untouched" &&
         kept.values.at("modifier") == "ctrl");

  const auto blockedRoot = root / "not-a-directory";
  EXPECT(nova_plugins::write_file(blockedRoot, "fixture"));
  const auto failed = nova::MigrateLetterCursorSettings(blockedRoot, true, source);
  EXPECT(failed.changed && !failed.saved);
}

int main(int argc, char** argv) {
  if (argc != 2) {
    std::printf("usage: letter_cursor_migration_test <absent scratch directory>\n");
    return 2;
  }
  const auto root = fs::absolute(fs::u8path(argv[1]));
  if (!fs::create_directory(root)) {
    std::printf("scratch directory must not already exist\n");
    return 2;
  }
  test_merge();
  test_storage(root);
  // Only remove the exact scratch directory created and owned by this run.
  fs::remove_all(root);
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
