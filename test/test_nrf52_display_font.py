"""Exercise an actual post-link display font edit with the host renderer."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = """
#include <helpers/ui/GxEPDDisplay.h>
#include <cassert>
class Screen : public GxEPDDisplay {
 public:
  void run(bool active) {
    assert(hasDisplayFont() == active);
    if (!active) return;
    char text[8];
    translateUTF8ToBlocks(text, "AΩЇáБ", sizeof(text));
    assert(!strcmp(text, "AΩЇá"));
    fontCursor(1, 3);
    fontScale(2);
    assert(fontText("AΩЇ", false) == 2 * (4 + 5 + 6));
    assert(fontText("😀", false) == 8);
    assert(fontText("\\xE1", false) == 8);
    assert(printDisplayFont("AΩ"));
    assert(printDisplayFont("Ї"));
    assert(!gfx().clipped);
    for (int x : {1, 9, 19}) assert(!gfx().pixels[3*width()+x]);
    assert(std::count(gfx().pixels.begin(), gfx().pixels.end(), 0) == 12);
  }
};
int main(int argc, char**) { Screen().run(argc > 1); }
"""


class DisplayFontTest(unittest.TestCase):
    @unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("g++"), "Linux host GCC")
    def test_post_link_font(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            (path / "Arduino.h").write_text("#include <stdint.h>\nuint32_t millis();\n")
            (path / "test.cpp").write_text(SOURCE)
            exe = path / "test"
            # Link below the same flash ceiling as an nRF52840. Put test
            # glyphs in their own section so the linker fixes their address.
            data = b"".join(struct.pack("<HB8s", cp, advance, b"\x80") for cp, advance in
                            [(i, 4) for i in range(32, 127)] + [(937, 5), (1031, 6)])
            (path / "table.cpp").write_text(
                'extern const unsigned char table[] __attribute__((section(".font"))) = {'
                + ",".join(map(str, data)) + "};")
            subprocess.run(["g++", "-std=c++17", "-Os", "-no-pie", "-ffunction-sections",
                            "-Wl,--gc-sections,-Ttext-segment=0x20000,--section-start=.font=0x90000,-u,table",
                            "-DNRF52_PLATFORM", "-DDISPLAY_CLASS=SSD1306Display", "-I" + tmp,
                            "-Itest/fixtures/pocket_reader", "-Isrc", "src/helpers/ui/DisplayDriver.cpp",
                            str(path / "table.cpp"), str(path / "test.cpp"), "-o", str(exe)],
                           check=True, cwd=ROOT)
            subprocess.run([exe], check=True)
            image = bytearray(exe.read_bytes())
            magic = b"MCDISPLAYFONT01\0"
            self.assertEqual(image.count(magic), 1)
            at = image.index(magic)
            # Derive the actual linked descriptor address independent of page size.
            symbols = subprocess.check_output(["nm", "-C", exe], text=True)
            address = int(next(line.split()[0] for line in symbols.splitlines()
                               if line.endswith("(anonymous namespace)::descriptor")), 16)
            for count in (97, 0, 4097):
                struct.pack_into("<II", image, at + 16, 0x90000 - address, count)
                exe.write_bytes(image)
                subprocess.run([exe] + (["active"] if count == 97 else []), check=True)


if __name__ == "__main__":
    unittest.main()
