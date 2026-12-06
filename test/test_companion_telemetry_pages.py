"""Exercise Companion app table delivery with the production decoder and route logic."""

from pathlib import Path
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
    table.append(frame.begin() + 16, frame.end());
    assert(++pages < 16);
  } while (mesh.app_telemetry.table);
  assert(!mesh.sendAppTelemetryPage(&owner));
  assert(table.find("Time (UTC) | Temperature (C)\n") == 0);
  assert(table.find("2026-08-05 11:30 | 26\n") != std::string::npos);
  unsigned lines = 0;
  for (char c : table) if (c == '\n') ++lines;
  assert(lines == 49);
  assert(std::string(reinterpret_cast<const char*>(original + 16), strlen(reply)) == reply);

  mesh.noteAppTelemetryCommand(peer, "get telemetry.temp");
  mesh.prepareAppTelemetry(peer, 123, reply);
  mesh.noteAppTelemetryDelivered(&owner, original, 16 + strlen(reply));
  ++owner.generation;
  assert(!mesh.sendAppTelemetryPage(&owner) && !mesh.app_telemetry.table);
}
'''


class CompanionTelemetryPagesTest(unittest.TestCase):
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
                "c++", "-std=c++17", "-Werror", "-DENABLE_USB_INTERFACE",
                "-I", str(ROOT / "test/mocks"), "-I", str(ROOT / "src"), "-I", str(ROLE),
                str(harness), str(ROLE / "CompanionTelemetryTerminal.cpp"), "-o", str(binary),
            ], check=True, timeout=35)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
