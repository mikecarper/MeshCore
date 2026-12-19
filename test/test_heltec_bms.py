"""Exercise the original MeshTower BQ4050 and admin command handlers."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "test/fixtures/heltec_bms"


def server_dispatch():
    """Compile the role check and the actual server handoffs with a one-client ACL."""
    acl = (ROOT / "src/helpers/ClientACL.h").read_text(encoding="utf-8")
    common = (ROOT / "src/helpers/CommonCLI.cpp").read_text(encoding="utf-8")
    repeater = (ROOT / "examples/simple_repeater/MyMesh.cpp").read_text(encoding="utf-8")
    room = (ROOT / "examples/simple_room_server/MyMesh.cpp").read_text(encoding="utf-8")
    roles = "\n".join(line for line in acl.splitlines() if line.startswith("#define PERM_ACL_"))
    admin = next(line for line in acl.splitlines() if "bool isAdmin() const" in line)
    start = common.index("if (mesh::power::handleHeltecBmsCommand(")
    bms = common[start:common.index(";", start) + 1]
    relay = next(line for line in repeater.splitlines()
                 if "_cli.handleCommand(sender_timestamp, command, reply, sender);" in line)
    start = room.index("const ClientInfo* sender =", room.index("void MyMesh::handleCommand("))
    room_dispatch = room[start:room.index("#else", start)]
    return f"""
{roles}
struct ClientInfo {{
  uint8_t permissions;
  {admin}
}};
struct Server {{
  struct {{
    ClientInfo client;
    int getNumClients() const {{ return 1; }}
    ClientInfo* getClientByIdx(int i) {{ assert(i == 0); return &client; }}
  }} acl;
  struct {{
    void handleCommand(uint32_t sender_timestamp, const char *command, char *reply,
                       const ClientInfo* remote_client = nullptr) {{
      auto* _board = &board;
      {bms}
      assert(false);
    }}
  }} _cli;
  std::string run(bool room, const char* command, int index = 0) {{
    char reply[160] = {{}};
    uint32_t sender_timestamp = 1234;
    if (room) {{
      int gpio_client_index = index;
      {room_dispatch}
    }} else {{
      auto* sender = index == 0 ? &acl.client : nullptr;
      {relay}
    }}
    return reply;
  }}
}};
"""


class HeltecBmsTests(unittest.TestCase):
    def compile_and_run(self, variant, define, files, fixture):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            for name in files:
                (tmp / name).write_text('#include "fake.h"\n', encoding="ascii")
            if define == "HELTEC_MESH_SOLAR":
                (tmp / "server.h").write_text(server_dispatch(), encoding="utf-8")
            binary = tmp / "test"
            subprocess.run([
                "c++", "-std=c++11", "-Wall", "-Wextra", "-Werror", "-fno-pie", "-no-pie",
                "-fsanitize=address,undefined", "-g", "-D" + define, "-I", str(tmp), "-I",
                str(FIXTURES), "-I", str(ROOT / "src"), "-I", str(ROOT / "variants" / variant),
                str(FIXTURES / fixture), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)

    def test_mesh_solar_gauge(self):
        self.compile_and_run("heltec_mesh_solar", "HELTEC_MESH_SOLAR",
                             ("Arduino.h", "meshSolarApp.h", "CayenneLPP.h"), "gauge.cpp")


if __name__ == "__main__":
    unittest.main()
