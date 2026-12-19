#include "CompanionFeatures.h"

#if COMPANION_FEATURE_TELEMETRY_DECODER
#include "CompanionTelemetryTerminal.h"
#include <helpers/Base64Decode.h>
#include <helpers/CompanionTimezonePrefs.h>
#include <helpers/ExternalVoltageHistory.h>
#include <helpers/NoiseFloorHistory.h>
#include <helpers/PersistentStoreFormat.h>
#include <helpers/TelemetryDailyExtrema.h>
#include <helpers/TelemetryHistory.h>

#include <math.h>
#include <time.h>

namespace mesh {
namespace {

enum Type : uint8_t {
  Temperature = TelemetryHistory::TEMPERATURE_PAYLOAD_TYPE_V1,
  Voltage = TelemetryHistory::VOLTAGE_PAYLOAD_TYPE_V1,
  Gps = TelemetryHistory::GPS_PAYLOAD_TYPE_V1,
  ExternalVoltage = ExternalVoltageHistory::PAGE_PAYLOAD_TYPE_V1,
  Noise = NoiseFloorHistory::PAGE_PAYLOAD_TYPE_V1,
  Noise2 = NoiseFloorHistory::RADIO2_PAGE_PAYLOAD_TYPE_V1,
  Extrema = TelemetryDailyExtrema::MAGIC,
  CombinedExtrema = TelemetryDailyExtrema::TEMP_VOLT_MAGIC,
};

constexpr size_t header_size = 7;
constexpr size_t gps_header_size = 17;
constexpr size_t extrema_fields = 2;
constexpr unsigned slots_per_day = TelemetryHistory::SAMPLES_PER_DAY;
constexpr unsigned seconds_per_slot = TelemetryHistory::SAMPLE_INTERVAL_SECONDS;
constexpr double meters_per_degree = 111320.0;
constexpr double degrees_to_radians = 0.017453292519943295;

double gpsLatitudeCosine(double latitude) {
  const double radians = latitude * degrees_to_radians;
#if defined(HELTEC_MESH_POCKET) && COMPANION_RADIO_FULL
  // Avoid linking the general double-precision trig library for one call.
  // A signed E7 origin plus 23 signed 14-bit steps of 10 m bounds even a
  // malformed page to +/-232 degrees. Thus |pi/2 - |radians|| < 2.5.
  static_assert(TelemetryHistory::GPS_SAMPLES_PER_PAGE <= 24, "Review GPS latitude bounds");
  // Split pi/2 so subtraction retains precision close to the poles.
  const double x = (1.5707963267948966 - fabs(radians)) + 6.123233995736766e-17;
  // sin(x) through x^27. The next term is below 4e-20 on this interval.
  const double square = x * x;
  double factor = 1.0;
  for (int n = 27; n >= 3; n -= 2) factor = 1.0 - square * factor / (n * (n - 1));
  return x * factor;
#else
  return cos(radians);
#endif
}

unsigned bits(const uint8_t* bytes, size_t offset, unsigned width) {
  unsigned value = 0;
  for (unsigned i = 0; i < width; ++i, ++offset) {
    value = (value << 1) | ((bytes[offset / 8] >> (7 - offset % 8)) & 1);
  }
  return value;
}

size_t packedBytes(size_t count, unsigned width) {
  return (count * width + 7) / 8;
}

int signedGpsDelta(unsigned code) {
  return code & 0x2000 ? int(code) - 0x4000 : int(code);
}

void formatTime(char (&text)[22], uint32_t epoch, int16_t timezone_minutes) {
  const int64_t shifted = int64_t(epoch) + int32_t(timezone_minutes) * 60;
  const time_t unix_time = static_cast<time_t>(shifted);
  struct tm local;
  // Decode the shifted epoch without changing the system timezone.
  if (int64_t(unix_time) == shifted && gmtime_r(&unix_time, &local) &&
      snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d",
               local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
               local.tm_hour, local.tm_min) == 16) return;
  snprintf(text, sizeof(text), "%lu", (unsigned long)epoch);
}

void formatVoltage(char (&text)[12], unsigned mv) {
  snprintf(text, sizeof(text), "%u.%02u", mv / 1000, (mv % 1000) / 10);
}

void formatValue(char (&text)[12], bool temperature, unsigned code) {
  if (code == 0) strcpy(text, "Missing");
  else if (temperature) {
    if (code == 1) strcpy(text, "<-50");
    else if (code == 2) strcpy(text, ">77");
    else snprintf(text, sizeof(text), "%d", int(code) - 53);
  } else if (code == 1) strcpy(text, "<1.88");
  else if (code == 255) strcpy(text, ">4.40");
  else formatVoltage(text, 1880 + (code - 2) * 10);
}

void formatCoordinate(char (&text)[16], double degrees) {
  const uint32_t magnitude = uint32_t(fabs(degrees) * 10000000.0 + 0.5);
  snprintf(text, sizeof(text), "%s%lu.%07lu", degrees < 0 ? "-" : "",
           magnitude / 10000000UL, magnitude % 10000000UL);
}

} // namespace

bool CompanionTelemetryTerminal::startConfig(const char* reply, unsigned expected) {
  if (active() || !reply || !expected || expected > 999 || strlen(reply) > 156) return false;
  char prefix[10];
  const bool v2 = !strncmp(reply, "C2.", 3);
  size_t n = snprintf(prefix, sizeof(prefix), "C%u.%u.", v2 ? 2u : 1u, expected);
  if (strncmp(reply, prefix, n)) return false;
  const char* p = reply + n;
  if (*p < '0' || *p > '9') return false;
  unsigned field = 0;
  while (*p >= '0' && *p <= '9') {
    field = field * 10 + (*p++ - '0');
    if (field >= config::FieldCount || (!v2 && field > config::Rule)) return false;
  }
  if (*p != '+' && *p != '.') return false;
  _more_config = *p++ == '+';
  if (*p != '|' && *p != '~') return false;
  if (expected == 1 && (field != 0 || *p != '|')) return false;
  // Markers are below printable ASCII. A jump occupies two bytes in the
  // decoder, less than its wire representation. Leave the raw frame intact.
  unsigned pos = 0;
  _config_field = field;
  _payload[pos++] = *p++ == '~' ? Continued : SameField;
  while (*p) {
    if (*p == '|' || *p == ';') {
      if (*p++ == '|') {
        if (++field >= config::FieldCount || (!v2 && field > config::Rule)) return false;
        _payload[pos++] = NextField;
      } else {
        if (!config::repeated(field)) return false;
        _payload[pos++] = SameField;
      }
    } else if (v2 && *p == '~') {
      ++p;
      unsigned target = 0;
      while (*p >= '0' && *p <= '9') {
        target = target * 10 + (*p++ - '0');
        if (target >= config::FieldCount) return false;
      }
      if (*p++ != '|' || target <= field + 1 || field < config::Rule - 1) return false;
      _payload[pos++] = Jump;
      _payload[pos++] = field = target;
    } else {
      if (*p == '\\') {
        ++p;
        if (*p != '\\' && *p != '|' && *p != ';' && !(v2 && *p == '~')) return false;
      }
      if (uint8_t(*p) < 32 || *p == 127) return false;
      _payload[pos++] = *p++;
    }
  }
  if (!_more_config && field < config::Rule - 1) return false;
  _payload[pos] = 0;
  _config_page = expected;
  _config_pos = _line_length = _line_offset = 0;
  _stage = Stage::Header;
  return true;
}

void CompanionTelemetryTerminal::formatConfigLine() {
  if (_stage == Stage::Header) {
    if (_more_config) snprintf(_line, sizeof(_line), "Config %u (next: get config %u)\r\n",
                               unsigned(_config_page), unsigned(_config_page + 1));
    else snprintf(_line, sizeof(_line), "Config %u (last)\r\n", unsigned(_config_page));
    return;
  }
  const uint8_t token = _payload[_config_pos];
  if (token < 32) ++_config_pos;
  if (token == NextField) ++_config_field;
  if (token == Jump) _config_field = _payload[_config_pos++];
  const char* key = token == Continued || token >= 32 ? "continued" : config::fields[_config_field];
  unsigned used = snprintf(_line, sizeof(_line), "%s=", key);
  while (_payload[_config_pos] >= 32 && used + 6 < sizeof(_line)) {
    _line[used++] = char(_payload[_config_pos++]);
  }
  while ((_payload[_config_pos] & 0xc0) == 0x80 && used + 3 < sizeof(_line)) {
    _line[used++] = char(_payload[_config_pos++]);
  }
  strcpy(_line + used, "\r\n");
}

bool CompanionTelemetryTerminal::start(const char* reply, float timezone_hours) {
  if (active() || reply == nullptr) return false;
  _config_page = 0;
  // Legacy replies use a prompt, while correlated replies can use a two-byte tag.
  if (strlen(reply) >= 3 && reply[2] == '|') reply += 3;
  while (*reply == ' ' || *reply == '\t') ++reply;
  if (*reply == '>') ++reply;
  while (*reply == ' ' || *reply == '\t') ++reply;

  size_t length;
  if (!decodePaddedBase64(reply, _payload, 117, length) ||
      length < header_size) return false;
  unsigned count = _payload[6];
  if (_payload[0] == Extrema || _payload[0] == CombinedExtrema) {
    if (!validExtrema(length)) return false;
    count = TelemetryDailyExtrema::DAYS * extrema_fields *
        (_payload[0] == CombinedExtrema ? 2 : 1);
  } else {
    if (count == 0) return false;
    size_t expected = header_size;
    unsigned interval = 30, maximum = slots_per_day;
    switch (_payload[0]) {
      case Temperature:
        expected += packedBytes(count, 2) + packedBytes(count, 7);
        break;
      case Voltage:
        expected += count;
        break;
      case ExternalVoltage:
        if (length < ExternalVoltageHistory::PAGE_HEADER_SIZE || _payload[7] == 0) return false;
        expected = ExternalVoltageHistory::PAGE_HEADER_SIZE +
            packedBytes(count, ExternalVoltageHistory::SAMPLE_BITS);
        break;
      case Noise:
      case Noise2:
        interval = 15;
        maximum = NoiseFloorHistory::CLI_PAGE_SAMPLES;
        expected += packedBytes(count, NoiseFloorHistory::SAMPLE_BITS);
        break;
      case Gps:
        maximum = TelemetryHistory::GPS_SAMPLES_PER_PAGE;
        expected = gps_header_size + packedBytes(count, 28);
        if (length < gps_header_size ||
            (_payload[15] != 0xff && _payload[15] >= count)) return false;
        _latitude = int32_t(storage::readLE32(_payload + 7)) / 10000000.0;
        _longitude = int32_t(storage::readLE32(_payload + 11)) / 10000000.0;
        break;
      default:
        return false;
    }
    if (length != expected || _payload[5] != interval || count > maximum ||
        storage::readLE32(_payload + 1) > UINT32_MAX - (count - 1) * interval * 60)
      return false;
    if ((_payload[0] == Noise || _payload[0] == Noise2) &&
        bits(_payload + header_size, count * NoiseFloorHistory::SAMPLE_BITS,
             (length - header_size) * 8 - count * NoiseFloorHistory::SAMPLE_BITS)) return false;
  }

  _timezone_minutes = companion::timezone::valid(timezone_hours)
      ? int16_t(timezone_hours * 60.0f + (timezone_hours < 0.0f ? -0.5f : 0.5f)) : 0;
  _rows = count;
  _row = _line_length = _line_offset = 0;
  _stage = Stage::Header;
  return true;
}

bool CompanionTelemetryTerminal::validExtrema(size_t length) const {
  const bool combined = _payload[0] == CombinedExtrema;
  if (length != (combined ? TelemetryDailyExtrema::TEMP_VOLT_BINARY_BYTES
                          : TelemetryDailyExtrema::MAX_BINARY_BYTES) ||
      _payload[1] != TelemetryDailyExtrema::VERSION) return false;
  if (combined ? _payload[2] != 30
               : (_payload[2] < 1 || _payload[2] > 2 || _payload[3] != 0 ||
                  _payload[4] != 30 || (_payload[length - 1] & 0x3f))) return false;

  const unsigned width = combined ? 6 : 7;
  const unsigned absent = (1U << width) - 1;
  const unsigned series_count = combined ? 2 : 1;
  const uint32_t newest = storage::readLE32(_payload + (combined ? 3 : 5));
  const uint8_t* data = _payload + (combined ? header_size : 9);
  for (unsigned window = 0; window < TelemetryDailyExtrema::DAYS * series_count; ++window) {
    const size_t base = window * (2 * width + 48);
    const unsigned min_slot = bits(data, base, width);
    const unsigned max_slot = bits(data, base + width, width);
    if ((min_slot == absent) != (max_slot == absent)) return false;
    const bool temperature = combined ? window % 2 == 0 : _payload[2] == 1;
    for (unsigned bound = 0; bound < extrema_fields; ++bound) {
      const unsigned slot = bound == 0 ? min_slot : max_slot;
      const size_t offset = base + 2 * width + bound * 24;
      const unsigned codes = bits(data, offset, 24);
      if (slot == absent) {
        if (codes != 0) return false;
      } else if (slot >= slots_per_day || ((codes >> 8) & 0xff) == 0 ||
                 ((window / series_count) * slots_per_day + slot) * seconds_per_slot > newest) {
        return false;
      }
      if (temperature && ((codes >> 16) > 130 || ((codes >> 8) & 0xff) > 130 ||
                          (codes & 0xff) > 130)) return false;
    }
  }
  return true;
}

void CompanionTelemetryTerminal::prepareLine() {
  if (_line_length != 0) return;
  formatLine();
  _line_length = strlen(_line);
}

void CompanionTelemetryTerminal::advanceLine() {
  _line_length = _line_offset = 0;
  if (_stage == Stage::Header) _stage = Stage::Rows;
  else if (_stage == Stage::Prompt) clear();
  else if (_config_page) {
    if (!_payload[_config_pos]) _stage = Stage::Prompt;
  }
  else if (++_row == _rows) _stage = Stage::Prompt;
}

size_t CompanionTelemetryTerminal::writeTablePage(char* text, size_t capacity) {
  size_t written = 0;
  while (active() && _stage != Stage::Prompt) {
    prepareLine();
    // The app separates inbox replies itself. Join rows within each reply
    // and omit the terminal's CRLF at its end.
    const size_t content_length = _line_length - 2;
    size_t needed = written != 0;
    for (size_t i = 0; i < content_length; ++i) needed += !_config_page && _line[i] == ',' ? 3 : 1;
    if (needed > capacity - written) break;
    if (written != 0) text[written++] = '\n';
    for (size_t i = 0; i < content_length; ++i) {
      if (!_config_page && _line[i] == ',') {
        memcpy(text + written, " | ", 3);
        written += 3;
      } else {
        text[written++] = _line[i];
      }
    }
    advanceLine();
  }
  if (_stage == Stage::Prompt) clear();
  return written;
}

void CompanionTelemetryTerminal::formatExtrema() {
  const bool combined = _payload[0] == CombinedExtrema;
  const unsigned series_count = combined ? 2 : 1;
  const unsigned window = _row / extrema_fields;
  const unsigned bound = _row % extrema_fields;
  const unsigned day = window / series_count;
  const bool temperature = combined ? window % 2 == 0 : _payload[2] == 1;
  const unsigned width = combined ? 6 : 7;
  const uint8_t* data = _payload + (combined ? header_size : 9);
  const size_t base = window * (width * 2 + 48);
  const unsigned slot = bits(data, base + bound * width, width);
  const size_t offset = base + width * 2 + bound * 24;
  char timestamp[22] = "-";
  if (slot < slots_per_day) {
    const uint32_t newest = storage::readLE32(_payload + (combined ? 3 : 5));
    formatTime(timestamp, newest - (day * slots_per_day + slot) * seconds_per_slot,
               _timezone_minutes);
  }
  char previous[12], value[12], next[12];
  formatValue(previous, temperature, bits(data, offset, 8));
  formatValue(value, temperature, bits(data, offset + 8, 8));
  formatValue(next, temperature, bits(data, offset + 16, 8));
  snprintf(_line, sizeof(_line), "%s,%u,%s,%s,%s,%s,%s\r\n", value,
           day + 1, temperature ? "Temperature (C)" : "Battery (V)",
           bound == 0 ? "Min" : "Max", timestamp, previous, next);
}

void CompanionTelemetryTerminal::formatGps(const char* timestamp) {
  const uint8_t origin = _payload[15];
  const size_t offset = size_t(_row) * 28;
  const int north = signedGpsDelta(bits(_payload + gps_header_size, offset, 14));
  const int east = signedGpsDelta(bits(_payload + gps_header_size, offset + 14, 14));
  const char* status = "No fix";
  char lat[16] = "-", lon[16] = "-";
  if (origin != 0xff && _row >= origin) {
    if (_row == origin) status = "Origin fix";
    else if (north == 0 && east == 0) status = "Unchanged or no fix";
    else {
      _latitude += north * 10.0 / meters_per_degree;
      const double scale = meters_per_degree * gpsLatitudeCosine(_latitude);
      if (fabs(scale) > 0.001) _longitude += east * 10.0 / scale;
      const bool clipped = (_payload[16] & 1) &&
          (north == -8192 || north == 8191 || east == -8192 || east == 8191);
      status = clipped ? "Clipped fix" : "Fix";
    }
    if (_row == origin || north || east) {
      if (fabs(_latitude) <= 90.0 && fabs(_longitude) <= 180.0) {
        formatCoordinate(lat, _latitude);
        formatCoordinate(lon, _longitude);
      } else status = "Out of range";
    }
  }
  snprintf(_line, sizeof(_line), "%s,%s,%s,%s\r\n", lat, lon, status, timestamp);
}

void CompanionTelemetryTerminal::formatLine() {
  if (_stage == Stage::Prompt) {
    strcpy(_line, "> ");
    return;
  }
  if (_config_page) { formatConfigLine(); return; }
  const uint8_t type = _payload[0];
  if (_stage == Stage::Header) {
    char time_header[20] = "Time (UTC)";
    if (_timezone_minutes != 0) {
      const unsigned minutes = _timezone_minutes < 0 ? -_timezone_minutes : _timezone_minutes;
      snprintf(time_header, sizeof(time_header), "Time (UTC%c%02u:%02u)",
               _timezone_minutes < 0 ? '-' : '+', minutes / 60, minutes % 60);
    }
    const char* measurement;
    switch (type) {
      case Temperature: measurement = "Temperature (C)"; break;
      case Voltage: measurement = "Battery voltage (V)"; break;
      case Gps: measurement = "Latitude,Longitude,Status"; break;
      case ExternalVoltage:
        snprintf(_line, sizeof(_line), "I2C channel %u (V),%s\r\n", _payload[7], time_header);
        return;
      case Noise: measurement = "Radio1 noise (dBm)"; break;
      case Noise2: measurement = "Radio2 noise (dBm)"; break;
      default:
        snprintf(_line, sizeof(_line), "Value,Day,Series,Extreme,%s,Previous,Next\r\n", time_header);
        return;
    }
    snprintf(_line, sizeof(_line), "%s,%s\r\n", measurement, time_header);
    return;
  }
  if (type == Extrema || type == CombinedExtrema) {
    formatExtrema();
    return;
  }
  char timestamp[22], value[12];
  formatTime(timestamp, storage::readLE32(_payload + 1) + _row * _payload[5] * 60U,
             _timezone_minutes);
  const uint8_t* data = _payload + header_size;
  switch (type) {
    case Gps:
      formatGps(timestamp);
      return;
    case Temperature: {
      const unsigned status = bits(data, _row * 2, 2);
      const unsigned code = status == TelemetryHistory::TEMPERATURE_VALUE
          ? 3 + bits(data + packedBytes(_payload[6], 2), _row * 7, 7)
          : status == TelemetryHistory::TEMPERATURE_NONE ? 0 : status - 1;
      formatValue(value, true, code);
      break;
    }
    case Voltage:
      formatValue(value, false, data[_row]);
      break;
    case ExternalVoltage: {
      const unsigned code = bits(data + 1, _row * ExternalVoltageHistory::SAMPLE_BITS,
                                 ExternalVoltageHistory::SAMPLE_BITS);
      if (code) formatVoltage(value, code * ExternalVoltageHistory::STEP_MILLIVOLTS);
      else strcpy(value, "Missing");
      break;
    }
    default: {
      const unsigned code = bits(data, _row * NoiseFloorHistory::SAMPLE_BITS,
                                 NoiseFloorHistory::SAMPLE_BITS);
      if (code == NoiseFloorHistory::MISSING) strcpy(value, "Missing");
      else if (code == NoiseFloorHistory::MAX) strcpy(value, "MAX");
      else snprintf(value, sizeof(value), "%d", code <= 2 ? -120 + int(code) : -118 + (int(code) - 2) * 2);
      break;
    }
  }
  snprintf(_line, sizeof(_line), "%s,%s\r\n", value, timestamp);
}

} // namespace mesh
#endif
