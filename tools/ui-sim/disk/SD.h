#pragma once
// SD card in the folder ./card, for code that seeks.
#include <dirent.h>
#include <memory>
#include <string>
#include <sys/stat.h>
#include "WString.h"
#define FILE_WRITE "w"
extern long sdWrites;
struct File {
  std::shared_ptr<FILE> f;
  std::shared_ptr<DIR>  d;
  std::string path, base;
  operator bool() const { return f || d; }
  bool isDirectory() const { return !!d; }
  const char* name() const { return base.c_str(); }
  size_t size() { struct stat s; fflush(f.get()); return stat(path.c_str(), &s) ? 0 : s.st_size; }
  bool seek(uint32_t p) { return fseek(f.get(), p, SEEK_SET) == 0; }
  int  read(uint8_t* b, size_t n) { simMillis++; return (int)fread(b, 1, n, f.get()); }
  size_t write(const uint8_t* b, size_t n) { sdWrites++; return fwrite(b, 1, n, f.get()); }
  void flush() { fflush(f.get()); }
  void setBufferSize(size_t) {}
  void close() { f.reset(); d.reset(); }
  static File at(const std::string& p, const char* mode) {
    File r;
    r.path = p;
    r.base = p.substr(p.rfind('/') + 1);
    struct stat s;
    if (!stat(p.c_str(), &s) && S_ISDIR(s.st_mode)) r.d.reset(opendir(p.c_str()), closedir);
    else if (FILE* x = fopen(p.c_str(), mode)) r.f.reset(x, fclose);
    return r;
  }
  String getNextFileName(bool* isDir) {
    while (dirent* e = readdir(d.get())) {
      if (e->d_name[0] == '.') continue;
      std::string p = path + "/" + e->d_name;
      struct stat s;
      *isDir = !stat(p.c_str(), &s) && S_ISDIR(s.st_mode);
      return String(p.substr(4).c_str());        // without "card"
    }
    return String();
  }
  File openNextFile() {
    while (dirent* e = readdir(d.get()))
      if (e->d_name[0] != '.') return at(path + "/" + e->d_name, "r");
    return File();
  }
};
struct SDStub { long opened = 0; File open(const char* p, const char* mode = "r") { opened++; return File::at(std::string("card") + p, mode); } };
extern SDStub SD;
