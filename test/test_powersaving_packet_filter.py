"""Run the actual filter, parser and settings codec with a memory filesystem."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REPEATER = ROOT / 'examples/simple_repeater'

ARDUINO = r"""
#pragma once
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <map>
inline uint32_t& millis() { static uint32_t now = 0; return now; }
struct Stream {
  std::string* data;
  size_t at;
  explicit Stream(std::string* data = nullptr) : data(data), at(0) {}
  explicit operator bool() const { return data; }
  size_t available() { return data->size() - at; }
  int read() { return available() ? (uint8_t)(*data)[at++] : -1; }
  size_t print(const char* s) { *data += s; return strlen(s); }
  size_t print(char* s) { return print(static_cast<const char*>(s)); }
  size_t print(char c) { *data += c; return 1; }
  template<typename T> size_t print(T n, int = 10) { return print(std::to_string(n).c_str()); }
  void printf(const char*, ...) {}
  void flush() {}
  bool getWriteError() { return false; }
  void close() {}
};
static Stream Serial;
using File = Stream;
struct FILESYSTEM {
  std::map<std::string, std::string> files;
  bool fail = false;
  File open(const char* name, const char* mode = "r") {
    if (*mode == 'w') files[name].clear();
    return files.count(name) ? File(&files[name]) : File();
  }
  void remove(const char* name) { files.erase(name); }
  bool rename(const char* from, const char* to) {
    if (fail) return false;
    files[to] = files.at(from); remove(from); return true;
  }
};
"""

UTILS = r"""
namespace mesh { struct Utils {
  static void printHex(Stream& f, uint8_t* data, int len) {
    for (int i = 0; i < len; ++i) {
      char text[3]; snprintf(text, sizeof text, "%02X", data[i]); f.print(text);
    }
  }
  static void fromHex(uint8_t* data, int len, const char* text) {
    for (int i = 0; i < len && text[2*i]; ++i) sscanf(text + 2*i, "%2hhx", data+i);
  }
}; }
"""

HARNESS = r"""
#include <Packet.h>
mesh::Packet::Packet() : header(0), payload_len(0), path_len(0), transport_codes{}, path{}, payload{},
    _rssi(0), _snr(0), tx_cr(0), flood_retry_policy(0) {}
struct ClientInfo {};
struct RegionEntry { int id; };
class RegionMap {
 public:
  RegionEntry* findByName(const char*) { return nullptr; }
  RegionEntry* findMatch(mesh::Packet*, int) { return nullptr; }
};
#include "ChannelFilter.cpp"

int main() {
  ChannelFilter filter;
  FILESYSTEM fs;
  ClientInfo admin;
  mesh::Packet pkt;
  pkt.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ADVERT << PH_TYPE_SHIFT);
  pkt.payload_len = 101;
  pkt.payload[100] = 0x84;
  pkt.payload[0] = 0xAB; pkt.payload[1] = 0xCD; pkt.payload[2] = 0xEF;
  auto run = [&](const char* args) {
    char reply[160] = {};
    filter.handleCommand(args, reply, fs, &admin);
    return std::string(reply);
  };
  assert(run("clear 2").find("Err") == 0);
  assert(run("add drop advtype eq sensor and source 0xABCDEF").find("OK") == 0);
  assert(!filter.isPending() && !filter.evaluate(&pkt, -87));
  millis() = UINT32_MAX - 4000;
  assert(run("enable 0").find("filter confirm") != std::string::npos);
  assert(filter.isPending() && filter.evaluate(&pkt, -87));
  pkt.payload[2] = 0xFF;
  assert(!filter.evaluate(&pkt, -87));
  pkt.payload[2] = 0xEF;
  millis() += 300000;
  assert(run("confirm").find("nothing") != std::string::npos);
  assert(!filter.isPending() && !filter.evaluate(&pkt, -87));
  assert(run("enable 0").find("OK") == 0 && filter.evaluate(&pkt, -87));
  assert(run("confirm").find("saved") != std::string::npos);
  ChannelFilter reboot;
  reboot.load(fs);
  assert(reboot.evaluate(&pkt, -87));
  assert(run("edit 0 drop advtype eq chat").find("enabled") != std::string::npos);
  assert(!filter.evaluate(&pkt, -87));
  pkt.payload[100] = 0x81;
  assert(filter.evaluate(&pkt, -87));
  fs.fail = true;
  assert(run("confirm").find("failed") != std::string::npos && filter.isPending());
  millis() += 300001;
  filter.loop(fs);
  assert(!filter.isPending() && !filter.evaluate(&pkt, -87));
  fs.fail = false;
  assert(run("2 mode drop").find("OK") == 0 && !filter.isPending());
  assert(run("set profile 2").find("confirm") != std::string::npos);
  assert(filter.evaluate(&pkt, -87));
  assert(run("confirm").find("saved") != std::string::npos);
  assert(run("list").find("drop") != std::string::npos);
  char reply[160] = {};
  filter.handleCommand("set profile 1", reply, fs);
  assert(!filter.isPending() && !filter.evaluate(&pkt, -87));
}
"""


class PacketFilterTests(unittest.TestCase):
    def test_filter_command_and_forwarding(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            (folder / "helpers").mkdir()
            (folder / "helpers/IdentityStore.h").write_text('#include <Arduino.h>\n')
            (folder / "Arduino.h").write_text(ARDUINO)
            (folder / "Utils.h").write_text(UTILS)
            (folder / "MyMesh.h").write_text('')
            (folder / "ChannelFilter.cpp").write_bytes((REPEATER / "ChannelFilter.cpp").read_bytes())
            (folder / "main.cpp").write_text(HARNESS)
            binary = folder / "filter"
            subprocess.run(["g++", "-std=c++17", "-I", folder, "-I", ROOT / "src",
                            "-I", REPEATER, "-DESP32_PLATFORM=1", "-DMESH_REPEATER_REQUIRE_PSRAM=1",
                            folder / "main.cpp", REPEATER / "FilterParser.cpp",
                            ROOT / "src/helpers/ConfigSerializer.cpp", "-o", binary], check=True)
            subprocess.run([binary], check=True)


if __name__ == '__main__':
    unittest.main()
