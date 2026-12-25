#include "MotaSourceSerial.h"
#include "MotaSeederProto.h"
#include "OtaByteIO.h"
#include "../HostKissConfig.h"
#if MESH_ENABLE_HOST_KISS
#include "../UsbLogging.h"
#endif
#include <limits.h>
#include <string.h>

namespace mesh {
namespace ota {

void SerialMotaSource::resetSessionState() {
  _response_pending = false;
  _response_stage = SYNC_FIRST;
  _response_payload_len = _response_remaining = 0;
  _control_offset = _control_len = 0;
  _control_discard_line = false;
  _control_in_line = _last_control_byte = false;
}

void SerialMotaSource::queueControlByte(uint8_t b) {
  const bool newline = b == '\r' || b == '\n';
  _last_control_byte = true;
  _control_in_line = !newline;
  if (_control_discard_line) {
    if (!newline) return;
    _control_discard_line = false;
  }
  if (_control_len == sizeof(_control_queue)) {
    // Invalidate any prefix already handed to the ASCII owner, then discard
    // through the real line ending. Never expose an overlong line's suffix.
    _control_offset = 0;
    _control_len = 1;
    _control_queue[0] = 0;
    _control_discard_line = !newline;
    if (!newline) return;
  }
  _control_queue[(_control_offset + _control_len) % sizeof(_control_queue)] = b;
  ++_control_len;
}

int SerialMotaSource::takeControlByte() {
  if (_control_len == 0) return -1;
  const uint8_t value = _control_queue[_control_offset];
  _control_offset = (_control_offset + 1) % sizeof(_control_queue);
  --_control_len;
  return value;
}

int SerialMotaSource::readTrackedByte() {
  _last_control_byte = false;
  const int value = _io.read();
  if (value < 0) return value;
  if (!_shared_text_control) return value;
  const uint8_t b = (uint8_t)value;
  if (!_response_pending) {
    queueControlByte(b);
    return value;
  }
  switch (_response_stage) {
    case SYNC_FIRST:
      // The shared owner writes complete ASCII records under the same lock
      // as binary responses. Once a CLI line starts, its password/arguments
      // may contain "ms" without becoming a binary response header.
      if (!_control_in_line && b == MOTA_SEEDER_RSP_MAGIC0) _response_stage = SYNC_SECOND;
      else queueControlByte(b);
      break;
    case SYNC_SECOND:
      if (b == MOTA_SEEDER_RSP_MAGIC1) {
        _response_stage = RESPONSE_OP;
      } else {
        queueControlByte(MOTA_SEEDER_RSP_MAGIC0);
        queueControlByte(b);
        _response_stage = SYNC_FIRST;
      }
      break;
    case RESPONSE_OP:
      _response_stage = RESPONSE_STATUS;
      break;
    case RESPONSE_STATUS:
      _response_remaining = b == MS_STATUS_OK ? _response_payload_len : 0;
      _response_stage = _response_remaining ? RESPONSE_PAYLOAD : RESPONSE_CHECKSUM;
      break;
    case RESPONSE_PAYLOAD:
      if (--_response_remaining == 0) _response_stage = RESPONSE_CHECKSUM;
      break;
    case RESPONSE_CHECKSUM:
      // The request determines payload length, even when checksum/op fails.
      // Only this full wire boundary, or an explicit owner reset, permits a
      // new request; a late body tail can never become ASCII control text.
      _response_pending = false;
      _response_stage = SYNC_FIRST;
      break;
  }
  return value;
}

int SerialMotaSource::availableControlBytes() {
  const int available = _io.available();
  if (available <= 0) return _control_len;
  return available > INT_MAX - _control_len ? INT_MAX : available + _control_len;
}

int SerialMotaSource::readControlByte() {
  if (!_shared_text_control) return _io.read();
  if (_control_len != 0) return takeControlByte();
  if (readTrackedByte() < 0) return -1;
  return _control_len ? takeControlByte() : RESPONSE_BYTE;
}

bool SerialMotaSource::readByteT(uint8_t& b, uint32_t started) {
  while ((uint32_t)(millis() - started) < _to) {
    int c = readTrackedByte();
    if (c >= 0) {
      // A read or scheduler tick can cross the deadline after the precheck.
      if ((uint32_t)(millis() - started) >= _to) return false;
      b = (uint8_t)c;
      return true;
    }
    delay(1);  // let BLE/WiFi callbacks deliver the response
  }
  return false;
}

bool SerialMotaSource::readExact(uint8_t* b, uint32_t n, uint32_t started) {
  for (uint32_t i = 0; i < n; i++) if (!readByteT(b[i], started)) return false;
  return true;
}

// One request/response transaction. Resync-safe: drains stale input, frames the request with an XOR
// checksum, then scans for the response magic and validates op+status+checksum before delivering payload.
bool SerialMotaSource::txn(uint8_t op, const uint8_t* args, uint16_t arglen,
                           uint8_t* payload, uint32_t payload_len) {
#if MESH_ENABLE_HOST_KISS
  // An attached USB folder may outlive a temporary KISS session. Keep its
  // catalog intact, but never drain or write the other owner's byte stream.
  if (_shared_text_control && mesh::isUsbBinaryStreamOwned()) return false;
#endif
  // Drop the currently queued stale/partial input only. A continuously writing
  // host cannot keep the primary mesh loop trapped before the request.
  int pending = _io.available();
  while (pending-- > 0) if (readTrackedByte() < 0) break;
  // Shared text ownership must never overwrite an incomplete old response's
  // body length. The wire has no request ID or response payload length.
  if (_response_pending) return false;
#if defined(MESH_ZEPHYR_NATIVE)
  constexpr uint16_t max_args = 10 + MOTA_SEEDER_WRITE_MAX;  // shared USB folder capture
#else
  constexpr uint16_t max_args = 7;  // largest source request is READ(idx,off,len)
#endif
  if (arglen > max_args) return false;
  uint8_t xs = op;
  for (uint16_t i = 0; i < arglen; i++) xs ^= args[i];
  uint8_t frame[4 + max_args];
  uint16_t frame_len = 0;
  frame[frame_len++] = MOTA_SEEDER_REQ_MAGIC0;
  frame[frame_len++] = MOTA_SEEDER_REQ_MAGIC1;
  frame[frame_len++] = op;
  if (arglen) { memcpy(frame + frame_len, args, arglen); frame_len += arglen; }
  frame[frame_len++] = xs;
  if (_io.write(frame, frame_len) != frame_len) return false;
  if (_shared_text_control) {
    _response_pending = true;
    _response_stage = SYNC_FIRST;
    _response_payload_len = payload_len;
    _response_remaining = 0;
  }
  if (_write_policy == MotaStreamWritePolicy::FlushTransmit) _io.flush();

  // scan for response magic 'm' 's' (tolerate leading noise)
  const uint32_t t0 = millis(); bool got = false;
  uint8_t prev = 0;
  while ((millis() - t0) < _to) {
    int c = readTrackedByte();
    if (c < 0) { delay(1); continue; }
    if (_shared_text_control && _last_control_byte) { prev = 0; continue; }
    if (prev == MOTA_SEEDER_RSP_MAGIC0 && (uint8_t)c == MOTA_SEEDER_RSP_MAGIC1) { got = true; break; }
    prev = (uint8_t)c;
  }
  if (!got) return false;

  uint8_t hdr[2];
  if (!readExact(hdr, 2, t0)) return false;        // op, status
  if (hdr[0] != op) return false;
  uint8_t rxs = (uint8_t)(MOTA_SEEDER_RSP_MAGIC0 ^ MOTA_SEEDER_RSP_MAGIC1) ^ hdr[0] ^ hdr[1];
  bool ok = (hdr[1] == MS_STATUS_OK);
  if (ok && payload_len) {
    if (!readExact(payload, payload_len, t0)) return false;
    for (uint32_t i = 0; i < payload_len; i++) rxs ^= payload[i];
  }
  uint8_t xsum;
  if (!readByteT(xsum, t0)) return false;
  if (xsum != rxs) return false;                   // corrupt frame -> caller retries
  return ok;
}

uint8_t SerialMotaSource::count() {
  uint8_t n = 0;
  if (!txn(MS_OP_COUNT, nullptr, 0, &n, 1)) return 0;
  return n;
}

bool SerialMotaSource::describe(uint8_t idx, MotaDesc& out) {
  uint8_t args[1] = { idx };
  uint8_t w[MOTA_DESC_WIRE];
  if (!txn(MS_OP_DESCRIBE, args, 1, w, MOTA_DESC_WIRE)) return false;
  memcpy(out.mid, w, 4);
  out.target_id    = rd_u32le(w + 4);
  out.fw_version   = rd_u32le(w + 8);
  out.codec_id     = w[12];
  out.flags        = w[13];
  out.total_size   = rd_u32le(w + 14);
  out.leaves_off   = rd_u32le(w + 18);
  out.block_count  = rd_u32le(w + 22);
  out.payload_off  = rd_u32le(w + 26);
  out.payload_size = rd_u32le(w + 30);
  out.block_size_log2 = w[34];
  out.source_caps = w[35];
  // bytes [36,38) remain reserved (zero) for forward compatibility.
  return true;
}

uint16_t SerialMotaSource::responsePayloadCapacity() const {
  uint16_t frame = responseFrameCapacity();
  if (frame < 8) return 0;  // even a nonempty DEFLATE response must fit
  if (frame > MOTA_SEEDER_READ_MAX + 5u) frame = MOTA_SEEDER_READ_MAX + 5u;
  return (uint16_t)(frame - 5u);
}

#if OTA_BOUNDED_SOURCE_PROOFS
bool SerialMotaSource::read_metadata(uint8_t idx, uint32_t off, uint8_t* buf, uint32_t len) {
  if (!buf || !len || len > responsePayloadCapacity() || len > UINT32_MAX - off) return false;
  uint8_t args[7];
  args[0] = idx; wr_u32le(args + 1, off);
  args[5] = (uint8_t)len; args[6] = (uint8_t)(len >> 8);
  return txn(MS_OP_READ, args, sizeof(args), buf, len);
}
#endif

bool SerialMotaSource::read(uint8_t idx, uint32_t off, uint8_t* buf, uint32_t len) {
  if (!buf && len != 0) return false;
  if (len > UINT32_MAX - off) return false;
  uint32_t done = 0;
  while (done < len) {
    const uint16_t maximum = responsePayloadCapacity();
    if (maximum == 0) return false;  // disconnected/invalid BLE session
    uint16_t chunk = (uint16_t)(len - done > maximum ? maximum : len - done);
    uint8_t args[7];
    args[0] = idx;
    wr_u32le(args + 1, off + done);
    args[5] = (uint8_t)(chunk & 0xFF); args[6] = (uint8_t)(chunk >> 8);
    if (!txn(MS_OP_READ, args, 7, buf + done, chunk)) return false;
    done += chunk;
  }
  return true;
}

bool SerialMotaSource::read_deflated_block(uint8_t idx, uint16_t block, uint8_t* buf,
                                           uint16_t cap, uint16_t* len) {
  if (!buf || !len || cap == 0) return false;
  *len = 0;
  if (responsePayloadCapacity() < 3) return false;

  uint8_t args[7] = { idx };
  args[1] = (uint8_t)(block & 0xFF); args[2] = (uint8_t)(block >> 8);
  // Query the independently compressed representation's exact size first. The old host returns an error for
  // the unknown operation, which is the intentional raw fallback during a rolling deployment.
  uint8_t total_wire[2];
  if (!txn(MS_OP_DEFLATE_BLOCK, args, sizeof(args), total_wire, sizeof(total_wire))) return false;
  const uint16_t total = rd_u16le(total_wire);
  if (total == 0 || total > cap) return false;

  uint16_t done = 0;
  while (done < total) {
    const uint16_t payload_capacity = responsePayloadCapacity();
    if (payload_capacity < 3) return false;
    const uint16_t maximum = (uint16_t)(payload_capacity - 2u);
    const uint16_t chunk = (uint16_t)((total - done > maximum)
        ? maximum : total - done);
    args[3] = (uint8_t)(done & 0xFF); args[4] = (uint8_t)(done >> 8);
    args[5] = (uint8_t)(chunk & 0xFF); args[6] = (uint8_t)(chunk >> 8);
    uint8_t response[2 + MOTA_SEEDER_DEFLATE_CHUNK_MAX];
    if (!txn(MS_OP_DEFLATE_BLOCK, args, sizeof(args), response, (uint16_t)(2 + chunk)) ||
        rd_u16le(response) != total) return false;
    memcpy(buf + done, response + 2, chunk);
    done = (uint16_t)(done + chunk);
  }
  *len = total;
  return true;
}

} // namespace ota
} // namespace mesh
