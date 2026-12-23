#pragma once
// 版本号比较（Nova 本体、插件、市场索引共用一套规则；和 Mac 版
// NovaPluginCheck.compareVersions、nova-update 两个脚本保持一致）：
// 写法是「数字.数字…」后面可以跟 -alpha.N、-beta.N、-rc.N；前面可带 v。
// 先逐段比数字（少的段当 0，所以 1.1.0 == 1.1.0.0）；数字一样时
// alpha < beta < rc < 正式版，再比 N。
// 1.0.6.2 < 1.1.0-beta.1 < 1.1.0-beta.2 < 1.1.0-rc.1 < 1.1.0 < 1.1.0.1。
// 不合这个写法的（老插件的随意版本号）退回只比数字。
#include <string>
#include <vector>

namespace nova_version {

struct Parsed {
  std::vector<long long> core;
  int rank = 3;  // 0 alpha, 1 beta, 2 rc, 3 正式版
  long long n = 0;
};

inline std::vector<long long> digit_runs(const std::string& v) {
  std::vector<long long> out;
  std::string digits;
  for (char c : v + " ") {
    if (c >= '0' && c <= '9') {
      digits += c;
    } else if (!digits.empty()) {
      out.push_back(std::stoll(digits.substr(0, 18)));
      digits.clear();
    }
  }
  return out;
}

inline bool all_digits(const std::string& s) {
  if (s.empty())
    return false;
  for (char c : s)
    if (c < '0' || c > '9')
      return false;
  return true;
}

inline Parsed parse(const std::string& raw) {
  Parsed p;
  size_t b = raw.find_first_not_of(" \t");
  size_t e = raw.find_last_not_of(" \t");
  std::string s = b == std::string::npos ? "" : raw.substr(b, e - b + 1);
  if (!s.empty() && (s[0] == 'v' || s[0] == 'V'))
    s.erase(0, 1);
  const size_t dash = s.find('-');
  const std::string core = s.substr(0, dash);
  std::vector<long long> nums;
  size_t from = 0;
  for (;;) {
    const size_t dot = core.find('.', from);
    const std::string seg =
        core.substr(from, dot == std::string::npos ? dot : dot - from);
    if (!all_digits(seg)) {
      p.core = digit_runs(raw);
      return p;
    }
    nums.push_back(std::stoll(seg.substr(0, 18)));
    if (dot == std::string::npos)
      break;
    from = dot + 1;
  }
  p.core = nums;
  if (dash == std::string::npos)
    return p;
  std::string pre = s.substr(dash + 1);
  for (char& c : pre)
    if (c >= 'A' && c <= 'Z')
      c = (char)(c - 'A' + 'a');
  const char* stages[] = {"alpha", "beta", "rc"};
  for (int r = 0; r < 3; ++r) {
    const std::string st = stages[r];
    if (pre.compare(0, st.size(), st) != 0)
      continue;
    std::string rest = pre.substr(st.size());
    while (!rest.empty() && rest[0] == '.')
      rest.erase(0, 1);
    if (rest.empty()) {
      p.rank = r;
      return p;
    }
    if (all_digits(rest)) {
      p.rank = r;
      p.n = std::stoll(rest.substr(0, 18));
      return p;
    }
  }
  p.core = digit_runs(raw);
  return p;
}

// 返回 -1 / 0 / 1。
inline int compare(const std::string& a, const std::string& b) {
  const Parsed x = parse(a), y = parse(b);
  const size_t n =
      x.core.size() > y.core.size() ? x.core.size() : y.core.size();
  for (size_t i = 0; i < n; ++i) {
    const long long p = i < x.core.size() ? x.core[i] : 0;
    const long long q = i < y.core.size() ? y.core[i] : 0;
    if (p != q)
      return p < q ? -1 : 1;
  }
  if (x.rank != y.rank)
    return x.rank < y.rank ? -1 : 1;
  if (x.n != y.n)
    return x.n < y.n ? -1 : 1;
  return 0;
}

}  // namespace nova_version
