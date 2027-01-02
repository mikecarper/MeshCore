"""Execute current common-prefs reads against genuine compact stock writers."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from test_replay_reset_integration import extract_braced

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "test/fixtures/common_prefs_rxgain"

HARNESS = r'''
#include <algorithm>
#include <helpers/AGCDefaults.h>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#define MESH_DEBUG_PRINTLN(...) ((void)0)
namespace mesh { void hilStartupTrace(const char*) {} }
template<typename T> T constrain(T n, int lo, int hi) {
  return std::max(T(lo), std::min(n, T(hi)));
}
struct NodePrefs { @FIELDS@ };
#if MESH_STM32_COMPACT_PREFS_CORE
#include <helpers/stm32/CommonPrefsCore.h>
#endif
struct File {
  std::vector<uint8_t> bytes;
  size_t cursor = 0, reads = 0;
  size_t size() const { return bytes.size(); }
  size_t available() const { return bytes.size() - cursor; }
  size_t read(uint8_t* out, size_t n) {
    ++reads;
    n = std::min(n, available());
    if (n) memcpy(out, bytes.data() + cursor, n);
    cursor += n;
    return n;
  }
  size_t write(const uint8_t* in, size_t n) {
    bytes.insert(bytes.end(), in, in + n);
    return n;
  }
  void close() {}
};
@CONSTANTS@
struct CommonCLI {
  NodePrefs prefs{};
  NodePrefs* _prefs = &prefs;
  bool _com_prefs_needs_upgrade = false;
  void load(File& file) {
    const char* filename = "/com_prefs";
    (void)filename;
    @CORE_READER@
    @GAIN_TAIL@
    @GAIN_CONSTRAINT@
  }
  File stock1141() { File file; @STOCK_1141@ return file; }
  File stock1140() { File file; @STOCK_1140@ return file; }
  File modern() { File file; @MODERN_WRITER@ return file; }
};
CommonCLI stock(uint8_t gain) {
  CommonCLI writer;
  writer.prefs.rx_boosted_gain = gain;
  writer.prefs.freq = 910.0f;
  writer.prefs.bw = 62.5f;
  writer.prefs.bridge_baud = 115200;
  strcpy(writer.prefs.node_name, "synthetic legacy fixture");
  return writer;
}
void checkLoaded(File image, uint8_t board_default, uint8_t expected) {
  CommonCLI reader;
  reader.prefs.rx_boosted_gain = board_default;
  reader.load(image);
  assert(reader.prefs.rx_boosted_gain == expected);
  assert(reader.prefs.freq == 910.0f && reader.prefs.bw == 62.5f);
  assert(reader.prefs.bridge_baud == 115200);
  assert(!strcmp(reader.prefs.node_name, "synthetic legacy fixture"));
}
int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string scenario = argv[1];
  if (scenario == "agc-upgrade") {
    for (uint8_t ticks : {0, 1, 4, 5, 149, 150, 175, 255}) {
      CommonCLI writer = stock(1);
      writer.prefs.agc_reset_interval = ticks;
      auto image = writer.modern();
      assert(image.bytes[111] == mesh::agcDefaults::Policy && image.bytes[120] == ticks);
      CommonCLI current;
      current.load(image);
      assert(current.prefs.agc_reset_interval == ticks);
      image.bytes[111] = 0;
      image.cursor = 0;
      CommonCLI old;
      old.load(image);
      assert(old.prefs.agc_reset_interval == (ticks == 0 || ticks == 4 ? 0 : ticks < 150 ? 150 : ticks));
    }
  } else if (scenario == "stock-on") {
    auto image = stock(1).stock1141();
    assert(image.size() == 290 && image.bytes[79] == 1);
    checkLoaded(image, 0, 1); // G2's newer default must not discard saved on.
    checkLoaded(image, 1, 1);
  } else if (scenario == "stock-off-padding") {
    auto off = stock(0).stock1141();
    auto padding = stock(1).stock1140();
    assert(off.size() == 290 && off.bytes[79] == 0);
    assert(padding.bytes == off.bytes); // No marker distinguishes old padding.
    checkLoaded(off, 0, 0);
    checkLoaded(off, 1, 1); // Ambiguous zero retains the existing board default.
    checkLoaded(padding, 0, 0);
    checkLoaded(padding, 1, 1);
  } else if (scenario == "malformed-truncated") {
    for (uint8_t invalid : {2, 0xff}) {
      auto image = stock(invalid).stock1141();
      for (uint8_t board_default : {0, 1})
        checkLoaded(image, board_default, board_default);
    }
    for (size_t length : {size_t(0), size_t(79), size_t(80), size_t(289)}) {
      auto image = stock(1).stock1141();
      image.bytes.resize(length);
      for (uint8_t board_default : {0, 1}) {
        CommonCLI reader;
        reader.prefs.rx_boosted_gain = board_default;
        reader.prefs.freq = 123.0f;
        reader.load(image);
        assert(reader._com_prefs_needs_upgrade && image.reads == 0);
        assert(reader.prefs.rx_boosted_gain == board_default);
        assert(reader.prefs.freq == 123.0f);
      }
    }
  } else if (scenario == "modern") {
    for (uint8_t saved : {0, 1}) {
      auto image = stock(saved).modern();
      assert(image.size() == 291 && image.bytes[79] == 0);
      assert(image.bytes[290] == saved);
      for (size_t length : {size_t(291), size_t(293), size_t(295), size_t(877)}) {
        image.bytes.resize(length, 0);
        image.bytes[79] = 1 - saved; // The appended field is authoritative.
        for (uint8_t board_default : {0, 1})
          checkLoaded(image, board_default, saved);
      }
    }
  } else if (scenario == "legacy-gaps") {
    for (size_t gap : {LEGACY_MQTT_GAP_3SLOT, LEGACY_MQTT_GAP_6SLOT}) {
      for (size_t tail : {size_t(1), LEGACY_OBS_TAIL_MAX}) {
        for (uint8_t saved : {0, 1}) {
          auto image = stock(1 - saved).stock1141();
          image.bytes.resize(290 + gap + tail, 0);
          image.bytes[290 + gap] = saved;
          for (uint8_t board_default : {0, 1})
            checkLoaded(image, board_default, saved);
        }
      }
    }
    // Unknown extended layouts must not be mistaken for compact stock gain.
    for (size_t extra : {LEGACY_MQTT_GAP_3SLOT + LEGACY_OBS_TAIL_MAX + 1,
                         LEGACY_MQTT_GAP_6SLOT,
                         LEGACY_MQTT_GAP_6SLOT + LEGACY_OBS_TAIL_MAX + 1}) {
      auto image = stock(1).stock1141();
      image.bytes.resize(290 + extra, 0);
      for (uint8_t board_default : {0, 1})
        checkLoaded(image, board_default, board_default);
    }
    // At the existing normal/gap boundary, byte290 still wins over byte79.
    auto normal = stock(1).stock1141();
    normal.bytes.resize(290 + LEGACY_MQTT_GAP_3SLOT, 0);
    checkLoaded(normal, 1, 0);
  } else if (scenario == "roundtrip") {
    auto original = stock(1).stock1141();
    const auto unchanged = original.bytes;
    CommonCLI reader;
    reader.prefs.rx_boosted_gain = 0;
    reader.load(original);
    auto rewritten = reader.modern();
    assert(original.bytes == unchanged); // Loading does not mutate the file.
    assert(rewritten.bytes[79] == 0 && rewritten.bytes[290] == 1);
    checkLoaded(rewritten, 0, 1);
  } else {
    assert(false);
  }
}
'''


def harness_source(source):
    """Extract actual prefix, branch selection, first tail field, and writer."""
    load = extract_braced(source, "void CommonCLI::loadPrefsInt(")
    core = load[load.index("    if (file.size() < 290)"):
                load.index('    mesh::hilStartupTrace("prefs_image_core_ready");')]
    core = core.replace("uint8_t pad[8]", "[[maybe_unused]] uint8_t pad[8]")
    gain_read = "file.read((uint8_t *)&_prefs->rx_boosted_gain, sizeof(_prefs->rx_boosted_gain));"
    tail_start = load.index("    size_t extra = file.available();")
    gap_read_end = load.index(gain_read, tail_start) + len(gain_read)
    gap = load[tail_start:gap_read_end]
    normal = extract_braced(load[gap_read_end:],
                            "if (file.available() >= (int)sizeof(_prefs->rx_boosted_gain))")
    tail = gap + "\n      }\n    } else {\n" + normal + "\n    }\n"
    tail = tail.replace("bool has_flood_retry_prefs = false;", "[[maybe_unused]] bool has_flood_retry_prefs = false;")
    constraint = re.search(r"^\s*_prefs->rx_boosted_gain = constrain[^\n]+", load, re.M).group()
    save = extract_braced(source, "void CommonCLI::savePrefs(FILESYSTEM*")
    writer_start = save.index("    uint8_t pad[8];")
    gain_write = "file.write((uint8_t *)&_prefs->rx_boosted_gain, sizeof(_prefs->rx_boosted_gain));"
    writer = save[writer_start:save.index(gain_write, writer_start) + len(gain_write)]
    names = set(re.findall(r"_prefs->(\w+)", core + tail + writer))
    header = (ROOT / "src/helpers/CommonCLI.h").read_text()
    declarations = re.findall(r"^\s*(?:float|double|char|u?int(?:8|16|32)_t)\s+[^;]+;",
                              header.split("class NodePrefs :", 1)[1].split("private:", 1)[0], re.M)
    fields = "\n".join(d for d in declarations if any(re.search(r"\b" + n + r"\b", d) for n in names))
    fields = re.sub(r"\s*=\s*[^,;]+", "", fields)
    constants = "\n".join(re.findall(r"^static const size_t LEGACY_(?:MQTT_GAP_\w+|OBS_TAIL_MAX)[^\n]+", source, re.M))
    provenance = json.loads((FIXTURES / "provenance.json").read_text())
    values = {"FIELDS": fields, "CORE_READER": core, "GAIN_TAIL": tail,
              "GAIN_CONSTRAINT": constraint, "MODERN_WRITER": writer, "CONSTANTS": constants}
    for version, marker in (("v1.14.1", "STOCK_1141"), ("v1.14.0", "STOCK_1140")):
        filename = version + "-writer.inc"
        data = (FIXTURES / filename).read_bytes()
        if hashlib.sha256(data).hexdigest() != provenance[filename]["excerpt_sha256"]:
            raise ValueError("historical source excerpt changed: " + filename)
        values[marker] = data.decode()
    result = HARNESS
    for marker, value in values.items():
        result = result.replace("@" + marker + "@", value)
    return result


class CommonPrefsLegacyRxGainTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="common-prefs-legacy-gain-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.work = Path(cls.temp.name)
        cls.source = (ROOT / "src/helpers/CommonCLI.cpp").read_text()
        cls.executable = cls.compile(harness_source(cls.source), "current")
        cls.compact = cls.compile(harness_source(cls.source), "compact",
                                  "-DMESH_STM32_COMPACT_PREFS_CORE=1")

    @classmethod
    def compile(cls, code, name, *defines):
        cpp = cls.work / (name + ".cpp")
        executable = cls.work / name
        cpp.write_text(code)
        flags = [] if os.name == "nt" else ["-fsanitize=address,undefined",
                "-fno-sanitize-recover=all", "-fno-pie", "-no-pie"]
        built = subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra",
                                "-Werror", *flags, *defines, "-I", str(ROOT / "src"),
                                str(cpp), "-o", str(executable)],
                               capture_output=True, text=True, timeout=60)
        if built.returncode:
            raise RuntimeError(built.stderr)
        return executable

    def scenario(self, name):
        for executable in (self.executable, self.compact):
            with self.subTest(reader=executable.name):
                result = subprocess.run([str(executable), name], capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_sx1262_old_intervals_and_new_overrides(self):
        for compact in (0, 1):
            with self.subTest(compact=compact):
                exe = self.compile(harness_source(self.source), f"sx1262-{compact}",
                                   "-DRADIO_CLASS=CustomSX1262",
                                   f"-DMESH_STM32_COMPACT_PREFS_CORE={compact}")
                subprocess.run([str(exe), "agc-upgrade"], check=True, timeout=10)

    def test_mqtt_autostart_matches_ordinary_image_and_rejects_bad_markers(self):
        code = harness_source(self.source).split("int main(", 1)[0] + r'''
#include <cstdio>
int main() {
  for (uint8_t enabled : {0, 1, 2}) {
    CommonCLI writer = stock(1);
    writer.prefs.webconfig_autostart = enabled;
    writer.prefs.gps_enabled = 1;
    File image = writer.modern();
    assert(image.bytes[154] == (enabled == 1 ? 0x57 : 0));
    assert(image.bytes[155] == (enabled == 1 ? 0x43 : 0));
    assert(image.bytes[156] == 1);
    std::fwrite(image.bytes.data(), 1, image.bytes.size(), stdout);
    for (int corrupt : {-1, 154, 155}) {
      File saved = image;
      if (corrupt >= 0) saved.bytes[corrupt] ^= 1;
      CommonCLI reader;
      reader.prefs.webconfig_autostart = 1;
      reader.load(saved);
      assert(reader.prefs.webconfig_autostart == (enabled == 1 && corrupt < 0));
      assert(reader.prefs.gps_enabled == 1);
    }
  }
}
'''
        images = []
        for compact in (0, 1):
            exe = self.compile(code, f"mqtt-{compact}", "-DWITH_MQTT_BRIDGE=1",
                               f"-DMESH_STM32_COMPACT_PREFS_CORE={compact}")
            images.append(subprocess.check_output([str(exe)], timeout=10))
        self.assertEqual(images[0], images[1])

    def test_genuine_stock_enabled_survives_new_disabled_default(self):
        self.scenario("stock-on")

    def test_stock_off_and_older_padding_keep_ambiguous_zero_default(self):
        self.scenario("stock-off-padding")

    def test_invalid_byte_and_truncated_core_preserve_defaults(self):
        self.scenario("malformed-truncated")

    def test_modern_explicit_gain_wins_including_off(self):
        self.scenario("modern")

    def test_known_gap_gain_and_unknown_layout_defaults_remain_authoritative(self):
        self.scenario("legacy-gaps")

    def test_next_normal_save_keeps_recovered_gain_without_moving_fields(self):
        self.scenario("roundtrip")

    def test_mini_retry_reads_match_every_truncated_length(self):
        header = (ROOT / "src/helpers/CommonCLI.h").read_text()
        fields = header[header.index("  uint8_t retry_preset ="):header.index("  uint8_t ota_channel =")]
        defines = "\n".join(re.findall(r"^\s*#define FLOOD_RETRY_\w+\s+\d+\s*$", header, re.M))
        code = harness_source(self.source).split("int main(", 1)[0]
        code = defines + "\n" + code.replace("struct NodePrefs {", "struct NodePrefs {\n" + fields)
        code += r'''
#include <helpers/stm32/CommonRetryPrefs.h>
void ordinary(File& file, NodePrefs* _prefs) {
  @DIRECT@
  @FLOOD@
}
int main() {
  for (unsigned n = 0; n <= 380; ++n) {
    File a;
    for (unsigned i = 0; i < n; ++i) a.bytes.push_back(uint8_t(i + 1));
    File b = a;
    NodePrefs expected{}, actual{};
    ordinary(a, &expected);
    using namespace mesh::stm32;
    readRetryFields(b, actual, DirectRetryFields, false);
    readRetryFields(b, actual, FloodRetryFields, true);
    assert(a.cursor == b.cursor && a.reads == b.reads);
    assert(!memcmp(&actual, &expected, sizeof(actual)));
  }
}
'''
        for label in ("Direct", "Flood"):
            standard = self.source.split("mesh::stm32::" + label + "RetryFields,", 1)[1]
            standard = standard.split("#else", 1)[1].split("#endif", 1)[0]
            code = code.replace("@" + label.upper() + "@", standard)
        executable = self.compile(code, "retry", "-DMESH_STM32_COMPACT_PREFS_CORE=1")
        subprocess.run([str(executable)], check=True, timeout=10)

    def test_mini_radio_fields_match_wire_bytes_and_truncated_reads(self):
        def ordinary(method):
            tail = self.source.split("mesh::stm32::" + method + "(", 1)[1]
            return tail.split("#else", 1)[1].split("#endif", 1)[0]

        reader, writer = ordinary("readRadioPrefs"), ordinary("writeRadioPrefs")
        tail = self.source.split("mesh::stm32::readRadioTail(", 1)[1].split("#else", 1)[1]
        tail = tail.split("\n#endif\n    }\n\n    // Sanitize", 1)[0]
        names = set(re.findall(r"_prefs->(\w+)", writer)) | {"rs232_bridge_enabled"}
        header = (ROOT / "src/helpers/CommonCLI.h").read_text().split("class NodePrefs :", 1)[1]
        fields = re.findall(r"^\s*((?:char|uint\d+_t)\s+(\w+)(?:\[\d+\])?)\s*[=;]", header, re.M)
        code = harness_source(self.source).split("int main(", 1)[0]
        existing = code.split("struct NodePrefs {", 1)[1].split("struct File", 1)[0]
        declarations = "\n".join(field + ";" for field, name in fields
                                 if name in names and not re.search(r"\b" + name + r"\b", existing))
        code = code.replace("struct NodePrefs {", "struct NodePrefs {\n" + declarations)
        code += r'''
#include <helpers/stm32/CommonRadioPrefs.h>
namespace mesh { struct RadioProfiles { static constexpr uint16_t MaxPreamble = 65528; }; }
void ordinaryTail(File& file, NodePrefs* _prefs, bool& _com_prefs_needs_upgrade) {
  @TAIL@
}
void ordinaryRead(File& file, NodePrefs* _prefs, bool has_rxps_tail) {
  const size_t rxps_tail_size = 11;
  @READ@
}
void ordinaryWrite(File& file, NodePrefs* _prefs) {
  @WRITE@
}
int main() {
  NodePrefs prefs;
  auto* data = reinterpret_cast<uint8_t*>(&prefs);
  for (size_t i = 0; i < sizeof(prefs); ++i) data[i] = uint8_t(i + 1);
  File standard, compact;
  ordinaryWrite(standard, &prefs);
  mesh::stm32::writeRadioPrefs(compact, prefs);
  assert(standard.bytes.size() == 61 && standard.bytes == compact.bytes);
  standard.bytes.insert(standard.bytes.end(), {0xA1, 1, 0xB1});
  for (size_t n = 0; n <= standard.bytes.size(); ++n) {
    for (bool present : {false, true}) {
      File a = standard;
      a.bytes.resize(n);
      File b = a;
      NodePrefs expected, actual;
      std::fill_n(reinterpret_cast<uint8_t*>(&expected), sizeof(expected), 0xA5);
      std::fill_n(reinterpret_cast<uint8_t*>(&actual), sizeof(actual), 0xA5);
      ordinaryRead(a, &expected, present);
      mesh::stm32::readRadioPrefs(b, actual, present && b.available() >= 11);
      assert(a.cursor == b.cursor && a.reads == b.reads);
      assert(!memcmp(&expected, &actual, sizeof(actual)));
      bool upgrade = false, compactUpgrade = false;
      ordinaryTail(a, &expected, upgrade);
      mesh::stm32::readRadioTail(b, actual, mesh::RadioProfiles::MaxPreamble, compactUpgrade);
      assert(a.cursor == b.cursor && a.reads == b.reads && upgrade == compactUpgrade);
      assert(!memcmp(&expected, &actual, sizeof(actual)));
    }
  }
  for (uint16_t preamble : {0, 1, 7, 8, 32, 65528, 65529, 65535}) {
    prefs.primary_radio_preamble = preamble;
    File file;
    mesh::stm32::writeRadioPrefs(file, prefs);
    NodePrefs actual{};
    actual.primary_radio_preamble = 16;
    mesh::stm32::readRadioPrefs(file, actual, true);
    bool upgrade = false;
    mesh::stm32::readRadioTail(file, actual, mesh::RadioProfiles::MaxPreamble, upgrade);
    const bool valid = !preamble || (preamble >= 8 && preamble <= 65528);
    assert(actual.primary_radio_preamble == (valid ? preamble : 16));
    assert(!upgrade && actual.gps_sync_interval_hours == prefs.gps_sync_interval_hours);
  }
}
'''.replace("@READ@", reader).replace("@WRITE@", writer).replace("@TAIL@", tail)
        executable = self.compile(code, "radio")
        subprocess.run([str(executable)], check=True, timeout=10)

    def test_float_prefs_recover_before_clamping(self):
        begin = self.source.index("    auto restoreFloat =")
        end = self.source.index("    if (!isfinite(_prefs->node_lat)", begin)
        block = self.source[begin:end]
        code = r'''
#include <cassert>
#include <math.h>
#define constrain(v, low, high) ((v) < (low) ? (low) : ((v) > (high) ? (high) : (v)))
struct Fields {
  float airtime_factor, rx_delay_base, tx_delay_factor, direct_tx_delay_factor, freq, adc_multiplier, bw;
};
float defaultLoRaBandwidth() { return 62.5f; }
void restore(Fields* _prefs) {
@RESTORE@
}
int main() {
  const float values[] = {NAN, INFINITY, -INFINITY, -1, 0, 0.25f, 2, 10, 20, 99, 150, 910.525f, 2500, 3000};
  for (float value : values) {
    Fields f{value, value, value, value, value, value, value};
    restore(&f);
    assert(f.bw == (isfinite(value) ? value : 62.5f));
    assert(f.airtime_factor == (isfinite(value) ? constrain(value, 0, 99) : 1));
    assert(f.tx_delay_factor == (isfinite(value) ? constrain(value, 0, 2) : 0.5f));
    assert(f.direct_tx_delay_factor == (isfinite(value) ? constrain(value, 0, 2) : 0.3f));
    assert(f.adc_multiplier == (isfinite(value) ? constrain(value, 0, 10) : 0));
#ifdef LORA_FREQ
    assert(f.freq == (isfinite(value) ? constrain(value, 150, 2500) : 910.525f));
    assert(f.rx_delay_base == (isfinite(value) ? constrain(value, 0, 20) : 2));
#else
    assert(f.freq == (isfinite(value) ? constrain(value, 150, 2500) : 915));
    assert(f.rx_delay_base == (isfinite(value) ? constrain(value, 0, 20) : 0));
#endif
  }
}
'''.replace("@RESTORE@", block)
        for name, flags in (("defaults", []), ("mini", ["-DSTM32_PLATFORM", "-DMESH_STM32_COMPACT_PREFS_CORE=1",
                                                        "-DLORA_FREQ=910.525", "-DDEFAULT_RX_DELAY_BASE=2.0f"])):
            executable = self.compile(code, name, *flags)
            subprocess.run([str(executable)], check=True, timeout=10)

    def test_reverting_compact_recovery_breaks_genuine_stock_on(self):
        branch = extract_braced(self.source,
                               "if (file.size() == 290 && legacy_rx_boosted_gain == 1)")
        reverted = self.source.replace(branch, "(void)legacy_rx_boosted_gain;", 1)
        executable = self.compile(harness_source(reverted), "reverted")
        result = subprocess.run([str(executable), "stock-on"], capture_output=True, text=True, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("reader.prefs.rx_boosted_gain == expected", result.stderr)


if __name__ == "__main__":
    unittest.main()
