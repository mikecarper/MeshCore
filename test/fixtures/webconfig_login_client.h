#pragma once
#include <helpers/WebConfigLogin.h>
#include <string>

uint32_t millis();
enum { HTTP_GET = 1, HTTP_POST = 2 };
static WebConfigLogin test_login;

static std::string loginBody(const char* password, std::string nonce = {}) {
  // Most fixtures exercise POST only. The HTTP test also uses the actual GET response.
  const uint8_t seed[32] = {};
  if (nonce.empty()) {
    mesh::esp32::managementPassword::Snapshot current{};
    mesh::esp32::managementPassword::snapshot(current);
    nonce = test_login.issue(millis(), seed, current.generation);
  }
  const std::string message = "WebConfig login v1:" + nonce;
  uint8_t digest[32];
  hmac<SHA256>(digest, sizeof(digest), password, strlen(password), message.data(), message.size());
  char proof[65];
  wcBytesToHex(proof, digest, sizeof(digest));
  return "{\"nonce\":\"" + nonce + "\",\"proof\":\"" + proof + "\"}";
}
