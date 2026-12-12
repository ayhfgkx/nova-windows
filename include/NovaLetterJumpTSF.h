#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace nova::tsf {

enum LetterJumpModifier : unsigned {
  kNoModifier = 0,
  kControl = 1,
  kAlt = 2,
  kShift = 4,
  kWindows = 8,
  kAltGr = 16,
};

inline bool LetterJumpLower(wchar_t c) {
  return c >= L'a' && c <= L'z';
}

inline bool LetterJumpNumber(std::wstring_view text,
                             std::size_t limit,
                             std::size_t& value) {
  if (text.empty())
    return false;
  std::size_t parsed = 0;
  for (const wchar_t c : text) {
    if (c < L'0' || c > L'9' || parsed > limit / 10 ||
        (parsed == limit / 10 &&
         static_cast<std::size_t>(c - L'0') > limit % 10))
      return false;
    parsed = parsed * 10 + static_cast<std::size_t>(c - L'0');
  }
  value = parsed;
  return true;
}

struct LetterJumpCandidateSets {
  std::array<bool, 26> any{};
  std::array<bool, 26> initials{};

  const std::array<bool, 26>& forMode(unsigned mode) const {
    return mode == 0 ? any : initials;
  }
};

inline LetterJumpCandidateSets LetterJumpCandidateLetters(
    std::wstring_view tree,
    std::wstring_view input,
    std::wstring_view raw,
    std::wstring_view map_text) {
  LetterJumpCandidateSets letters{};
  if (input.empty())
    return letters;
  // 定位能力由**输入结构**决定,和引擎 HandleLetterJump 用同一套规则:
  // 两键音节(可带最多两个大写辅助码)或单键未完成音节,取其原始首字母。
  // 候选区间不能作为判据 —— 未识别的块(例如 abc)和还在打的尾巴都不在任何
  // 候选里,但引擎照样能给它们算落点,所以它们也必须可定位(与接管范围无关)。
  // 候选树必须可解析:空树或坏行意味着引擎不会给出任何落点,这时集合必须为空,
  // 否则门禁会替一个跳不动的状态吞掉字母。
  if (tree.empty())
    return letters;
  {
    bool any_row = false;
    for (std::size_t line = 0; line < tree.size();) {
      const std::size_t nl = tree.find(L'\n', line);
      std::wstring_view row(tree.data() + line,
                            (nl == tree.npos ? tree.size() : nl) - line);
      line = nl == tree.npos ? tree.size() : nl + 1;
      if (!row.empty() && row.back() == L'\r')
        row.remove_suffix(1);
      if (row.empty())
        return {};
      const std::size_t t1 = row.find(L'\t');
      const std::size_t t2 = t1 == row.npos ? t1 : row.find(L'\t', t1 + 1);
      const std::size_t t3 = t2 == row.npos ? t2 : row.find(L'\t', t2 + 1);
      const std::size_t t4 = t3 == row.npos ? t3 : row.find(L'\t', t3 + 1);
      if (t1 == row.npos || t2 == row.npos || t3 == row.npos ||
          t4 == row.npos || t4 + 1 > row.size())
        return {};
      std::size_t from = 0, to = 0;
      if (!LetterJumpNumber(row.substr(t1 + 1, t2 - t1 - 1), input.size(),
                            from) ||
          !LetterJumpNumber(row.substr(t2 + 1, t3 - t2 - 1), input.size(),
                            to) ||
          from > to)
        return {};
      any_row = true;
    }
    if (!any_row)
      return letters;
  }

  const bool mapped = !raw.empty();
  if (!mapped)
    raw = input;
  std::vector<std::size_t> mapping;
  if (mapped) {
    std::size_t start_at = 0;
    do {
      const std::size_t comma = map_text.find(L',', start_at);
      std::size_t position = 0;
      if (!LetterJumpNumber(
              map_text.substr(
                  start_at, comma == map_text.npos ? comma : comma - start_at),
              raw.size(), position) ||
          (!mapping.empty() && position < mapping.back()))
        return letters;
      mapping.push_back(position);
      if (comma == map_text.npos)
        break;
      start_at = comma + 1;
    } while (mapping.size() <= input.size() + 1);
    if (mapping.size() != input.size() + 1 || mapping.front() != 0 ||
        raw.find_first_not_of(L'\'', mapping.back()) != raw.npos)
      return letters;
  } else {
    mapping.resize(input.size() + 1);
    for (std::size_t i = 0; i < mapping.size(); ++i)
      mapping[i] = i;
  }

  for (std::size_t begin = 0; begin < input.size();) {
    std::size_t end = begin + 1;
    if (!LetterJumpLower(input[begin])) {
      ++begin;
      continue;
    }
    if (end < input.size() &&
        (LetterJumpLower(input[end]) || input[end] == L'V')) {
      ++end;
      for (int aux = 0; aux < 2 && end < input.size() && input[end] >= L'A' &&
                        input[end] <= L'Z';
           ++aux, ++end) {
      }
    }
    std::size_t initial = mapping[begin];
    const std::size_t raw_end = mapping[end];
    while (initial < raw_end && raw[initial] == L'\'')
      ++initial;
    if (initial < raw_end && LetterJumpLower(raw[initial]))
      letters.initials[static_cast<std::size_t>(raw[initial] - L'a')] = true;
    begin = end;
  }
  // 任意字母模式:输入里出现过的每个字母都能定位(引擎 mode 0 也是这么找的)。
  for (std::size_t at = 0; at < raw.size(); ++at)
    if (LetterJumpLower(raw[at]))
      letters.any[static_cast<std::size_t>(raw[at] - L'a')] = true;
  return letters;
}

inline std::array<bool, 26> LetterJumpCandidateInitials(
    std::wstring_view tree,
    std::wstring_view input,
    std::wstring_view raw,
    std::wstring_view map_text) {
  return LetterJumpCandidateLetters(tree, input, raw, map_text).initials;
}

inline bool ExactLetterJumpModifier(unsigned configured, unsigned physical) {
  return (configured == kControl || configured == kAlt ||
          configured == (kControl | kAlt)) &&
         physical == configured;
}

inline bool CanDispatchPreservedLetterJump(bool owned,
                                           bool authorized,
                                           unsigned ownerModifier,
                                           unsigned physicalModifier) {
  return owned && authorized &&
         ExactLetterJumpModifier(ownerModifier, physicalModifier);
}

// Pair callback phases by scan/extended identity, never repeat count or time.
// Preserved has no event id, so P-only repeat boundaries are unobservable.
class LetterJumpDispatch {
 public:
  enum class Phase { Test, Real, Preserved };
  bool claim(unsigned letter,
             Phase phase,
             std::uint32_t keyInfo = 0,
             unsigned modifier = 0) {
    Event& event = events_[letter];
    // shortcut: P has no event id; pair one P with a T/R cycle, then treat P as
    // a new repeat. Repeated same-phase bit30 probes are indistinguishable from
    // real repeats.
    const bool keyboardPhase = phase != Phase::Preserved;
    if (event.active) {
      if (event.modifier != modifier)
        return false;
      if (keyboardPhase && event.hasKeyInfo && !SameKey(event.keyInfo, keyInfo))
        return false;
      if (phase == Phase::Preserved) {
        if (!event.preserved) {
          event.preserved = true;
          return false;
        }
      } else if (!event.hasKeyInfo || SameKey(event.keyInfo, keyInfo)) {
        const bool seen = phase == Phase::Test ? event.test : event.real;
        if (!seen) {
          event.test |= phase == Phase::Test;
          event.real |= phase == Phase::Real;
          Remember(event, keyInfo);
          return false;
        }
        if (!(keyInfo & 0x40000000u))
          return false;
      }
    }
    event = {};
    event.active = true;

    event.test = phase == Phase::Test;
    event.real = phase == Phase::Real;
    event.preserved = phase == Phase::Preserved;
    event.modifier = modifier;
    if (keyboardPhase)
      Remember(event, keyInfo);
    return true;
  }
  bool held(unsigned letter) const { return events_[letter].active; }
  // 这次按键是不是和记着的那次同一个物理键(扫描码/扩展位一致)。
  // 路由用它区分「同一次按下的第二阶段」和「真的又按了一次」——
  // 后者绝不能吞,否则快速连打同一个字母就会丢字。
  bool sameKey(unsigned letter, std::uint32_t keyInfo) const {
    const Event& event = events_[letter];
    return event.active &&
           (!event.hasKeyInfo || SameKey(event.keyInfo, keyInfo));
  }
  unsigned modifier(unsigned letter) const { return events_[letter].modifier; }
  bool paired(unsigned letter, Phase phase, std::uint32_t keyInfo) const {
    const Event& event = events_[letter];
    return event.active && phase != Phase::Preserved &&
           (!event.hasKeyInfo || SameKey(event.keyInfo, keyInfo)) &&
           !(phase == Phase::Test ? event.test : event.real);
  }
  void release(unsigned letter) { events_[letter] = {}; }
  void release(unsigned letter, std::uint32_t keyInfo) {
    Event& event = events_[letter];
    if (!event.hasKeyInfo || SameKey(event.keyInfo, keyInfo))
      event = {};
  }
  void clear() { events_ = {}; }

 private:
  struct Event {
    bool active = false, test = false, real = false, preserved = false;
    bool hasKeyInfo = false;
    unsigned modifier = 0;
    std::uint32_t keyInfo = 0;
  };
  static constexpr std::uint32_t kKeyIdentityMask = 0x01ff0000u;
  static bool SameKey(std::uint32_t a, std::uint32_t b) {
    return (a & kKeyIdentityMask) == (b & kKeyIdentityMask);
  }
  static void Remember(Event& event, std::uint32_t keyInfo) {
    event.keyInfo = keyInfo;
    event.hasKeyInfo = true;
  }
  std::array<Event, 26> events_{};
};

}  // namespace nova::tsf
