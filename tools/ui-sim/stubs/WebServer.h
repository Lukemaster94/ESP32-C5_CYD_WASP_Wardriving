#pragma once
#include "WString.h"
#include <map>
enum HTTPMethod { HTTP_GET, HTTP_POST };
// Remembers the routes and the last answer.
struct WebServer {
  std::map<std::string, void (*)()> routes;
  std::map<std::string, String> args;
  int    code = 0;
  String body;
  void   on(const char* path, HTTPMethod, void (*f)()) { routes[path] = f; }
  String arg(const char* n) { return args.count(n) ? args[n] : String(); }
  bool   hasArg(const char* n) { return args.count(n) > 0; }
  void   sendHeader(const char*, const char*) {}
  void   send(int c, const char*, const String& b) { code = c; body = b; }
};
