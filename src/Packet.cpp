#include "Packet.h"
#include <string.h>
#include "helpers/TransportCode.h"

namespace mesh {

Packet::Packet() {
  header = 0;
  path_len = 0;
  payload_len = 0;
  _rssi = 0;
  _snr = 0;
  tx_cr = 0;
  flood_retry_policy = FLOOD_RETRY_POLICY_DEFAULT;
  yielded_tx_budget = waited_tx_budget = false;
  received_in_sink_scope = false;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  w12_pre_tx_deadline = 0; w12_post_tx_retry_used = false;
#endif
  radio_generation = radio_origin_generation = 0;
  radio_profile = radio_origin = 0;
  radio_bound = false; radio_local = true;
  tx_radio = RADIO_TX_AUTO;
  radio_reply = radio_reply_force = false;
  clearForwarding();
#if defined(WITH_UDP_BRIDGE)
  udp_bridge_ingress = false;
#endif
}

bool Packet::isValidPathLen(uint8_t path_len) {
  uint8_t hash_count = path_len & 63;
  uint8_t hash_size = (path_len >> 6) + 1;
  if (hash_size == 4) return false;  // Reserved for future
  return hash_count*hash_size <= MAX_PATH_SIZE;
}

size_t Packet::writePath(uint8_t* dest, const uint8_t* src, uint8_t path_len) {
  uint8_t hash_count = path_len & 63;
  uint8_t hash_size = (path_len >> 6) + 1;
  size_t len = hash_count*hash_size;
  if (len > MAX_PATH_SIZE) {
    MESH_DEBUG_PRINTLN("Packet::copyPath, invalid path_len=%d", (uint32_t)path_len);
    return 0;   // Error
  }
  memcpy(dest, src, len);
  return len;
}

uint8_t Packet::copyPath(uint8_t* dest, const uint8_t* src, uint8_t path_len) {
  writePath(dest, src, path_len);
  return path_len;
}

int Packet::getRawLength() const {
  return 2 + getPathByteLen() + payload_len + (hasTransportCodes() ? 4 : 0);
}

bool Packet::hasBlackHoleScope() const {
  if (getRouteType() != ROUTE_TYPE_TRANSPORT_FLOOD || transport_codes[0] == 0) return false;
  // First 16 bytes of SHA-256("#BlackHole86"). The on-air code depends on the payload.
  static const uint8_t key[16] = {0xe2, 0x8d, 0x50, 0x05, 0x15, 0x21, 0x8e, 0xa6,
                                  0xf3, 0xdd, 0xbe, 0x51, 0x87, 0xeb, 0x63, 0xd0};
  return transport_codes[0] == calculateTransportCode(key, getPayloadType(), payload, payload_len);
}

void Packet::calculatePacketHash(uint8_t* hash) const {
  SHA256 sha;
  uint8_t t = getPayloadType();
  sha.update(&t, 1);
  if (t == PAYLOAD_TYPE_TRACE) {
    sha.update(&path_len, sizeof(path_len));   // CAVEAT: TRACE packets can revisit same node on return path
  }
  sha.update(payload, payload_len);
  sha.finalize(hash, MAX_HASH_SIZE);
}

uint8_t Packet::writeTo(uint8_t dest[]) const {
  uint8_t i = 0;
  dest[i++] = header;
  if (hasTransportCodes()) {
    memcpy(&dest[i], &transport_codes[0], 2); i += 2;
    memcpy(&dest[i], &transport_codes[1], 2); i += 2;
  }
  dest[i++] = path_len;
  i += writePath(&dest[i], path, path_len);
  memcpy(&dest[i], payload, payload_len); i += payload_len;
  return i;
}

bool Packet::readFrom(const uint8_t src[], uint8_t len) {
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
  w12_rx = {}; // a reused/bridged packet must not inherit RF metadata
#endif
#if defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
  // Bridge/decoded packets and reused pool slots cannot inherit RF metadata.
  lr2021_frequency = {};
#endif
  if (src == NULL || len < 2) return false;   // header + path_len

  uint8_t i = 0;
  _rssi = 0;
  _snr = 0;
  tx_cr = 0;
  flood_retry_policy = FLOOD_RETRY_POLICY_DEFAULT;
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  w12_pre_tx_deadline = 0; w12_post_tx_retry_used = false;
#endif
  radio_generation = radio_origin_generation = 0;
  radio_profile = radio_origin = 0;
  radio_bound = false; radio_local = true;
  header = src[i++];
  tx_radio = RADIO_TX_AUTO;
  radio_reply = radio_reply_force = false;
  clearForwarding();
  received_in_sink_scope = false;
#if defined(WITH_UDP_BRIDGE)
  udp_bridge_ingress = false;
#endif
  if (getPayloadVer() > PAYLOAD_VER_1) return false;

  if (hasTransportCodes()) {
    if ((uint16_t)i + sizeof(transport_codes) + 1 > len) return false;
    memcpy(&transport_codes[0], &src[i], 2); i += 2;
    memcpy(&transport_codes[1], &src[i], 2); i += 2;
  } else {
    transport_codes[0] = transport_codes[1] = 0;
  }

  if (i >= len) return false;
  path_len = src[i++];
  if (!isValidPathLen(path_len)) return false;   // bad encoding

  uint8_t bl = getPathByteLen();
  if ((uint16_t)i + bl > len) return false;
  memcpy(path, &src[i], bl); i += bl;

  payload_len = len - i;
  if (payload_len > sizeof(payload)) return false;  // bad encoding
  memcpy(payload, &src[i], payload_len); //i += payload_len;
  return true;   // success
}

}
