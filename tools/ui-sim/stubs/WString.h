#pragma once
#include <string>
struct String : std::string {
  using std::string::string;
  String() {}
  String(const std::string& s) : std::string(s) {}
  explicit String(int n) : std::string(std::to_string(n)) {}
  void trim() {
    const char* ws = " \t\r\n\v\f";
    erase(0, find_first_not_of(ws));
    erase(find_last_not_of(ws) + 1);
  }
  int    indexOf(char c, int from = 0) const { return (int)find(c, from); }
  void   toCharArray(char* out, size_t len) const { snprintf(out, len, "%s", c_str()); }
  bool   isEmpty() const { return empty(); }
  bool   startsWith(const char* s) const { return rfind(s, 0) == 0; }
  String substring(size_t from, size_t to = npos) const {
    return from >= size() ? String() : String(substr(from, to == npos ? npos : to - from));
  }
  long toInt() const { return atol(c_str()); }
};
