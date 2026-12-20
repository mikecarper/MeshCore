"""Exercise the radio's DFU choices with fake buttons and reboot destinations."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced

ROOT = Path(__file__).resolve().parents[1]


class CompanionDfuMenuTests(unittest.TestCase):
    def test_menu(self):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("requires a C++ compiler")
        screen = (ROOT / "examples/companion_radio/ui-new/UITask.cpp").read_text()
        keys = (ROOT / "src/helpers/ui/UIScreen.h").read_text()
        menu = screen[screen.index("enum class DfuChoice"):screen.index("void pollDfu()")]
        menu += extract_braced(screen, "void pollDfu()")
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            (work / "keys.h").write_text("\n".join(
                line for line in keys.splitlines() if line.startswith("#define KEY_")))
            (work / "menu.inc").write_text(menu)
            (work / "check.cpp").write_text(HARNESS)
            subprocess.run([compiler, "-std=c++11", "-Wall", "-Wextra", "-Werror",
                            "check.cpp", "-o", "check"], cwd=work, check=True)
            subprocess.run([str(work / "check")], check=True)


HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include "keys.h"
#define SELECT_LABEL "HOLD"
#define PIN_USER_BTN 1
namespace mesh {
  bool locked = false;
  bool usbDataLocked() { return locked; }
}
struct {
  bool held = false;
  int alerts = 0;
  int redraws = 0;
  void gotoHomeScreen() { ++redraws; }
  bool isButtonPressed() { return held; }
  void showAlert(const char*, int) { ++alerts; }
} task;
struct {
  bool saved = true;
  bool prepareForUserShutdown() { return saved; }
} the_mesh;
struct {
  int usb = 0, ble = 0;
  bool rebootToUf2Bootloader() { ++usb; return true; }
  bool supportsLegacyBleDfuEntry() const { return true; }
  bool rebootToBleBootloader(bool legacy) { assert(legacy); ++ble; return true; }
} board;
struct Home {
  decltype(task)* _task = &task;
  #include "menu.inc"
  unsigned exits = 0;
  void showFirstPage() { ++exits; _dfu = DfuChoice::Closed; }
} home;
int main() {
  auto key = [](uint8_t input) { assert(home.handleDfuInput(input)); home.pollDfu(); };
  assert(!strcmp(home.dfuTitle(), "Updates") && !strcmp(home.dfuHint(), "Hold to Select"));
  assert(!strcmp(home.dfuNext(), "DFU Mode") && !*home.dfuExit());
  assert(!home.handleDfuInput(KEY_NEXT));
  task.held = true;
  home.pollDfu();
  assert(!strcmp(home.dfuHint(), "Keep holding USER") && !*home.dfuNext());
  key(KEY_ENTER);
  assert(!strcmp(home.dfuTitle(), "Release USER") && !strcmp(home.dfuHint(), "to choose BLE or USB"));
  assert(task.redraws == 1 && !board.ble && !board.usb);
  task.held = false;
  home.pollDfu();
  assert(task.redraws >= 2);
  assert(!strcmp(home.dfuTitle(), "BLE DFU") && !strcmp(home.dfuNext(), "Tap for USB"));
  assert(!strcmp(home.dfuExit(), "Double tap to exit") && !strcmp(home.dfuHint(), "Hold to start"));
  key(KEY_NEXT);
  assert(!strcmp(home.dfuTitle(), "USB DFU") && !strcmp(home.dfuNext(), "Tap for BLE"));
  key(KEY_NEXT);
  assert(!strcmp(home.dfuTitle(), "BLE DFU"));
  key(KEY_PREV);
  assert(home.exits == 1 && !strcmp(home.dfuTitle(), "Updates"));
  key(KEY_ENTER);
  key(KEY_NEXT);
  key(KEY_PREV);
  assert(home.exits == 2 && !strcmp(home.dfuTitle(), "Updates"));
  key(KEY_ENTER);
  key(KEY_CANCEL);
  assert(!board.ble && !board.usb);

  key(KEY_ENTER);
  key(KEY_NEXT);
  task.held = true;
  key(KEY_ENTER);
  home.pollDfu();
  assert(!strcmp(home.dfuTitle(), "Release USER") && !strcmp(home.dfuHint(), "to start USB DFU"));
  assert(!board.usb);
  task.held = false;
  home.pollDfu();
  home.pollDfu();
  assert(board.usb == 1 && !board.ble);

  mesh::locked = true;
  key(KEY_ENTER);
  key(KEY_NEXT);
  assert(!strcmp(home.dfuHint(), "USB locked"));
  key(KEY_ENTER);
  assert(board.usb == 1 && !board.ble && task.alerts == 1);
  key(KEY_CANCEL);
  key(KEY_ENTER);
  task.held = true;
  key(KEY_ENTER);
  assert(!board.ble && !strcmp(home.dfuTitle(), "Release USER"));
  task.held = false;
  home.pollDfu();
  assert(board.ble == 1);
  the_mesh.saved = false;
  key(KEY_ENTER);
  key(KEY_ENTER);
  assert(board.ble == 1 && task.alerts == 2);
}
'''


if __name__ == "__main__":
    unittest.main()
