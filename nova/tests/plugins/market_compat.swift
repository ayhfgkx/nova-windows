import Foundation

@main
struct CompatibilityTest {
  static func main() throws {
    let data = try Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1]))
    let registry = try JSONDecoder().decode(MarketRegistry.self, from: data)
    let font = registry.plugins.first { $0.id == "font-plangothic" }!
    let mode = registry.plugins.first { $0.id == "mode-switch" }!
    precondition(!font.supportsBuild("1.0.6.3", suffix: "beta.5"))
    precondition(font.supportsBuild("1.0.6.3", suffix: "beta.6"))
    precondition(!mode.supportsBuild("1.0.6.3-beta.1"))
    precondition(mode.supportsBuild("1.0.6.3-beta.2"))
    let fixture = """
    {"plugins":[
      {"id":"legacy"},
      {"id":"unknown","compat":{"macos":"1.0.6","requires":["unreleased"]}},
      {"id":"bad","compat":null},
      {"id":"bad-list","compat":{"macos":"1.0.6","requires":[4]}},
      {"id":"skin","compat":{"macos":"1.0.6.3-beta.6","requires":["theme:skin-v1"]}}
    ]}
    """
    let items = try JSONDecoder().decode(MarketRegistry.self, from: Data(fixture.utf8)).plugins
    precondition(items.filter { $0.supportsBuild("1.0.6.3-beta.5") }.map { $0.id } == ["legacy"])
    precondition(items.filter { $0.supportsBuild("1.0.6.3-beta.10") }.map { $0.id } == ["legacy","skin"])

    let preview = try Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[2]))
    let hooks = try JSONDecoder().decode(MarketRegistry.self, from: preview).plugins
    let ids = ["aux-code-hint", "keymap-letter-cursor"]
    precondition(hooks.filter { $0.supportsBuild("1.0.6.3", suffix: "beta.8") }.isEmpty)
    for suffix in ["beta.10", ""] {
      precondition(hooks.filter { $0.supportsBuild("1.0.6.3", suffix: suffix) }.map { $0.id }.sorted() == ids)
    }
  }
}
