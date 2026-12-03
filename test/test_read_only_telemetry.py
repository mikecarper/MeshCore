import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_replay_reset_integration import extract_braced


ROOT = Path(__file__).resolve().parents[1]


QUERY_AND_PASSWORD_RECORD = r'''
#include <cassert>
#include <cstddef>
#include <vector>
#include "helpers/ReadOnlyPasswordPrefs.h"
#include "helpers/ReadOnlyTelemetryQuery.h"
#include "helpers/UnscopedFloodLimits.h"

struct File {
  std::vector<uint8_t> bytes;
  size_t cursor = 0;
  size_t size() const { return bytes.size(); }
  bool seek(size_t offset) {
    cursor = offset;
    return offset <= bytes.size();
  }
  size_t read(uint8_t* buffer, size_t count) {
    if (cursor + count > bytes.size()) return 0;
    memcpy(buffer, bytes.data() + cursor, count);
    cursor += count;
    return count;
  }
};

int main() {
  using mesh::cli::isReadOnlyTelemetryQuery;
  for (const char* query : {"get telemetry.temp 2", "  aB|Get telemetry.volt minmax",
                           "get telemetry.noise2", "get telemetry.gps 1",
                           "get telemetry.minmax", "get telemetry.volt.i2c 1 3",
                           "get telemetry.tx.types", "get telemetry.tx.noise",
                           "get telemetry.access\r\n"}) {
    assert(isReadOnlyTelemetryQuery(query));
  }
  for (const char* command : {"", "g", "get", "get telemetry.*", "get telemetry.voltage",
                             "set telemetry.gps 12", "AB|send telemetry.tx now",
                             "get telemetry.tx.password", "get ro.password",
                             "get prv.key", "get telemetry.tx.temp;reboot"}) {
    assert(!isReadOnlyTelemetryQuery(command));
  }

  using mesh::ReadOnlyPasswordPrefs;
  using mesh::UnscopedFloodLimits;
  File file;
  file.bytes.resize(42);
  char password[16] = "reader-12345678";
  char loaded[16] = "stale";
  ReadOnlyPasswordPrefs::read(file, 42, loaded);
  assert(loaded[0] == 0);
  assert(ReadOnlyPasswordPrefs::valid(password));
  assert(!ReadOnlyPasswordPrefs::valid("reader-123456789"));
  assert(!ReadOnlyPasswordPrefs::valid("reader\n"));
  uint8_t record[ReadOnlyPasswordPrefs::RecordSize];
  assert(ReadOnlyPasswordPrefs::encode(password, record));

  UnscopedFloodLimits::Slots limits{};
  uint8_t flood_record[UnscopedFloodLimits::RecordSize];
  assert(!UnscopedFloodLimits::encode(limits, flood_record));
  limits[4] = 12;
  assert(UnscopedFloodLimits::encode(limits, flood_record));
  file.bytes.insert(file.bytes.end(), flood_record, flood_record + sizeof(flood_record));
  file.bytes.insert(file.bytes.end(), record, record + sizeof(record));
  file.bytes.insert(file.bytes.end(), 8, 0xa5); // a later platform footer
  UnscopedFloodLimits::Slots restored{};
  const size_t offset = UnscopedFloodLimits::read(file, 42, restored);
  assert(offset == 42 + sizeof(flood_record) && restored[4] == 12);
  ReadOnlyPasswordPrefs::read(file, offset, loaded);
  assert(strcmp(loaded, password) == 0);
  file.bytes[offset + 4] ^= 0x20;
  ReadOnlyPasswordPrefs::read(file, offset, loaded);
  assert(loaded[0] == 0);

  file.bytes.resize(42);
  file.bytes.insert(file.bytes.end(), record, record + sizeof(record));
  const size_t no_flood_record = UnscopedFloodLimits::read(file, 42, restored);
  assert(no_flood_record == 42 && restored[4] == 0);
  ReadOnlyPasswordPrefs::read(file, no_flood_record, loaded);
  assert(strcmp(loaded, password) == 0);
  file.bytes.pop_back();
  ReadOnlyPasswordPrefs::read(file, 42, loaded);
  assert(loaded[0] == 0);
}
'''


class ReadOnlyTelemetryTest(unittest.TestCase):
    def compile_and_run(self, source):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if compiler is None:
            self.skipTest("host C++ compiler required")
        with tempfile.TemporaryDirectory(prefix="mesh-read-only-telemetry-") as temporary:
            cpp = Path(temporary) / "test.cpp"
            binary = cpp.with_suffix("")
            cpp.write_text(source)
            built = subprocess.run(
                [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I",
                 str(ROOT / "src"), str(cpp), "-o", str(binary)],
                capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
            self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)

    def test_read_only_queries_and_optional_password_record(self):
        self.compile_and_run(QUERY_AND_PASSWORD_RECORD)

    def test_repeater_telemetry_cli_is_read_only_for_both_reader_roles(self):
        repeater = (ROOT / "examples/simple_repeater/MyMesh.cpp").read_text()
        acl = (ROOT / "src/helpers/ClientACL.h").read_text()
        permissions = "\n".join(line for line in acl.splitlines() if line.startswith("#define PERM_ACL_"))
        role_check = extract_braced(repeater, "static bool isTelemetryCliReader(")
        receive = extract_braced(repeater, "void MyMesh::onPeerDataRecv(")
        text_gate = re.search(r"else (if \(type == PAYLOAD_TYPE_TXT_MSG && len > 5.+?\{)", receive, re.S)[1]
        query_gate = re.search(r"if \(isTelemetryCliReader\(\*client\).*?return;", receive, re.S)[0]
        deferred = extract_braced(repeater, "MyMesh::processDeferredCliCommand()")
        defer_gate = deferred[deferred.index("  const bool telemetry_query"):
                              deferred.index("#if MESH_ENABLE_HOST_CLI")]
        command = extract_braced(repeater, "void MyMesh::handleCommand(uint32_t sender_timestamp, ClientInfo* sender,")
        handler_gate = command[command.index("{") + 1:command.index("  _wireless_usb_command")]
        self.compile_and_run(r'''
#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <helpers/ReadOnlyTelemetryQuery.h>
''' + permissions + r'''
struct ClientInfo {
  uint8_t permissions;
  bool isAdmin() const { return (permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_ADMIN; }
  bool isRegionMgr() const { return (permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_REGION_MGR; }
  bool isFilterMgr() const { return (permissions & PERM_ACL_ROLE_MASK) == PERM_ACL_FILTER_MGR; }
};
''' + role_check + r'''
static void receive(ClientInfo* client, const char* command, bool& accepted) {
  const int PAYLOAD_TYPE_TXT_MSG = 1, type = PAYLOAD_TYPE_TXT_MSG, len = 6;
''' + text_gate + "\n" + query_gate + r'''
    accepted = true;
  }
}
static void clearDeferredCliCommand() {}
static void deferred(ClientInfo* client, const char* command, bool& accepted) {
  struct { const char* command; } deferred_cli_command{command};
''' + defer_gate + r'''
  accepted = true;
}
static void handler(ClientInfo* sender, const char* command, char* reply) {
''' + handler_gate + r'''
  strcpy(reply, "OK");
}
int main() {
  for (uint8_t role : {PERM_ACL_READ_ONLY, PERM_ACL_READ_WRITE}) {
    ClientInfo client{uint8_t(0x80 | role)};
    for (const char* query : {"get telemetry.volt", "aa|Get telemetry.gps 1"}) {
      bool accepted = false;
      receive(&client, query, accepted);
      assert(accepted);
      accepted = false;
      deferred(&client, query, accepted);
      assert(accepted);
      char reply[160]{};
      handler(&client, query, reply);
      assert(strcmp(reply, "OK") == 0);
    }
    for (const char* command : {"set telemetry.access all", "send telemetry.tx now", "get ro.password"}) {
      bool accepted = false;
      receive(&client, command, accepted);
      deferred(&client, command, accepted);
      assert(!accepted);
      char reply[160]{};
      handler(&client, command, reply);
      assert(strcmp(reply, "Err - not permitted") == 0);
    }
  }
  ClientInfo guest{PERM_ACL_GUEST};
  bool accepted = false;
  receive(&guest, "get telemetry.volt", accepted);
  deferred(&guest, "get telemetry.volt", accepted);
  assert(!accepted);
}
''')

    def test_password_support_and_policy_save_failure(self):
        common = (ROOT / "src/helpers/CommonCLI.cpp").read_text()
        header = (ROOT / "src/helpers/CommonCLI.h").read_text()
        capability = extract_braced(header, "virtual bool supportsReadOnlyPassword()")
        modes = "\n".join(line for line in header.splitlines() if line.startswith("#define TELEMETRY_ACCESS_"))
        roles = {}
        for role, path in (
            ("Repeater", "examples/simple_repeater/MyMesh.h"),
            ("RoomServer", "examples/simple_room_server/MyMesh.h"),
            ("Sensor", "examples/simple_sensor/SensorMesh.h"),
        ):
            roles[role] = extract_braced((ROOT / path).read_text(), "bool supportsReadOnlyPassword()")
        self.compile_and_run(r'''
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <helpers/CLICommandUtils.h>
#include <helpers/CLIReplyText.h>
#include <helpers/ReadOnlyPasswordPrefs.h>
''' + modes + "\nstruct Callbacks {\n" + capability + "\n};\n"
            + "\n".join(f"struct {role} : Callbacks {{ {override} }};" for role, override in roles.items()) + r'''
struct Settings {
  struct Prefs {
    uint8_t telemetry_access = TELEMETRY_ACCESS_ALL;
    char password[16] = "admin", guest_password[16] = "guest", ro_password[16] = {};
  } prefs, *_prefs = &prefs;
  Callbacks* _callbacks;
  bool save_ok = true;
  int saves = 0;
  bool trySavePrefs() { ++saves; return save_ok; }
  static bool configKeyEquals(const char* a, const char* b) { return strcmp(a, b) == 0; }
  explicit Settings(Callbacks& callbacks) : _callbacks(&callbacks) {}
  void set(const char* config, char* reply) {
''' + extract_braced(common, 'if (memcmp(config, "telemetry.access ", 17)') + " else "
            + extract_braced(common, 'if (strncmp(config, "ro.password", 11)') + r'''
  }
  void get(const char* config, char* reply) {
''' + extract_braced(common, 'if (configKeyEquals(config, "ro.password"))') + r'''
  }
};
int main() {
  char reply[160];
  Callbacks other;
  Settings unsupported(other);
  unsupported.set("ro.password reader", reply);
  assert(strstr(reply, "unsupported") && unsupported.saves == 0 && unsupported.prefs.ro_password[0] == 0);
  strcpy(unsupported.prefs.ro_password, "stale");
  unsupported.get("ro.password", reply);
  assert(strstr(reply, "unsupported") && !strstr(reply, "stale"));
  Repeater repeater;
  RoomServer room;
  Sensor sensor;
  Callbacks* roles[] = {&repeater, &room, &sensor};
  for (Callbacks* role : roles) {
    Settings supported(*role);
    supported.set("ro.password reader", reply);
    assert(!strcmp(reply, "OK") && supported.saves == 1);
    supported.get("ro.password", reply);
    assert(!strcmp(reply, "> reader"));
    supported.set("ro.password", reply);
    assert(!strcmp(reply, "OK") && supported.prefs.ro_password[0] == 0);
  }
  unsupported.set("telemetry.access acl", reply);
  assert(!strcmp(reply, "OK") && unsupported.prefs.telemetry_access == TELEMETRY_ACCESS_ACL);
  unsupported.save_ok = false;
  unsupported.set("telemetry.access all", reply);
  assert(strstr(reply, "save unconfirmed") && unsupported.prefs.telemetry_access == TELEMETRY_ACCESS_ACL);
}
''')


if __name__ == "__main__":
    unittest.main()
