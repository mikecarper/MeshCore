#pragma once

#include <MeshCore.h>
#include <RadioTxPolicy.h>
#include <helpers/BatteryForwardingConfig.h>
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
#include <helpers/radiolib/W12PramRxSnapshot.h>
#endif
#if defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
#include <helpers/radiolib/LR2021PacketFrequency.h>
#endif

namespace mesh {

enum FloodRetryPolicy : uint8_t {
  FLOOD_RETRY_POLICY_DEFAULT = 0,
  FLOOD_RETRY_POLICY_DENY = 1,
  FLOOD_RETRY_POLICY_ALLOW = 2,
};

// Packet::header values
#define PH_ROUTE_MASK     0x03   // 2-bits
#define PH_TYPE_SHIFT        2
#define PH_TYPE_MASK      0x0F   // 4-bits
#define PH_VER_SHIFT         6
#define PH_VER_MASK       0x03   // 2-bits

#define ROUTE_TYPE_TRANSPORT_FLOOD   0x00    // flood mode + transport codes
#define ROUTE_TYPE_FLOOD             0x01    // flood mode, needs 'path' to be built up (max 64 bytes)
#define ROUTE_TYPE_DIRECT            0x02    // direct route, 'path' is supplied
#define ROUTE_TYPE_TRANSPORT_DIRECT  0x03    // direct route + transport codes

#define PAYLOAD_TYPE_REQ         0x00    // request (prefixed with dest/src hashes, MAC) (enc data: timestamp, blob)
#define PAYLOAD_TYPE_RESPONSE    0x01    // response to REQ or ANON_REQ (prefixed with dest/src hashes, MAC) (enc data: timestamp, blob)
#define PAYLOAD_TYPE_TXT_MSG     0x02    // a plain text message (prefixed with dest/src hashes, MAC) (enc data: timestamp, text)
#define PAYLOAD_TYPE_ACK         0x03    // a simple ack
#define PAYLOAD_TYPE_ADVERT      0x04    // a node advertising its Identity
#define PAYLOAD_TYPE_GRP_TXT     0x05    // an (unverified) group text message (prefixed with channel hash, MAC) (enc data: timestamp, "name: msg")
#define PAYLOAD_TYPE_GRP_DATA    0x06    // an (unverified) group datagram (prefixed with channel hash, MAC) (enc data: data_type(uint16), data_len, blob)
#define PAYLOAD_TYPE_ANON_REQ    0x07    // generic request (prefixed with dest_hash, ephemeral pub_key, MAC) (enc data: ...)
#define PAYLOAD_TYPE_PATH        0x08    // returned path (prefixed with dest/src hashes, MAC) (enc data: path, extra)
#define PAYLOAD_TYPE_TRACE       0x09    // trace a path, collecting SNR for each hop
#define PAYLOAD_TYPE_MULTIPART   0x0A    // packet is one of a set of packets
#define PAYLOAD_TYPE_CONTROL     0x0B    // a control/discovery packet
#define PAYLOAD_TYPE_OTA         0x0C    // OTA-over-LoRa firmware distribution (see docs/ota_protocol.md)
//...
#define PAYLOAD_TYPE_RAW_CUSTOM   0x0F    // custom packet as raw bytes, for applications with custom encryption, payloads, etc

#define PAYLOAD_VER_1       0x00   // 1-byte src/dest hashes, 2-byte MAC
#define PAYLOAD_VER_2       0x01   // FUTURE (eg. 2-byte hashes, 4-byte MAC ??)
#define PAYLOAD_VER_3       0x02   // FUTURE
#define PAYLOAD_VER_4       0x03   // FUTURE

/**
 * \brief  The fundamental transmission unit.
*/
class Packet {
public:
  Packet();

  uint8_t header;
#if MESH_ENABLE_BATTERY_FORWARDING
  // Occupies the alignment byte before payload_len; never serialized.
  uint8_t relay_received_hops = UINT8_MAX;
#endif
  uint16_t payload_len, path_len;
  uint16_t transport_codes[2];
  uint8_t path[MAX_PATH_SIZE];
  uint8_t payload[MAX_PACKET_PAYLOAD];
  int16_t _rssi;  // dBm, captured with _snr when this packet is received
  int8_t _snr;
  uint8_t tx_cr;  // volatile local-only TX coding-rate override; not serialized
  uint8_t flood_retry_policy;  // volatile receive-policy result; not serialized
  // Group local flags so the queue deadline fits without growing the pool.
  bool yielded_tx_budget : 1;
  bool waited_tx_budget : 1;
  bool received_in_sink_scope : 1;  // captured before any receive-side scope rewrite
  bool radio_reply : 1;  // authenticated admin CLI reply
  bool radio_reply_force : 1;
  uint32_t tx_queue_deadline = 0;  // local millis, set on outbound admission only
#if defined(MESH_W12_PRAM_SEQ_TX_LAB) && MESH_W12_PRAM_SEQ_TX_LAB
  // Queue metadata for bounded pre-TX deferrals; never serialized.
  uint32_t w12_pre_tx_deadline = 0;
  bool w12_post_tx_retry_used = false;
#endif
  bool forwarded = false;  // local relay ownership, copied into retries; never serialized
  bool radio_bound;  // retries retain one profile and never fan out again
  bool radio_local;
  // Share the per-packet deadline without carrying ordinary interference
  // time into a fresh series of overlong FHSS scans (or vice versa).
  enum ChannelWait : uint8_t { ChannelClear, ChannelBusy, ChannelSlowCad };
  ChannelWait channel_busy_waiting = ChannelClear;  // local only, never serialized
  uint32_t channel_busy_since = 0;
  uint32_t radio_generation = 0;
  uint32_t radio_origin_generation = 0;
  uint8_t radio_profile = 0;
  uint8_t radio_origin = 0;
  uint8_t tx_radio = RADIO_TX_AUTO;  // local policy, never sent over the air
#if defined(WITH_UDP_BRIDGE)
  // Volatile origin marker, copied with radio retries but never serialized.
  bool udp_bridge_ingress = false;
#endif
#if defined(MESH_W12_PRAM_EXPERIMENT) && MESH_W12_PRAM_EXPERIMENT
  W12PramRxSnapshot w12_rx; // immutable reception snapshot; not serialized
#endif
#if defined(MESH_ENABLE_LR2021_AUTO_XTRIM) && MESH_ENABLE_LR2021_AUTO_XTRIM
  // Snapshot for this RF reception only, never serialized.
  lr2021::PacketFrequencyObservation lr2021_frequency;
#endif

  /**
   * \brief calculate the hash of payload + type
   * \param  dest_hash   destination to store the hash (must be MAX_HASH_SIZE bytes)
   */
  void calculatePacketHash(uint8_t* dest_hash) const;

  /**
   * \returns  one of ROUTE_ values
   */
  uint8_t getRouteType() const { return header & PH_ROUTE_MASK; }

  bool isRouteFlood() const { return getRouteType() == ROUTE_TYPE_FLOOD || getRouteType() == ROUTE_TYPE_TRANSPORT_FLOOD; }
  bool hasBlackHoleScope() const;
  bool isRouteDirect() const { return getRouteType() == ROUTE_TYPE_DIRECT || getRouteType() == ROUTE_TYPE_TRANSPORT_DIRECT; }

  // TRACE gathers per-hop state and CONTROL can carry local discovery state.
  // Neither has flood semantics.  Keep this header-only so raw receive sinks
  // can reject a prohibited packet before exporting it to USB/MQTT/bridges.
  static bool isDirectOnlyPayloadType(uint8_t payload_type) {
    return payload_type == PAYLOAD_TYPE_TRACE || payload_type == PAYLOAD_TYPE_CONTROL;
  }
  static bool violatesRoutePolicy(uint8_t packet_header) {
    const uint8_t route = packet_header & PH_ROUTE_MASK;
    const uint8_t payload_type = (packet_header >> PH_TYPE_SHIFT) & PH_TYPE_MASK;
    return (route == ROUTE_TYPE_FLOOD || route == ROUTE_TYPE_TRANSPORT_FLOOD)
        && isDirectOnlyPayloadType(payload_type);
  }
  bool violatesRoutePolicy() const { return violatesRoutePolicy(header); }

  bool hasTransportCodes() const { return getRouteType() == ROUTE_TYPE_TRANSPORT_FLOOD || getRouteType() == ROUTE_TYPE_TRANSPORT_DIRECT; }

  /**
   * \returns  one of PAYLOAD_TYPE_ values
   */
  uint8_t getPayloadType() const { return (header >> PH_TYPE_SHIFT) & PH_TYPE_MASK; }
  bool isTextMessage() const {
    const uint8_t type = getPayloadType();
    return type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_TXT_MSG;
  }

  /**
   * \returns  one of PAYLOAD_VER_ values
   */
  uint8_t getPayloadVer() const { return (header >> PH_VER_SHIFT) & PH_VER_MASK; }

  uint8_t getPathHashSize() const { return (path_len >> 6) + 1; }
  uint8_t getPathHashCount() const { return path_len & 63; }
  // Remember the received count before appending this relay's path hash.
  void recordRelayHopCount() {
#if MESH_ENABLE_BATTERY_FORWARDING
    relay_received_hops = isRouteFlood() ? getPathHashCount() : UINT8_MAX;
#endif
  }
  void clearForwarding() {
    forwarded = false;
#if MESH_ENABLE_BATTERY_FORWARDING
    relay_received_hops = UINT8_MAX;
#endif
  }
  uint8_t getPathByteLen() const { return getPathHashCount() * getPathHashSize(); }
  void setPathHashCount(uint8_t n) { path_len &= ~63; path_len |= n; }
  void setPathHashSizeAndCount(uint8_t sz, uint8_t n) { path_len = ((sz - 1) << 6) | (n & 63); }

  static uint8_t copyPath(uint8_t* dest, const uint8_t* src, uint8_t path_len);  // returns path_len
  static size_t writePath(uint8_t* dest, const uint8_t* src, uint8_t path_len);  // returns byte length written
  static bool isValidPathLen(uint8_t path_len);

  void markDoNotRetransmit() { header = 0xFF; }
  bool isMarkedDoNotRetransmit() const { return header == 0xFF; }

  float getSNR() const { return ((float)_snr) / 4.0f; }
  int16_t getRSSI() const { return _rssi; }

  /**
   * \returns  the encoded/wire format length of this packet
   */
  int getRawLength() const;

  /**
   * \brief  save entire packet as a blob
   * \param dest  (OUT) destination buffer (assumed to be MAX_MTU_SIZE)
   * \returns  the packet length
   */
  uint8_t writeTo(uint8_t dest[]) const;

  /**
   * \brief  restore this packet from a blob (as created using writeTo())
   * \param  src  (IN) buffer containing blob
   * \param  len  the packet length (as returned by writeTo())
   */
  bool readFrom(const uint8_t src[], uint8_t len);
};

}
