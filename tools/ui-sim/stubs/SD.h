#pragma once
#include <map>
#include <string>
#include <vector>
// Card with folders and files in memory.
struct SimFile { std::string name; uint32_t bytes; };
using SimTree = std::map<std::string, std::vector<SimFile>>;   // folder below /logs -> files
struct File {
  bool ok = false, dir = false, root = false;
  std::string n;
  uint32_t bytes = 0;
  size_t next = 0;
  SimTree* tree = nullptr;
  operator bool() const { return ok; }
  bool isDirectory() const { return dir; }
  const char* name() const { return n.c_str(); }
  uint32_t size() const { return bytes; }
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
  File open(const char* p) {
    std::string s(p);
    File f;
    f.tree = &tree;
    f.ok = f.dir = true;
    f.root = s == "/logs";
    if (!f.root) { f.n = s.substr(6); f.ok = tree.count(f.n) > 0; }
    return f;
  }
  bool remove(const char* p) {
    std::string s(p);
    size_t cut = s.rfind('/');
    auto& v = tree[s.substr(6, cut - 6)];
    for (size_t i = 0; i < v.size(); i++)
      if (v[i].name == s.substr(cut + 1)) { v.erase(v.begin() + i); return true; }
    return false;
  }
};
extern SDStub SD;
