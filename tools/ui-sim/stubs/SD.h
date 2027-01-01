#pragma once
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "WString.h"
#define FILE_WRITE "w"
#define FILE_APPEND "a"
// Card with folders and files in memory.
struct SimFile { std::string name; uint32_t bytes; };
using SimTree = std::map<std::string, std::vector<SimFile>>;   // folder below /logs -> files
struct File {
  bool ok = false, dir = false, root = false;
  std::string n;
  uint32_t bytes = 0;
  size_t next = 0;
  SimTree* tree = nullptr;
  std::string* text = nullptr;      // files outside /logs have contents
  bool   available() { return next < text->size(); }
  String readStringUntil(char end) {
    size_t cut = std::min(text->find(end, next), text->size());
    String line = text->substr(next, cut - next);
    next = cut + 1;
    return line;
  }
  size_t write(const uint8_t* b, size_t len) { text->append((const char*)b, len); return len; }
  size_t read(uint8_t* b, size_t len) {
    len = next < text->size() ? std::min(len, text->size() - next) : 0;
    memcpy(b, text->data() + next, len);
    next += len;
    return len;
  }
  size_t print(const String& s) { *text += s; return s.size(); }
  operator bool() const { return ok; }
  bool isDirectory() const { return dir; }
  const char* name() const { return n.c_str(); }
  uint32_t size() const { return text ? text->size() : bytes; }
  void close() { ok = false; }
  File openNextFile() {
    File f;
    f.tree = tree;
    if (root) {
      if (next >= tree->size()) return f;
      auto it = std::next(tree->begin(), next++);
      f.ok = f.dir = true;
      f.n = it->first;
    } else {
      auto& v = (*tree)[n];
      if (next >= v.size()) return f;
      f.ok = true;
      f.n = v[next].name;
      f.bytes = v[next++].bytes;
    }
    return f;
  }
};
struct SDStub {
  SimTree tree;
  std::map<std::string, std::string> texts;
  bool mkdir(const char*) { return true; }
  bool exists(const char* p) { return texts.count(p) > 0; }
  bool rename(const char* from, const char* to) {
    std::string a(from), b(to);
    if (a.rfind("/logs", 0) == 0) {
      size_t cut = a.rfind('/');
      for (auto& f : tree[a.substr(6, cut - 6)]) if (f.name == a.substr(cut + 1)) { f.name = b.substr(cut + 1); return true; }
      return false;
    }
    if (!exists(from) || exists(to)) return false;
    texts[to] = texts[from];
    return texts.erase(from) > 0;
  }
  File open(const char* p, const char* mode = "r") {
    std::string s(p);
    File f;
    if (s.rfind("/logs", 0) != 0) {
      if (*mode == 'w') texts[s] = "";
      if (*mode == 'a') texts[s];
      f.ok = exists(p);
      if (f.ok) f.text = &texts[s];
      return f;
    }
    f.tree = &tree;
    f.ok = f.dir = true;
    f.root = s == "/logs";
    if (!f.root) { f.n = s.substr(6); f.ok = tree.count(f.n) > 0; }
    return f;
  }
  bool remove(const char* p) {
    std::string s(p);
    if (s.rfind("/logs", 0) != 0) return texts.erase(s) > 0;
    size_t cut = s.rfind('/');
    auto& v = tree[s.substr(6, cut - 6)];
    for (size_t i = 0; i < v.size(); i++)
      if (v[i].name == s.substr(cut + 1)) { v.erase(v.begin() + i); return true; }
    return false;
  }
};
extern SDStub SD;
