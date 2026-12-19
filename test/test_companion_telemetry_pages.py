"""Exercise Companion app table delivery with the production decoder and route logic."""

import base64
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced


ROOT = Path(__file__).resolve().parents[1]
ROLE = ROOT / "examples/companion_radio"

HARNESS = r'''
#include <cassert>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <helpers/BaseSerialInterface.h>
#include "CompanionTelemetryTerminal.h"

constexpr unsigned PUB_KEY_SIZE = 32;
constexpr uint8_t RESP_CODE_CONTACT_MSG_RECV = 7;
constexpr uint8_t RESP_CODE_CONTACT_MSG_RECV_V3 = 16;
constexpr uint8_t TXT_TYPE_CLI_DATA = 1;
struct ContactInfo { struct { uint8_t pub_key[PUB_KEY_SIZE]{}; } id; };

struct Link : BaseSerialInterface {
  BaseSerialInterface* input = this;
  uint32_t generation = 1;
  bool busy = false, accept = true;
  std::vector<std::vector<uint8_t>> sent;
  uint32_t sessionGeneration() const override { return generation; }
  void enable() override {}
  void disable() override {}
  bool isEnabled() const override { return true; }
  bool isConnected() const override { return true; }
  bool isReadBusy() const override { return false; }
  bool isWriteBusy() const override { return busy; }
  BaseSerialInterface* captureReplyRoute() override { return input; }
  size_t checkRecvFrame(uint8_t[]) override { return 0; }
  size_t writeFrame(const uint8_t* data, size_t len) override {
    if (!accept) return 0;
    sent.emplace_back(data, data + len);
    return len;
  }
};

struct MyMesh {
  Link* _serial;
  struct { float tz_offset = -8.0f; } _prefs;
  uint32_t now = 100;
  uint8_t out_frame[MAX_FRAME_SIZE];
  uint32_t futureMillis(uint32_t delta) const { return now + delta; }
  bool millisHasNowPassed(uint32_t until) const { return int32_t(now - until) >= 0; }
  @STATE@
};
@METHODS@

int main() {
  const char* reply = "> EUDUcWoeMAVZVVVVUVVVVVXVVQACTJlSwEyZMmTJkuXKkyZEeNFARIcOFChQoUOHDiRY0aPI/ypUuXMmTA==";
  Link owner, other;
  MyMesh mesh{&owner};
  ContactInfo peer, impostor;
  peer.id.pub_key[0] = impostor.id.pub_key[0] = 42;
  impostor.id.pub_key[31] = 1;
  mesh.noteAppTelemetryCommand(peer, "7a|get telemetry.temp");
  mesh.prepareAppTelemetry(peer, 123, reply);
  assert(!mesh.app_telemetry.table);  // The correlated client still gets just the raw reply.
  mesh.noteAppTelemetryCommand(peer, "get telemetry.temp");
  mesh.prepareAppTelemetry(impostor, 123, reply);
  assert(!mesh.app_telemetry.table);  // A six-byte prefix alone cannot arm the decoder.
  mesh.prepareAppTelemetry(peer, 123, "> another command's reply");
  mesh.prepareAppTelemetry(peer, 123, reply);
  assert(mesh.app_telemetry.table);
  assert(!mesh.sendAppTelemetryPage(&owner));

  uint8_t original[MAX_FRAME_SIZE] = {RESP_CODE_CONTACT_MSG_RECV_V3};
  memcpy(original + 4, peer.id.pub_key, 6);
  original[10] = 0xff;
  original[11] = TXT_TYPE_CLI_DATA;
  original[12] = 123;
  memcpy(original + 16, reply, strlen(reply));
  mesh.noteAppTelemetryDelivered(&other, original, 16 + strlen(reply));
  assert(!mesh.sendAppTelemetryPage(&owner));
  mesh.noteAppTelemetryDelivered(&owner, original, 16 + strlen(reply));
  assert(!mesh.sendAppTelemetryPage(&other));
  owner.busy = true;
  assert(mesh.sendAppTelemetryPage(&owner) && owner.sent.empty());
  owner.busy = false;
  owner.accept = false;
  assert(mesh.sendAppTelemetryPage(&owner) && owner.sent.empty());
  owner.accept = true;

  std::string table;
  uint8_t timestamp = 123;
  unsigned pages = 0;
  do {
    assert(mesh.sendAppTelemetryPage(&owner));
    const auto& frame = owner.sent.back();
    assert(frame.size() <= 172 && frame.size() > 16);
    assert(memcmp(frame.data(), original, 12) == 0 && frame[12] == ++timestamp);
    assert(frame[16] != '\n' && frame.back() != '\n' && frame.back() != '\r');
    if (!table.empty()) table += '\n';  // The app starts each inbox reply on its own line.
    table.append(frame.begin() + 16, frame.end());
    assert(++pages < 16);
  } while (mesh.app_telemetry.table);
  assert(!mesh.sendAppTelemetryPage(&owner));
  assert(pages > 1 && table.find("\n\n") == std::string::npos);
  assert(table.find("Temperature (C) | Time (UTC-08:00)\n") == 0);
  assert(table.substr(table.rfind('\n') + 1) == "26 | 2026-08-05 03:30");
  unsigned lines = 1;
  for (char c : table) if (c == '\n') ++lines;
  assert(lines == 49);
  assert(std::string(reinterpret_cast<const char*>(original + 16), strlen(reply)) == reply);

  mesh.noteAppTelemetryCommand(peer, "get telemetry.temp");
  mesh.prepareAppTelemetry(peer, 123, reply);
  mesh.noteAppTelemetryDelivered(&owner, original, 16 + strlen(reply));
  ++owner.generation;
  assert(!mesh.sendAppTelemetryPage(&owner) && !mesh.app_telemetry.table);

  const char* config = "C2.1.0+|Hill\\|West|47.58|-122.22|1.19|V4|910.525,62.5,7,6|22";
  mesh.noteAppTelemetryCommand(peer, "7a|get config 1");
  mesh.prepareAppTelemetry(peer, 123, config);
  assert(!mesh.app_telemetry.table);
  mesh.noteAppTelemetryCommand(peer, "get config 1");
  mesh.prepareAppTelemetry(impostor, 123, config);
  mesh.prepareAppTelemetry(peer, 123, "C2.2.19+|10");
  mesh.prepareAppTelemetry(peer, 123, reply);
  assert(!mesh.app_telemetry.table);
  mesh.prepareAppTelemetry(peer, 123, config);
  assert(mesh.app_telemetry.table);
  memcpy(original + 16, config, strlen(config));
  mesh.noteAppTelemetryDelivered(&owner, original, 16 + strlen(config));
  assert(!mesh.sendAppTelemetryPage(&other));
  assert(mesh.sendAppTelemetryPage(&owner));
  const auto& configFrame = owner.sent.back();
  assert(std::string(configFrame.begin()+16, configFrame.end()) ==
    "Config 1 (next: get config 2)\nname=Hill|West\nlat=47.58\nlon=-122.22\n"
    "ver=1.19\nboard=V4\nradio=910.525,62.5,7,6\ntx=22");
  assert(!mesh.sendAppTelemetryPage(&owner));

  // One battery sample just after midnight UTC, so the negative fractional
  // offset changes the calendar date. Exercise the text-terminal path too.
  struct Terminal {
    std::string text;
    size_t write(const uint8_t* data, size_t size) {
      text.append(reinterpret_cast<const char*>(data), size);
      return size;
    }
  } terminal;
  mesh::CompanionTelemetryTerminal decoder;
  assert(decoder.startConfig(config,1));
  while(decoder.active()) decoder.service(terminal);
  assert(terminal.text.find("name=Hill|West\r\nlat=47.58") != std::string::npos);
  terminal.text.clear();
  assert(decoder.startConfig("C1.2.19+|10",2));
  while(decoder.active()) decoder.service(terminal);
  assert(terminal.text.find("flood.max.unscoped=10") != std::string::npos);
  terminal.text.clear();
  const char* battery = "> EgRMF2seAcY=";
  assert(decoder.start(battery, -3.5f));
  while (decoder.active()) decoder.service(terminal);
  assert(terminal.text == "Battery voltage (V),Time (UTC-03:30)\r\n3.84,2026-12-07 20:45\r\n> ");
  char page[156];
  assert(decoder.start(battery, 5.75f));
  size_t size = decoder.writeTablePage(page, sizeof(page));
  assert(std::string(page, size) == "Battery voltage (V) | Time (UTC+05:45)\n3.84 | 2026-12-08 06:00");
  assert(decoder.start(battery, 0));
  size = decoder.writeTablePage(page, sizeof(page));
  assert(std::string(page, size) == "Battery voltage (V) | Time (UTC)\n3.84 | 2026-12-08 00:15");
}
'''


class CompanionTelemetryPagesTest(unittest.TestCase):
    def test_mesh_pocket_full_gps_matches_standard_decoder(self):
        # Cover both poles, a typical track, clipped steps and the limits of
        # signed E7 input. Use the real 24-row wire layout and table renderer.
        pages = []
        for lat, north, east in (
            (475800000, 1, -2), (0, -8192, 8191), (899990000, 0, 1),
            (-899990000, 0, -1), (900000000, 0, 1), (-900000000, 0, -1),
            (2147483647, 8191, 1), (-2147483648, -8192, -1),
        ):
            header = struct.pack("<BIBBiiBB", 0x13, 1700000000, 30, 24, lat, 0, 0, 1)
            step = ((north & 0x3fff) << 14) | (east & 0x3fff)
            bits = 0
            for _ in range(23):
                bits = (bits << 28) | step
            pages.append(base64.b64encode(header + bits.to_bytes(84, "big")).decode())
        source = r'''
#include <cassert>
#include "CompanionTelemetryTerminal.cpp"
int main(int argc, char** argv) {
  for (int i = -232000; i <= 232000; ++i) {
    const double degrees = i / 1000.0;
    const double reference = cos(degrees * mesh::degrees_to_radians);
    assert(fabs(mesh::gpsLatitudeCosine(degrees) - reference) < 2e-15);
  }
  for (int i = 1; i < argc; ++i) {
    mesh::CompanionTelemetryTerminal decoder;
    assert(decoder.start(argv[i], 0));
    while (decoder.active()) {
      char page[156];
      const size_t n = decoder.writeTablePage(page, sizeof(page));
      assert(n > 0);
      fwrite(page, 1, n, stdout);
    }
  }
}
'''
        with tempfile.TemporaryDirectory(prefix="pocket-gps-") as temp:
            harness = Path(temp) / "gps.cpp"
            harness.write_text(source)
            binary = Path(temp) / "gps"
            def render(*flags):
                subprocess.run([
                    "c++", "-std=c++17", "-O2", "-Werror", *flags,
                    "-I", str(ROOT / "test/mocks"), "-I", str(ROOT / "src"), "-I", str(ROLE),
                    str(harness), "-o", str(binary),
                ], check=True, timeout=35)
                return subprocess.check_output([str(binary), *pages], timeout=10)
            reference = render()
            self.assertIn(b"Clipped fix", reference)
            self.assertIn(b"Out of range", reference)
            self.assertEqual(render("-DHELTEC_MESH_POCKET=1", "-DCOMPANION_RADIO_FULL=1",
                                    "-DBLE_PIN_CODE=123456", "-DENABLE_OTA=1"), reference)

    def test_raw_frame_then_complete_table_on_original_route(self):
        header = (ROLE / "MyMesh.h").read_text()
        source = (ROLE / "MyMesh.cpp").read_text()
        state = header[header.index("  struct AppTelemetryReply {"):
                       header.index("  bool sendAppTelemetryPage(")]
        methods = "\n".join(extract_braced(source, name) for name in (
            "void MyMesh::expireAppTelemetry(",
            "void MyMesh::noteAppTelemetryCommand(",
            "void MyMesh::prepareAppTelemetry(",
            "void MyMesh::noteAppTelemetryDelivered(",
            "bool MyMesh::sendAppTelemetryPage(",
        ))
        with tempfile.TemporaryDirectory(prefix="companion-telemetry-pages-") as temp:
            harness = Path(temp) / "main.cpp"
            harness.write_text(HARNESS.replace(
                "@STATE@", state + "bool sendAppTelemetryPage(BaseSerialInterface*);"
            ).replace("@METHODS@", methods))
            binary = Path(temp) / "telemetry-pages"
            subprocess.run([
                "c++", "-std=c++17", "-Werror",
                "-I", str(ROOT / "test/mocks"), "-I", str(ROOT / "src"), "-I", str(ROLE),
                str(harness), str(ROLE / "CompanionTelemetryTerminal.cpp"), "-o", str(binary),
            ], check=True, timeout=35)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
