#include "nest_tls.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <mbedtls/bignum.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <time.h>

// The core hands the TLS settings to one plain function, so this is static. Only
// the upload task connects.
static const char*      rootsText = nullptr;
static mbedtls_x509_crt roots;
static bool             noMemory = false;

static unsigned heapFree()    { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
static unsigned heapLargest() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
static unsigned heapLowest()  { return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

// Checks once more that parent has signed child. Returns the library's error.
static int signatureError(const mbedtls_x509_crt* child, mbedtls_x509_crt* parent) {
  const mbedtls_md_info_t* md = mbedtls_md_info_from_type(child->MBEDTLS_PRIVATE(sig_md));
  if (!md) return MBEDTLS_ERR_X509_UNKNOWN_SIG_ALG;
  unsigned char hash[MBEDTLS_MD_MAX_SIZE];
  int err = mbedtls_md(md, child->tbs.p, child->tbs.len, hash);
  if (err) return err;
  return mbedtls_pk_verify(&parent->pk, child->MBEDTLS_PRIVATE(sig_md), hash, mbedtls_md_get_size(md),
                           child->MBEDTLS_PRIVATE(sig).p, child->MBEDTLS_PRIVATE(sig).len);
}

static bool isIssuer(const mbedtls_x509_crt* child, const mbedtls_x509_crt* parent) {
  return child->issuer_raw.len == parent->subject_raw.len &&
         memcmp(child->issuer_raw.p, parent->subject_raw.p, parent->subject_raw.len) == 0;
}

static void logParents(const mbedtls_x509_crt* child, mbedtls_x509_crt* list, const char* where) {
  for (mbedtls_x509_crt* c = list; c; c = c->next) {
    if (!c->raw.p || !isIssuer(child, c)) continue;
    for (int i = 0; i < 2; i++) {
      int err = signatureError(child, c);
      if (err < 0 && (-err & 0x7F) == -MBEDTLS_ERR_MPI_ALLOC_FAILED) noMemory = true;   // the low bits hold the cause
      Serial.printf("[TLS]   issuer is %s, %u bit, signature: %s0x%x\n", where,
                    (unsigned)mbedtls_pk_get_bitlen(&c->pk), err < 0 ? "-" : "", err < 0 ? -err : err);
    }
  }
}

// Called for each certificate of the chain, the topmost first. It only logs: the
// flags stay as mbedTLS set them, so mbedTLS still refuses the server.
static int logCertificate(void*, mbedtls_x509_crt* crt, int depth, uint32_t* flags) {
  char name[64];
  if (mbedtls_x509_dn_gets(name, sizeof(name), &crt->subject) < 0) strcpy(name, "(long name)");
  Serial.printf("[TLS] cert %d: %s\n", depth, name);
  Serial.printf("[TLS]   flags 0x%x, heap %u, largest %u, lowest %u\n", (unsigned)*flags,
                heapFree(), heapLargest(), heapLowest());
  if (*flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) {
    logParents(crt, crt->next, "sent by server");
    logParents(crt, &roots, "a known root");
  }
  return 0;
}

static esp_err_t useRoots(void* conf) {
  mbedtls_x509_crt_free(&roots);
  mbedtls_x509_crt_init(&roots);
  int err = mbedtls_x509_crt_parse(&roots, (const unsigned char*)rootsText, strlen(rootsText) + 1);
  if (err) {
    Serial.printf("[TLS] root certificates: %d\n", err);
    return err < 0 ? err : MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;   // the core stops on negative values
  }
  mbedtls_ssl_config* ssl = (mbedtls_ssl_config*)conf;
  mbedtls_ssl_conf_authmode(ssl, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_ca_chain(ssl, &roots, nullptr);
  mbedtls_ssl_conf_verify(ssl, logCertificate, nullptr);
  return ESP_OK;
}

bool NestTlsClient::connectTrusted(const char* host, uint16_t port, const char* rootsPem) {
  rootsText = rootsPem;
  sslclient->bundle_attach_cb = useRoots;   // instead of the core's own bundle
  _use_ca_bundle = true;
  noMemory = false;
  heap_caps_monitor_local_minimum_free_size_start();
  bool ok = connect(host, port);
  Serial.printf("[TLS] %s %s, clock %ld, lowest heap %u\n", host, ok ? "ok" : "failed",
                (long)time(nullptr), heapLowest());
  heap_caps_monitor_local_minimum_free_size_stop();
  mbedtls_x509_crt_free(&roots);            // only needed for the handshake
  return ok;
}

bool NestTlsClient::ranOutOfMemory() const { return noMemory; }
