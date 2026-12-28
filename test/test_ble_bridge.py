"""Simulate two receivers feeding a common BLE hub, with both filesystem backends."""
import hashlib
import hmac
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
HELPERS = SRC / "helpers"


class BleBridgeTests(unittest.TestCase):
    def test_bridge(self):
        for platform in ("NRF52", "ESP32"):
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as directory:
                self.exercise(platform, Path(directory))

    def exercise(self, platform, work):
        # Stage only sources whose quoted includes need test dependencies.
        (work / "bridges").mkdir()
        (work / "helpers").mkdir()
        for name in ("BleBridge.cpp", "RadioDirectionSettings.cpp", "RadioDirectionSettings.h",
                     "ContactFileTransaction.h", "bridges/BleBridge.h",
                     "bridges/BridgeBase.h", "bridges/BridgeBase.cpp"):
            shutil.copyfile(HELPERS / name, work / name)
        shutil.copyfile(ROOT / "test/fixtures/radio_profiles/mocks/helpers/IdentityStore.h",
                        work / "IdentityStore.h")
        (work / "helpers/IdentityStore.h").write_text('#include "../IdentityStore.h"\n')
        (work / "FilePresence.h").write_text("""
#pragma once
namespace mesh {
template<class T> bool filePresence(T* fs, const char* path, bool& exists) {
  exists = fs->exists(path);
  return true;
}
}
""")
        (work / "helpers/CommonCLI.h").write_text("""
#include <cstdio>
uint32_t millis();
struct NodePrefs { unsigned bridge_delay, bridge_pkt_src; char bridge_secret[16] = {}; };
""")
        (work / "Arduino.h").write_text("#pragma once\n")
        (work / "RTClib.h").write_text("""
struct DateTime {
  DateTime(unsigned) {}
  int hour(){return 0;} int minute(){return 0;} int second(){return 0;}
  int day(){return 1;} int month(){return 1;} int year(){return 2026;}
};
""")
        (work / "nrf_soc.h").write_text(
            "#define NRF_SUCCESS 0\nint sd_rand_application_vector_get(uint8_t*, uint8_t);\n")
        (work / "esp_system.h").write_text("void esp_fill_random(void*, size_t);\n")
        mesh = (SRC / "Mesh.h").read_text()
        (work / "Mesh.h").write_text("#pragma once\n#include <Dispatcher.h>\nnamespace mesh {\n"
            + mesh[mesh.index("class MeshTables {"):mesh.index("class Mesh : public")] + "}\n")
        extra = []
        crypto = os.environ.get("BLE_TEST_CRYPTO")
        if crypto:
            extra = ["-I" + crypto, *(str(Path(crypto) / f) for f in ("Hash.cpp", "SHA256.cpp", "Crypto.cpp"))]
        else:
            (work / "Crypto.h").write_text("""
#pragma once
#include <cstring>
inline bool secure_compare(const void* a,const void* b,size_t n){return !memcmp(a,b,n);}
""")
        if platform == "NRF52":
            extra.append("-DATOMIC_FILE_WRITER_IMPLEMENTATION")
        exe = work / "bridge"
        command = [os.environ.get("CXX", "c++"), "-std=c++17", "-O1", "-DWITH_BLE_BRIDGE=1",
                   "-D" + platform + "_PLATFORM=1", *extra, "-I" + str(work),
                   "-I" + str(ROOT / "test/mocks"), "-I" + str(SRC), "-I" + str(HELPERS),
                   "-I" + str(HELPERS / "bridges"), str(ROOT / "test/fixtures/ble_bridge/main.cpp"),
                   str(SRC / "Packet.cpp"), str(HELPERS / "StaticPoolPacketManager.cpp"), "-o", str(exe)]
        compile_result = subprocess.run(command, capture_output=True, text=True, timeout=90)
        self.assertEqual(compile_result.returncode, 0, compile_result.stderr[:3200])
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=15)
        self.assertEqual(run.returncode, 0, run.stderr)
        data = bytes.fromhex(run.stdout.strip())
        self.assertEqual(len(data), 240)
        self.assertEqual(data[:2], bytes([239, 0x21]))
        self.assertEqual(data[26:32], bytes([255, 0, 0, 0, 255, 0]))
        self.assertEqual(data[32:-16], bytes((255 + i) % 256 for i in range(192)))
        self.assertEqual(data[-16:], hmac.new(bytes([1]) + bytes(31), data[:-16], hashlib.sha256).digest()[:16])


if __name__ == "__main__":
    unittest.main()
