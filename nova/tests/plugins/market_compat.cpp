#include "NovaMarketplace.h"
#include <cassert>
#include <fstream>
#include <iterator>
#include <set>

int main(int argc, char** argv) {
  assert(argc == 3);
  std::ifstream file(argv[1]);
  std::string json((std::istreambuf_iterator<char>(file)), {});
  nova_market::MarketRegistry registry;
  std::string error;
  assert(nova_market::parse_registry_json(json, &registry, &error));
  int found = 0;
  for (const auto& entry : registry.plugins) {
    if (entry.id == "font-plangothic") {
      assert(!entry.supports_build("1.0.6.3-beta.4"));
      assert(entry.supports_build("1.0.6.3-beta.8"));
      ++found;
    }
    if (entry.id == "mode-switch") {
      assert(!entry.supports_build("1.0.6.3-beta.1"));
      assert(entry.supports_build("1.0.6.3-beta.2"));
      ++found;
    }
  }
  assert(found == 2);
  assert(nova_market::parse_registry_json(R"({"plugins":[
    {"id":"legacy"},
    {"id":"unknown","compat":{"windows":"1.0.6","requires":["unreleased"]}},
    {"id":"bad","compat":null},
    {"id":"bad-list","compat":{"windows":"1.0.6","requires":[4]}},
    {"id":"skin","compat":{"windows":"1.0.6.3-beta.8","requires":["theme:skin-v1"]}}
  ]})", &registry, &error));
  assert(registry.plugins.size() == 2 && registry.plugins.front().id == "legacy");
  const auto& skin = registry.plugins.back();
  assert(skin.id == "skin" && !skin.supports_build("1.0.6.3-beta.4"));
  assert(skin.supports_build("1.0.6.3-beta.10"));

  std::ifstream fixtures(argv[2]);
  std::string preview((std::istreambuf_iterator<char>(fixtures)), {});
  assert(nova_market::parse_registry_json(preview, &registry, &error));
  std::set<std::string> ids;
  for (const auto& entry : registry.plugins) {
    assert(!entry.supports_build("1.0.6.3-beta.8"));
    assert(entry.supports_build("1.0.6.3-beta.10"));
    assert(entry.supports_build("1.0.6.3"));
    ids.insert(entry.id);
  }
  assert(ids == std::set<std::string>({"aux-code-hint", "keymap-letter-cursor"}));
}
