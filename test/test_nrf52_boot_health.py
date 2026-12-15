"""Exercise the nRF52 health acknowledgement without a radio."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class BootHealthTest(unittest.TestCase):
    def test_armed_health_and_pending_trial(self):
        cxx = shutil.which(os.environ.get("CXX", "g++"))
        if not cxx:
            self.skipTest("C++ compiler unavailable")
        with tempfile.TemporaryDirectory() as directory:
            test = Path(directory) / "health.cpp"
            test.write_text("""
#include <cassert>
#include <helpers/nrf52/BootHealth.h>
#include <helpers/ota/OtaRollback.h>
namespace mesh { namespace ota {
static bool pending = true;
static bool ran;
static int checks;
static volatile uint32_t handoff[] = {0xb81cf342u, 0x52d42100u, ~0x52d42100u};
bool ota_nrf52_trial_pending() { ++checks; return pending; }
void ota_nrf52_confirm_pending_trial() { ran = true; }
void confirmBootHealth() {
    assert(ran);
    acknowledgeBoot(handoff[0], 0xffffff00u, uint32_t(0xffffff00u + 10000u), ota_nrf52_trial_pending);
}
} }
int main() {
    using namespace mesh::ota;
    for (uint32_t i = 0; i < 3; ++i) {
        volatile uint32_t word = 0xb81cf340u + i;
        assert(!acknowledgeBoot(word, 10, 10009, ota_nrf52_trial_pending));
        assert(word == 0xb81cf340u + i);
    }
    assert(checks == 0);
    ota_nrf52_confirm_trial();
    assert(handoff[0] == 0xb81cf342u && checks == 1);
    pending = false;
    ota_nrf52_confirm_trial();
    assert(handoff[0] == 0xb81cf343u && checks == 2);
    assert(handoff[1] == 0x52d42100u && handoff[2] == ~handoff[1]);
    for (uint32_t i = 0; i <= 5; ++i) {
        volatile uint32_t word = 0xb81cf33fu + i;
        bool armed = i > 0 && i < 4;
        assert(acknowledgeBoot(word, 10, 10010, ota_nrf52_trial_pending) == armed);
        assert(word == (armed ? 0xb81cf343u : 0xb81cf33fu + i));
    }
}
""", encoding="ascii")
            binary = test.with_suffix(".exe")
            subprocess.run([cxx, "-std=c++11", "-Wall", "-Werror", "-DNRF52_PLATFORM",
                            "-DENABLE_OTA", "-DOTA_QSPI_STORE", "-I", str(Path(__file__).resolve().parents[1] / "src"),
                            str(test), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
