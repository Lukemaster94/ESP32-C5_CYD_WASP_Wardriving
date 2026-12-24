#pragma once
#include <string>
struct String : std::string {
  using std::string::string;
  String(const std::string& s) : std::string(s) {}
};
