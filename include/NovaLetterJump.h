#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace nova {

inline bool LetterJumpPosition(std::string_view text,
                               size_t limit,
                               size_t& out) {
  if (text.empty())
    return false;
  size_t value = 0;
  for (char c : text) {
    if (c < '0' || c > '9' || value > limit / 10 ||
        (value == limit / 10 && size_t(c - '0') > limit % 10))
      return false;
    value = value * 10 + (c - '0');
  }
  out = value;
  return true;
}

// Mode 0: any letter; 1: before the syllable; 2: after the syllable.
// The raw/code mapping comes from the active full/double-pinyin processor.
template <typename Api, typename Session>
bool HandleLetterJump(Api* api,
                      Session session,
                      int keycode,
                      unsigned mask,
                      unsigned modifier,
                      unsigned mode = 0) {
  if ((modifier != 4 && modifier != 8 && modifier != 12) ||
      (mask & ~2u) != modifier)
    return false;
  if (keycode >= 'A' && keycode <= 'Z')
    keycode += 'a' - 'A';
  if (keycode < 'a' || keycode > 'z' || api->get_option(session, "ascii_mode"))
    return false;
  const char* input_ptr = api->get_input(session);
  if (!input_ptr || !*input_ptr)
    return false;
  const std::string input(input_ptr);
  auto property = [&](const char* name, std::string& out) {
    char buffer[16384] = {};
    if (!api->get_property(session, name, buffer, sizeof(buffer)) ||
        buffer[sizeof(buffer) - 1] != 0)
      return false;
    out = buffer;
    return true;
  };
  std::string tree;
  if (!property("nova_tree", tree) || tree.empty())
    return false;
  if (mode > 2)
    mode = 1;
  std::string raw, cursor_text;
  property("nova_qp_raw", raw);
  const bool mapped = !raw.empty();
  if (!mapped)
    raw = input;
  size_t cursor = input.size();
  property("nova_cursor", cursor_text);
  if (!cursor_text.empty() &&
      !LetterJumpPosition(cursor_text, input.size(), cursor))
    return true;
  std::vector<size_t> map;
  size_t raw_cursor = cursor;
  if (mapped) {
    std::string map_text;
    if (!property("nova_qp_map", map_text))
      return true;
    size_t start = 0;
    do {
      const size_t end = map_text.find(',', start);
      size_t pos;
      if (!LetterJumpPosition(
              std::string_view(map_text).substr(
                  start, end == std::string::npos ? end : end - start),
              raw.size(), pos) ||
          (!map.empty() && pos < map.back()))
        return true;
      map.push_back(pos);
      if (end == std::string::npos)
        break;
      start = end + 1;
    } while (map.size() <= input.size() + 1);
    if (map.size() != input.size() + 1 || map.front() != 0 ||
        raw.find_first_not_of(0x27, map.back()) != std::string::npos)
      return true;
    raw_cursor = map[cursor];
    std::string caret;
    property("nova_qp_caret", caret);
    const size_t colon = caret.find(':');
    size_t r, c;
    if (!cursor_text.empty() && colon != std::string::npos &&
        LetterJumpPosition(std::string_view(caret).substr(0, colon), raw.size(),
                           r) &&
        LetterJumpPosition(std::string_view(caret).substr(colon + 1),
                           input.size(), c) &&
        c == cursor &&
        (r == map[c] ||
         (c < input.size() && r > map[c] &&
          (r < map[c + 1] ||
           (r == map[c + 1] && raw.find_first_not_of(0x27, map[c]) >= r)))))
      raw_cursor = r;
  }
  struct Target {
    size_t raw;
    size_t code;
  };
  std::vector<Target> targets;
  auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
  if (mode == 0) {
    for (size_t at = 0; at < raw.size(); ++at)
      if (raw[at] == keycode)
        targets.push_back({at + 1, 0});
  } else {
    // 没被任何候选覆盖的连续输入段 = 「块」(例如识别不出音节的 abc)。引擎的音节
    // 切分会把这种块切成多个假音节(ab + c),所以「音节后」的落点必须延到块尾,
    // 否则光标会停在块中间。候选区间来自 nova_tree 的每行 [from,to)。
    std::vector<bool> covered(input.size(), false);
    bool haveRows = false;
    for (size_t line = 0; line < tree.size();) {
      const size_t nl = tree.find('\n', line);
      std::string_view row(tree.data() + line,
                           (nl == std::string::npos ? tree.size() : nl) - line);
      line = nl == std::string::npos ? tree.size() : nl + 1;
      if (!row.empty() && row.back() == '\r')
        row.remove_suffix(1);
      if (row.empty())
        break;
      const size_t t1 = row.find('\t');
      const size_t t2 =
          t1 == std::string_view::npos ? t1 : row.find('\t', t1 + 1);
      const size_t t3 =
          t2 == std::string_view::npos ? t2 : row.find('\t', t2 + 1);
      const size_t t4 =
          t3 == std::string_view::npos ? t3 : row.find('\t', t3 + 1);
      if (t1 == std::string_view::npos || t2 == std::string_view::npos ||
          t3 == std::string_view::npos || t4 == std::string_view::npos)
        continue;
      size_t from = 0, to = 0;
      if (!LetterJumpPosition(row.substr(t1 + 1, t2 - t1 - 1), input.size(),
                              from) ||
          !LetterJumpPosition(row.substr(t2 + 1, t3 - t2 - 1), input.size(),
                              to) ||
          from > to)
        continue;
      // 带 t 标志的行是「原样文字」占位(例如 abc → abk),它自己就是块,
      // 不能算作"已被候选覆盖",否则块会被切碎。
      const bool literalRow =
          row.substr(0, t1).find('t') != std::string_view::npos;
      if (literalRow)
        continue;
      haveRows = true;
      for (size_t at = from; at < to && at < covered.size(); ++at)
        covered[at] = true;
    }
    auto blockEnd = [&](size_t at) {
      if (!haveRows || at >= covered.size() || covered[at])
        return at;
      size_t end = at;
      while (end < input.size() && !covered[end])
        ++end;
      return end;
    };
    // Same encoded syllables as nova_tree_keys.syllable_ranges: two keys,
    // optional uppercase auxiliary codes, or a one-key unfinished syllable.
    for (size_t begin = 0; begin < input.size();) {
      size_t end = begin + 1;
      if (!lower(input[begin])) {
        ++begin;
        continue;
      }
      if (end < input.size() && (lower(input[end]) || input[end] == 'V')) {
        ++end;
        for (int n = 0; n < 2 && end < input.size() && input[end] >= 'A' &&
                        input[end] <= 'Z';
             ++n)
          ++end;
      }
      // 块内只有**首字母**可定位,落点取块首(音节前)或块尾(音节后);
      // 块里后续的字母不再命中(它们不是块的入口)。
      const bool inBlock =
          haveRows && begin < covered.size() && !covered[begin];
      if (inBlock && begin != 0 && !covered[begin - 1]) {
        // 不是块首的那个音节:跳过,不给目标。
        begin = end;
        continue;
      }
      const size_t code_end = (mode == 2 && inBlock) ? blockEnd(begin) : end;
      const size_t raw_end = mapped ? map[code_end] : code_end;
      size_t initial = mapped ? map[begin] : begin;
      // A full-pinyin apostrophe occupies raw text, but no internal code.
      while (initial < raw_end && raw[initial] == 0x27)
        ++initial;
      if (initial < raw_end && raw[initial] == keycode)
        targets.push_back(
            {mode == 1 ? initial : raw_end, mode == 1 ? begin : code_end});
      // 块的第一个音节已经处理完:块内其余字母由上面的 continue 跳过。
      begin = end;
    }
  }
  if (targets.empty())
    return true;
  size_t selected = 0;
  if (!cursor_text.empty())
    for (size_t i = 0; i < targets.size(); ++i)
      if (targets[i].raw > raw_cursor) {
        selected = i;
        break;
      }
  const Target chosen = targets[selected];
  const std::string target = std::to_string(chosen.raw);
  std::string old_caret, old_page, old_before, old_cycle, old_cycle_alts;
  property("nova_qp_caret", old_caret);
  property("nova_alt_page", old_page);
  property("nova_jump_before", old_before);
  property("nova_cycle", old_cycle);
  property("nova_cycle_alts", old_cycle_alts);
  api->set_property(session, "nova_cycle", "");
  api->set_property(session, "nova_cycle_alts", "");
  // Tie right-hand focus to this exact composition and code cursor.
  const std::string before =
      mode == 1 ? input + "|" + std::to_string(chosen.code) : "";
  api->set_property(session, "nova_jump_before", before.c_str());
  if (mapped) {
    api->set_property(session, "nova_qp_click", target.c_str());
  } else {
    api->set_property(session, "nova_cursor", target.c_str());
    api->set_property(session, "nova_qp_caret", "");
    api->set_property(session, "nova_alt_page", "");
  }
  if (!api->process_key(session, 0xffd1, 0)) {
    api->set_property(session, "nova_cursor", cursor_text.c_str());
    api->set_property(session, "nova_qp_caret", old_caret.c_str());
    api->set_property(session, "nova_alt_page", old_page.c_str());
    api->set_property(session, "nova_jump_before", old_before.c_str());
    api->set_property(session, "nova_cycle", old_cycle.c_str());
    api->set_property(session, "nova_cycle_alts", old_cycle_alts.c_str());
  }
  if (mapped)
    api->set_property(session, "nova_qp_click", "");
  return true;
}

}  // namespace nova
