import shutil
import subprocess
import tempfile
from pathlib import Path

import pytest


ROOT = Path(__file__).resolve().parents[1]


def test_read_only_queries_and_optional_password_record():
    compiler = shutil.which("g++") or shutil.which("clang++")
    if compiler is None:
        pytest.skip("host C++ compiler required")
    source = r'''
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
    with tempfile.TemporaryDirectory(prefix="mesh-read-only-telemetry-") as temporary:
        cpp = Path(temporary) / "test.cpp"
        binary = cpp.with_suffix("")
        cpp.write_text(source)
        built = subprocess.run(
            [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I",
             str(ROOT / "src"), str(cpp), "-o", str(binary)],
            capture_output=True, text=True, timeout=30,
        )
        assert built.returncode == 0, built.stdout + built.stderr
        ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
        assert ran.returncode == 0, ran.stdout + ran.stderr
