#pragma once

#include <WiFiClientSecure.h>

// WiFiClientSecure that logs how the server's certificates were checked. The
// core only says that the check failed, not at which certificate or why.
class NestTlsClient : public WiFiClientSecure {
 public:
  // rootsPem must stay valid. A server without a valid certificate is refused.
  bool connectTrusted(const char* host, uint16_t port, const char* rootsPem);
  // The last refusal was for lack of memory, not because of the certificate.
  bool ranOutOfMemory() const;
};
