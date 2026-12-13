"""Exercise bounded, random-access Reader blocks with the firmware inflater."""

from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib


ROOT = Path(__file__).resolve().parents[1]

TEST = r'''
#include "examples/companion_radio/BookPack.h"
#include <helpers/ota/tinf/tinf.h>
#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>

using namespace mesh::books;
int main(int argc, char** argv) {
  assert(argc == 3);
  std::ifstream in(argv[1], std::ios::binary);
  std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(in), {}};
  auto read = [&](size_t offset, uint8_t* out, size_t count) {
    if (offset > bytes.size() || count > bytes.size() - offset) return false;
    memcpy(out, bytes.data() + offset, count);
    return true;
  };
  Book book;
  Chapter chapter;
  Passage passage;
  assert(header(read, bytes.size(), book));
  assert(!sectionTitlesStart(read, book));
  assert(!strcmp(book.title, "Notes") && book.chapters == 1 && book.passages == 2);
  assert(!header(read, bytes.size() - 1, book));
  assert(chapterAt(read, book, 0, chapter));
  assert(!chapterAt(read, book, 1, chapter));
  assert(!strcmp(chapter.title, "Maps") && chapter.count == 2 && chapter.first == 0);
  assert(passageAt(read, book, 1, passage));
  unsigned plain = passage.plain;
  char text[kPlain];
  assert(tinf_uncompress_exact(text, &plain, bytes.data() + passage.offset, passage.packed) == TINF_OK);
  assert(plain == passage.plain && !strcmp(text + passage.start, "Second."));
  assert(!passageAt(read, book, 2, passage));
  const uint8_t check[] = "123456789";
  assert(~crcStep(UINT32_MAX, check, 9) == 0xcbf43926U);
  bytes[110] = 0xff;  // Invalid payload pointer in passage 2.
  assert(!passageAt(read, book, 1, passage));
  bytes[12] = '\n';
  assert(!header(read, bytes.size(), book));

  std::ifstream titled(argv[2], std::ios::binary);
  bytes.assign(std::istreambuf_iterator<char>(titled), {});
  assert(header(read, bytes.size(), book));
  book.section_titles = sectionTitlesStart(read, book);
  assert(book.section_titles == 124);
  char title[kSectionTitle];
  assert(sectionTitleAt(read, book, 0, title) && !strcmp(title, "First heading"));
  assert(!sectionTitleAt(read, book, 1, title));
  assert(!sectionTitleAt(read, book, 2, title));
  assert(passageAt(read, book, 1, passage) && passage.offset == 188);
  bytes[book.section_titles] = '\n';
  assert(!sectionTitleAt(read, book, 0, title));
  bytes[120] = 'X';
  assert(!sectionTitlesStart(read, book));
  assert(passageAt(read, book, 1, passage));
}
'''

CATALOG_FIXTURE = r'''
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using String = std::string;
using Bytes = std::vector<uint8_t>;

struct File {
    Bytes* data = nullptr;
    const std::map<String, Bytes>* directory = nullptr;
    std::map<String, Bytes>::const_iterator next;
    size_t offset = 0;
    explicit operator bool() const { return data || directory; }
    bool isDirectory() const { return directory != nullptr; }
    void close() { data = nullptr; directory = nullptr; }
    size_t size() const { return data->size(); }
    bool seek(size_t position) { offset = position; return offset <= size(); }
    int read(uint8_t* out, size_t count) {
        if (offset + count > size()) return 0;
        memcpy(out, data->data() + offset, count);
        return count;
    }
    size_t write(const uint8_t* bytes, size_t count) {
        data->insert(data->end(), bytes, bytes + count);
        return count;
    }
    String getNextFileName() {
        return next == directory->end() ? String() : (next++)->first;
    }
};
struct FILESYSTEM {
    std::map<String, Bytes> files;
    unsigned dirScans = 0, opens = 0, existsCalls = 0;
    bool exists(const char* path) { ++existsCalls; return files.count(path); }
    File open(const char* path, const char* mode = "r", bool = false) {
        if (!strcmp(path, "/")) {
            ++dirScans;
            File root;
            root.directory = &files;
            root.next = files.begin();
            return root;
        }
        ++opens;
        if (*mode == 'w') files[path].clear();
        auto i = files.find(path);
        File file;
        if (i != files.end()) file.data = &i->second;
        return file;
    }
    bool remove(const char* path) { return files.erase(path); }
    bool rename(const char* from, const char* to) {
        auto file = files.extract(from);
        if (!file) return false;
        file.key() = to;
        return files.insert(std::move(file)).inserted;
    }
};
struct DataStore {
    FILESYSTEM* fs = nullptr;
    FILESYSTEM* readerFS() const { return fs; }
    File openDirectory(FILESYSTEM* storage, const char* path) { return storage->open(path); }
    uint32_t readerFreeBytes(FILESYSTEM*) const { return 4096; }
};
inline unsigned tick = 0;
inline unsigned millis() { return tick; }
'''

CATALOG_TEST = r'''
#include "BookLibrary.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>

int main(int argc, char** argv) {
    assert(argc == 2);
    std::ifstream in(argv[1], std::ios::binary);
    const Bytes pack{std::istreambuf_iterator<char>(in), {}};
    FILESYSTEM fs;
    DataStore store{&fs};
    mesh::books::Library library;
    char reply[160];
    auto command = [&](const String& input) {
        assert(library.command(store, input.c_str(), reply, sizeof(reply)));
        return String(reply);
    };

    assert(library.bookSlots(store) == 0 && fs.dirScans == 0);
    assert(command("rdb info") == "RDB INFO 1 4096 0");
    assert(fs.dirScans == 1 && fs.opens == 0 && fs.existsCalls == 1);
    fs.files["/rdb-02"] = pack;
    fs.files["/rdb-05"] = {0x42};
    fs.files["/rdb-07/file"] = pack;
    fs.files["/rdb-31"] = pack;
    fs.files["/nested/rdb-04"] = pack;
    fs.files["/rdb-32"] = pack;
    fs.files["/rdb-stage"] = pack;
    library.invalidateCatalog();
    assert(library.bookSlots(store) == 0);
    library.poll(store);
    assert(fs.dirScans == 2 && fs.opens == 1);
    assert(library.bookSlots(store) == (1u << 2));
    assert(command("rdb info") == "RDB INFO 1 4096 2147483812");
    assert(fs.dirScans == 2 && fs.opens == 1 && fs.existsCalls == 2);
    library.poll(store);
    assert(library.bookSlots(store) == (1u << 2));
    library.poll(store);
    assert(library.bookSlots(store) == (1u << 2));
    library.poll(store);
    assert(library.bookSlots(store) == ((1u << 2) | (1u << 31)));
    assert(fs.opens == 4);
    const uint32_t version = library.catalogVersion();
    assert(command("rdb remove-bad 5") == "RDB OK");
    assert(command("rdb remove 2 " + std::to_string(pack.size()) + " Notes") == "RDB OK");
    assert(library.bookSlots(store) == (1u << 31));

    assert(command("rdb begin " + std::to_string(pack.size())) == "RDB OK");
    for (size_t offset = 0; offset < pack.size(); offset += 76) {
        String chunk = "rdb data " + std::to_string(offset) + " ";
        const size_t end = std::min(offset + 76, pack.size());
        for (size_t i = offset; i < end; ++i) {
            char hex[3];
            snprintf(hex, sizeof(hex), "%02x", unsigned(pack[i]));
            chunk += hex;
        }
        assert(command(chunk) == "RDB AT " + std::to_string(end));
    }
    const String crc = std::to_string(~mesh::books::crcStep(UINT32_MAX, pack.data(), pack.size()));
    assert(command("rdb commit " + crc) == "RDB ADDED 0 " + crc);
    assert(library.bookSlots(store) == ((1u << 31) | 1u));
    assert(library.catalogVersion() != version);
    assert(fs.dirScans == 2);
    store.fs = nullptr;
    assert(library.bookSlots(store) == 0);
}
'''


SD_FIXTURE = r'''
#pragma once
#include "helpers/IdentityStore.h"
#define CARD_NONE 0
namespace fs {
using File = ::File;
struct SDFS : FILESYSTEM {
    bool present = false;
    uint64_t capacity = 8u << 20;
    int cardType() const { return present; }
    uint64_t totalBytes() const { return capacity; }
    uint64_t usedBytes() const {
        auto tmp = files.find("/MCBOOKS/ADD.TMP");
        return tmp == files.end() ? 0 : tmp->second.size();
    }
    bool mkdir(const char* path) { files[path] = {}; return true; }
};
}
inline fs::SDFS SD;
'''

EXTERNAL_TEST = r'''
#include "SD.h"
#include "BookLibrary.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>

int main(int argc, char** argv) {
    assert(argc == 2);
    using namespace mesh::books;
    std::ifstream in(argv[1], std::ios::binary);
    const Bytes pack{std::istreambuf_iterator<char>(in), {}};
    FILESYSTEM fs;
    DataStore store{&fs};
    Library library;
    char reply[160];
    auto command = [&](const String& input) {
        assert(library.command(store, input.c_str(), reply, sizeof(reply)));
        return String(reply);
    };
    const String size = std::to_string(pack.size());
    const String begin = "rdb begin " + size;
    const String crc = std::to_string(~crcStep(UINT32_MAX, pack.data(), pack.size()));
    auto send = [&]() {
        assert(command(begin) == "RDB OK" && library.uploadActive());
        for (size_t i = 0; i < pack.size();) {
            String chunk = "rdb data " + std::to_string(i) + " ";
            const auto end = std::min(i + 76, pack.size());
            for (; i < end; ++i) {
                char hex[3];
                snprintf(hex, sizeof(hex), "%02x", unsigned(pack[i]));
                chunk += hex;
            }
            assert(command(chunk) == "RDB AT " + std::to_string(i));
        }
    };
    // An absent card leaves internal uploads working. Inserting a card
    // must neither hide that book nor write to the card during inventory.
    send();
    assert(command("rdb commit " + crc) == "RDB ADDED 0 " + crc);
    assert(fs.files.at("/rdb-00") == pack && SD.files.empty());
    SD.present = true;
    SD.files["/archive.mota"] = {7};
    assert(command("rdb info") == "RDB INFO 1 8323072 1");
    assert(SD.files.size() == 1);
    SD.mkdir("/MCBOOKS");
    SD.files["/MCBOOKS/ADD.TMP"] = pack;
    SD.capacity = 65536 + pack.size();
    assert(command("rdb info") == "RDB INFO 1 " + size + " 1");
    assert(SD.files.at("/MCBOOKS/ADD.TMP") == pack);
    send();
    assert(command("rdb info") == "RDB INFO 1 0 1");
    assert(command("rdb abort") == "RDB OK");
    assert(!SD.exists("/MCBOOKS/ADD.TMP"));
    SD.capacity = 1;
    assert(command(begin).find("RDB ERR") == 0 && !library.uploadActive());
    SD.capacity = 1ull << 36;
    assert(command("rdb info") == "RDB INFO 1 4294967295 1");
    send();
    assert(command("rdb commit 0").find("RDB ERR") == 0);
    assert(!SD.exists("/MCBOOKS/ADD.TMP") && !SD.exists("/MCBOOKS/B01.MRB"));
    send();
    tick += 20001;
    library.poll(store);
    assert(!library.uploadActive() && !SD.exists("/MCBOOKS/ADD.TMP"));
    send();
    assert(command("rdb commit " + crc) == "RDB ADDED 1 " + crc);
    assert(!library.uploadActive() && SD.files.at("/MCBOOKS/B01.MRB") == pack);
    assert(!fs.exists("/rdb-01") && library.bookSlots(store) == 3);
    // Reindex, preserving internal slot priority even with a conflicting card.
    SD.files["/MCBOOKS/B00.MRB"] = {1};
    library.invalidateCatalog();
    library.poll(store);
    library.poll(store);
    assert(library.bookSlots(store) == 3);
    Book book;
    Chapter chapter;
    char title[kSectionTitle], passage[kPlain+1];
    assert(library.book(store, 1, book, true) && !strcmp(book.title, "Notes"));
    assert(library.chapter(store, 1, 0, chapter) && !strcmp(chapter.title, "Maps"));
    assert(library.sectionTitle(store, 1, book, 0, title) && !strcmp(title, "First heading"));
    assert(library.passage(store, 1, 1, passage) && !strcmp(passage, "Second."));
    assert(command("rdb remove 1 " + size + " Notes") == "RDB OK");
    assert(!SD.exists("/MCBOOKS/B01.MRB") && SD.files.at("/archive.mota") == Bytes{7});
    assert(fs.files.at("/rdb-00") == pack && SD.files.at("/MCBOOKS/B00.MRB") == Bytes{1});
}
'''


class BookPackTest(unittest.TestCase):
    @staticmethod
    def write_pack(path, with_titles=False):
        plain = b"First.\0Second.\0"
        payload = zlib.compress(plain, wbits=-15)
        titles = struct.pack("<4s32s32s", b"RDBT", b"First heading", b"") if with_titles else b""
        start = 120 + len(titles)
        path.write_bytes(
            struct.pack("<4sIHH48sI", b"MRB1", start + len(payload), 1, 2, b"Notes", 0)
            + struct.pack("<HH32s", 0, 2, b"Maps")
            + struct.pack("<IHHH", start, len(payload), len(plain), 0)
            + struct.pack("<IHHH", start, len(payload), len(plain), 7)
            + titles + payload
        )

    def test_index_and_bounded_inflate(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            pack = directory / "notes.mrb"
            with_titles = directory / "titled.mrb"
            self.write_pack(pack)
            self.write_pack(with_titles, with_titles=True)
            cpp = directory / "check.cpp"
            cpp.write_text(TEST)
            core = directory / "core.o"
            check = directory / "check"
            subprocess.run([
                "cc", "-DCOMPANION_FEATURE_BOOKS=1", "-c",
                ROOT / "src/helpers/ota/OtaTinf.c", "-o", core,
            ], check=True)
            subprocess.run([
                "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", ROOT,
                "-I", ROOT / "src", cpp, core, "-o", check,
            ], check=True)
            subprocess.run([check, pack, with_titles], check=True)

    def test_reader_catalog_avoids_missing_slot_lookups_and_tracks_uploads(self):
        self.run_catalog(False)

    def test_external_reader_and_legacy_books(self):
        self.run_catalog(True)

    def run_catalog(self, external):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            helpers = directory / "helpers"
            helpers.mkdir()
            (helpers / "IdentityStore.h").write_text(CATALOG_FIXTURE)
            firmware = ROOT / "examples/companion_radio"
            source = directory / "BookLibrary.cpp"
            source.write_text((firmware / source.name).read_text().replace('#include "DataStore.h"\n', ""))
            cpp = directory / "catalog.cpp"
            cpp.write_text(EXTERNAL_TEST if external else CATALOG_TEST)
            extra = []
            if external:
                (directory / "Arduino.h").write_text('#include "helpers/IdentityStore.h"')
                (directory / "SD.h").write_text(SD_FIXTURE)
                extra = ["-DCARDPUTER_ADV_UI=1", firmware / "ExternalBooks.cpp"]
            pack = directory / "notes.mrb"
            self.write_pack(pack, with_titles=external)
            core = directory / "core.o"
            check = directory / "check"
            subprocess.run([
                "cc", "-DCOMPANION_FEATURE_BOOKS=1", "-c",
                ROOT / "src/helpers/ota/OtaTinf.c", "-o", core,
            ], check=True)
            subprocess.run([
                "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-DCOMPANION_FEATURE_BOOKS=1",
                "-DESP32_PLATFORM=1", "-I", directory, "-I", firmware, "-I", ROOT / "src",
                cpp, source, *extra, core, "-o", check,
            ], check=True)
            subprocess.run([check, pack], check=True)
