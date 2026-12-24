#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#if MOTA_PREAPP_PAGES == 11
#include "../../../src/helpers/ota/OtaPreApp.h"
#endif

// Exercise the production nRF52 store, including its fixed-address flash and
// reset-retained SRAM bridge, with process-local mappings at the target
// addresses. Compile-time test overrides model the application linker bounds
// without relying on platform-specific absolute linker symbols.

#define CHECK(condition) do { if (!(condition)) { \
  std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
  std::exit(1); \
} } while (0)

static bool g_fail_next_flash_write = false;
static uint32_t g_flash_writes = 0;

static int write_mapped_flash(uint32_t address, const void* data, uint32_t length) {
  ++g_flash_writes;
  if (g_fail_next_flash_write) {
    g_fail_next_flash_write = false;
    return -1;
  }
  std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(address)), data,
              length);
  return static_cast<int>(length);
}

extern "C" int flash_nrf5x_write(uint32_t address, const void* data,
                                  uint32_t length) {
  // No ordinary store write may touch the MBR, reserved pages or live app.
  CHECK(address >= 0xA6000u && uint64_t(address) + length <= 0xF4000u);
  return write_mapped_flash(address, data, length);
}

#if MOTA_PREAPP_PAGES == 11
extern "C" int mesh_flash_nrf5x_write_preapp(uint32_t address, const void* data,
                                              uint32_t length) {
  CHECK(address >= 0x1B000u && uint64_t(address) + length <= 0x26000u);
  CHECK(mota_preapp_span(address, length));
  return write_mapped_flash(address, data, length);
}
#endif

extern "C" void flash_nrf5x_flush(void) {}

#include "../../../src/helpers/ota/OtaStoreFlashNrf52.cpp"

namespace mesh {
namespace ota {

bool ota_self_firmware(SelfFwInfo& out) {
  out = SelfFwInfo();
  out.valid = true;
  out.image_len = 0x00080000u;
  return true;
}

}  // namespace ota
}  // namespace mesh

#if MOTA_PREAPP_PAGES == 11
// Leave the host's protected low addresses alone. The two SD header words
// are relocated into a page below the actual pre-application mapping.
static constexpr uintptr_t FLASH_MAP_START = MOTA_TEST_SD_INFO;
#else
static constexpr uintptr_t FLASH_MAP_START = 0x00020000u;
#endif
static constexpr size_t FLASH_MAP_SIZE = 0x00100000u - FLASH_MAP_START;
static constexpr uintptr_t RAM_MAP_START = 0x20000000u;
static constexpr size_t RAM_MAP_SIZE = 0x00040000u;

static void map_target_region(uintptr_t address, size_t length) {
#if defined(_WIN32)
  void* const mapped = VirtualAlloc(reinterpret_cast<void*>(address), length,
                                    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
  void* const mapped = mmap(reinterpret_cast<void*>(address), length,
                            PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (mapped == MAP_FAILED) {
    std::perror("mmap");
    std::exit(1);
  }
#endif
  CHECK(mapped == reinterpret_cast<void*>(address));
}

static void install_bootloader_capabilities() {
  using namespace mesh::ota;
  auto* const bootloader = reinterpret_cast<uint8_t*>(
      static_cast<uintptr_t>(MOTA_NRF52_BL_START));
  std::memset(bootloader, 0xFF,
              MOTA_NRF52_BL_END - MOTA_NRF52_BL_START);

  std::memcpy(bootloader, OTA_BL_MAGIC, sizeof(OTA_BL_MAGIC));
  std::memset(bootloader + 8, 0, 8);
  bootloader[8] = 3;
  bootloader[10] = 1u << 2;
  bootloader[12] = OTA_BL_STORAGE_STAGE_CEILING;

  uint8_t* const ram_cap = bootloader + 32;
  std::memcpy(ram_cap, MOTA_RAM_CAP_MAGIC, sizeof(MOTA_RAM_CAP_MAGIC));
  mota_hybrid_wr16(ram_cap + 8, MOTA_RAM_CAP_ABI);
  mota_hybrid_wr16(ram_cap + 10, MOTA_HYBRID_AUTH_LEN);
  mota_hybrid_wr32(ram_cap + 12, MOTA_NRF52_HYBRID_RAM_SIZE);
}

static std::vector<uint8_t> patterned_container(uint32_t total) {
  using namespace mesh::ota;
  std::vector<uint8_t> bytes(total);
  for (uint32_t i = 0; i < total; ++i)
    bytes[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
  std::memcpy(bytes.data(), MOTA_MAGIC, sizeof(MOTA_MAGIC));
  bytes[4] = static_cast<uint8_t>(total);
  bytes[5] = static_cast<uint8_t>(total >> 8);
  bytes[6] = static_cast<uint8_t>(total >> 16);
  bytes[7] = static_cast<uint8_t>(total >> 24);
  // Use real, parseable metadata so raw-flash candidate selection exercises
  // the production parser instead of treating arbitrary page bytes as a header.
  std::memset(bytes.data() + 8, 0, MOTA_MFL);
  bytes[8] = MOTA_APP_FORMAT_VER;
  bytes[8 + 2] = HASH_ALGO_SHA256;
  wr_u32le(bytes.data() + 8 + 3, 0x12345678u);
  wr_u32le(bytes.data() + 8 + 11, 0x80000u);
  const uint32_t blocks = (total - 210u + 1027u) / 1028u;
  const uint32_t payload_size = total - 210u - blocks * 4u;
  CHECK((payload_size + 1023u) / 1024u == blocks);
  wr_u32le(bytes.data() + 8 + 15, payload_size);
  bytes[8 + 19] = 10;
  wr_u32le(bytes.data() + 8 + 20, total); // distinct synthetic MID for each test capture
  bytes[8 + 56] = CODEC_DETOOLS_SEQUENTIAL;
  return bytes;
}

static void reset_target_memory() {
  std::memset(reinterpret_cast<void*>(FLASH_MAP_START), 0xFF, FLASH_MAP_SIZE);
  std::memset(reinterpret_cast<void*>(RAM_MAP_START), 0, RAM_MAP_SIZE);
  install_bootloader_capabilities();
  g_fail_next_flash_write = false;
  g_flash_writes = 0;
}

static void full_hybrid_lifecycle_crosses_the_backing_boundary() {
  using namespace mesh::ota;
  reset_target_memory();
  const uint32_t total = MOTA_NRF52_HYBRID_RAM_SIZE +
                         MOTA_NRF52_FLASH_PAGE + 123u;
  const uint32_t payload_offset = 205u;
  const uint32_t payload_size = total - payload_offset - 5u;
  const auto bytes = patterned_container(total);
  uint8_t hash[32];
  for (uint8_t i = 0; i < sizeof(hash); ++i) hash[i] = i;

  OtaStoreFlashNrf52 store;
  CHECK(store.plan_layout(false, 0x81000u, payload_offset, payload_size, false));
  CHECK(store.begin(total));
  CHECK(store.is_hybrid());
  CHECK(store.write_start() == 0x000EB000u);
  CHECK(store.flash_len() == 2u * MOTA_NRF52_FLASH_PAGE);
  CHECK(store.ram_len() == total - store.flash_len());

  CHECK(store.write(0, bytes.data(), total));
  std::vector<uint8_t> readback(total);
  CHECK(store.read(0, readback.data(), total));
  CHECK(readback == bytes);
  CHECK(store.finalize());
  CHECK(store.data() == nullptr);
  CHECK(store.read(0, readback.data(), total));
  CHECK(readback == bytes);

  auto* const auth = reinterpret_cast<uint8_t*>(MOTA_HYBRID_AUTH_ADDR);
  for (uint32_t i = 0; i < MOTA_HYBRID_AUTH_LEN; ++i) CHECK(auth[i] == 0);
  CHECK(store.approve_for_application(hash));
  CHECK(std::memcmp(reinterpret_cast<void*>(store.write_start() + 8u +
                         MOTA_OFF_APPROVAL), APPROVAL_YES,
                    sizeof(APPROVAL_YES)) == 0);
  for (uint32_t i = 0; i < MOTA_HYBRID_AUTH_LEN; ++i) CHECK(auth[i] == 0);
  CHECK(store.publish_hybrid_handoff());
  CHECK(mota_hybrid_auth_valid(auth));
  CHECK(mota_hybrid_rd32(auth + 16u) == total);
  CHECK(mota_hybrid_rd32(auth + 20u) == store.write_start());
  CHECK(mota_hybrid_rd32(auth + 24u) == store.flash_len());
  CHECK(mota_hybrid_rd32(auth + 28u) == store.ram_len());
  CHECK(std::memcmp(auth + 32u, hash, sizeof(hash)) == 0);
}

static void split_trailer_is_committed_to_flash_and_ram() {
  using namespace mesh::ota;
  reset_target_memory();
  const uint32_t total = MOTA_NRF52_FLASH_PAGE + 1u;
  const uint32_t payload_offset = 205u;
  const auto bytes = patterned_container(total);
  uint8_t hash[32] = {0xA5};

  OtaStoreFlashNrf52 store;
  CHECK(store.plan_layout(false, 0x80000u, payload_offset,
                          total - payload_offset - 5u, false));
  CHECK(store.begin(total));
  CHECK(store.flash_len() == MOTA_NRF52_FLASH_PAGE);
  CHECK(store.ram_len() == 1u);
  CHECK(store.write(0, bytes.data(), total));
  CHECK(store.finalize());

  const uint32_t trailer = total - 5u;
  CHECK(std::memcmp(reinterpret_cast<void*>(store.write_start() + trailer),
                    bytes.data() + trailer, 4u) == 0);
  CHECK(*reinterpret_cast<uint8_t*>(MOTA_NRF52_HYBRID_RAM_START) ==
        bytes.back());
  CHECK(store.approve_for_application(hash));
  CHECK(store.publish_hybrid_handoff());
}

static void failed_persistence_never_publishes_a_handoff() {
  using namespace mesh::ota;
  reset_target_memory();
  const uint32_t total = MOTA_NRF52_FLASH_PAGE + 1u;
  const uint32_t payload_offset = 205u;
  const auto bytes = patterned_container(total);
  uint8_t hash[32] = {0x33};

  OtaStoreFlashNrf52 store;
  CHECK(store.plan_layout(false, 0x80000u, payload_offset,
                          total - payload_offset - 5u, false));
  CHECK(store.begin(total));
  CHECK(store.write(0, bytes.data(), total));
  g_fail_next_flash_write = true;
  CHECK(!store.finalize());
  CHECK(!store.approve_for_application(hash));
  CHECK(!store.publish_hybrid_handoff());
  const auto* const auth = reinterpret_cast<const uint8_t*>(
      MOTA_HYBRID_AUTH_ADDR);
  for (uint32_t i = 0; i < MOTA_HYBRID_AUTH_LEN; ++i) CHECK(auth[i] == 0);
}

static void hybrid_state_is_one_shot_and_not_reopened_after_restart() {
  using namespace mesh::ota;
  reset_target_memory();
  const uint32_t total = MOTA_NRF52_FLASH_PAGE + 1u;
  const uint32_t payload_offset = 205u;
  const auto bytes = patterned_container(total);
  uint8_t hash[32] = {0x77};

  OtaStoreFlashNrf52 store;
  CHECK(store.plan_layout(false, 0x80000u, payload_offset,
                          total - payload_offset - 5u, false));
  CHECK(store.begin(total));
  CHECK(store.write(0, bytes.data(), total));
  CHECK(store.approve_for_application(hash));
  CHECK(store.publish_hybrid_handoff());
  CHECK(mota_hybrid_auth_valid(reinterpret_cast<const uint8_t*>(
      MOTA_HYBRID_AUTH_ADDR)));

  OtaStoreFlashNrf52 after_restart;
  CHECK(!mota_hybrid_auth_valid(reinterpret_cast<const uint8_t*>(
      MOTA_HYBRID_AUTH_ADDR)));
  CHECK(!after_restart.reopen());
  CHECK(after_restart.staged_size() == 0u);
}

static void checkpointed_flash_resume_restores_deferred_trailer() {
  using namespace mesh::ota;
  reset_target_memory();
  const uint32_t total = 3072u;
  auto bytes = patterned_container(total);
  std::memcpy(bytes.data() + total - 5u, MOTA_TRAILER, 5u);
  {
    OtaStoreFlashNrf52 store;
    CHECK(store.plan_layout(false, 0x80000u, 205u, total - 210u, false));
    CHECK(store.begin(total));
    CHECK(!store.is_hybrid());
    CHECK(store.write(0, bytes.data(), total));
    store.checkpoint();
  }
  OtaStoreFlashNrf52 resumed;
  CHECK(resumed.reopen());
  CHECK(resumed.finalize());
  std::vector<uint8_t> output(total);
  CHECK(resumed.read(0, output.data(), total));
  CHECK(output == bytes);
  CHECK(std::memcmp(resumed.data(), bytes.data(), total) == 0);
}

static void dirty_flash_partial_checkpoint_finishes(bool reboot) {
  using namespace mesh::ota;
  reset_target_memory();
  std::memset(reinterpret_cast<void*>(FLASH_MAP_START), 0xA5, FLASH_MAP_SIZE);
  install_bootloader_capabilities();
  const uint32_t total = 3u * MOTA_NRF52_FLASH_PAGE;
  auto bytes = patterned_container(total);
  std::memcpy(bytes.data() + total - 5u, MOTA_TRAILER, 5u);
  OtaStoreFlashNrf52 original, reopened;
  // Exercise the ordinary pure-flash backend rather than this build's optional
  // preplanned volatile hybrid placement.
  CHECK(original.begin(total));
  CHECK(original.write(0, bytes.data(), 1024u));
  CHECK(original.write(total - 5u, MOTA_TRAILER, 5u));
  original.checkpoint();
  OtaStoreFlashNrf52& active = reboot ? reopened : original;
  if (reboot) CHECK(active.reopen());
  uint8_t first[1024];
  CHECK(active.read(0, first, sizeof(first)));
  CHECK(std::memcmp(first, bytes.data(), sizeof(first)) == 0);
  CHECK(active.write(1024u, bytes.data() + 1024u, total - 1024u - 5u));
  CHECK(active.finalize());
  std::vector<uint8_t> output(total);
  CHECK(active.read(0, output.data(), total));
  CHECK(output == bytes);
  CHECK(std::memcmp(active.data(), bytes.data(), total) == 0);
}

static void resumed_partial_payload_pages_preserve_committed_prefixes() {
  using namespace mesh::ota;
  const uint32_t total = 4u * MOTA_NRF52_FLASH_PAGE;
  for (uint32_t prefix : {MOTA_NRF52_FLASH_PAGE + 1u,
                         MOTA_NRF52_FLASH_PAGE + 1024u,
                         2u * MOTA_NRF52_FLASH_PAGE,
                         2u * MOTA_NRF52_FLASH_PAGE + 227u}) {
    reset_target_memory();
    auto bytes = patterned_container(total);
    std::memcpy(bytes.data() + total - 5u, MOTA_TRAILER, 5u);
    {
      OtaStoreFlashNrf52 original;
      CHECK(original.begin(total));
      CHECK(original.write(0, bytes.data(), prefix));
      CHECK(original.write(total - 5u, MOTA_TRAILER, 5u));
      original.checkpoint();
    }
    OtaStoreFlashNrf52 resumed;
    CHECK(resumed.reopen());
    CHECK(resumed.write(prefix, bytes.data() + prefix, total - prefix - 5u));
    CHECK(resumed.finalize());
    std::vector<uint8_t> output(total);
    CHECK(resumed.read(0, output.data(), total));
    CHECK(output == bytes);
    CHECK(std::memcmp(resumed.data(), bytes.data(), total) == 0);
  }
}

static void resumed_out_of_order_writes_survive_another_checkpoint() {
  using namespace mesh::ota;
  reset_target_memory();
  const uint32_t total = 4u * MOTA_NRF52_FLASH_PAGE;
  auto bytes = patterned_container(total);
  std::memcpy(bytes.data() + total - 5u, MOTA_TRAILER, 5u);
  {
    OtaStoreFlashNrf52 original;
    CHECK(original.begin(total));
    CHECK(original.write(0, bytes.data(), total));
    original.checkpoint();
  }
  const uint32_t offsets[] = {MOTA_NRF52_FLASH_PAGE + 11u,
                              3u * MOTA_NRF52_FLASH_PAGE + 17u,
                              2u * MOTA_NRF52_FLASH_PAGE + 25u,
                              MOTA_NRF52_FLASH_PAGE + 53u};
  {
    OtaStoreFlashNrf52 resumed;
    CHECK(resumed.reopen());
    for (uint32_t offset : offsets) {
      for (unsigned i = 0; i < 13; ++i) bytes[offset + i] ^= 0x5A;
      CHECK(resumed.write(offset, bytes.data() + offset, 13));
    }
    resumed.checkpoint();
  }
  OtaStoreFlashNrf52 resumed_again;
  CHECK(resumed_again.reopen());
  // Cross a page boundary after the second restart, preserving bytes on both sides.
  const uint32_t offset = 2u * MOTA_NRF52_FLASH_PAGE - 7u;
  for (unsigned i = 0; i < 19; ++i) bytes[offset + i] ^= 0xA5;
  CHECK(resumed_again.write(offset, bytes.data() + offset, 19));
  CHECK(resumed_again.finalize());
  std::vector<uint8_t> output(total);
  CHECK(resumed_again.read(0, output.data(), total));
  CHECK(output == bytes);
  CHECK(std::memcmp(resumed_again.data(), bytes.data(), total) == 0);
}

static void fresh_begin_after_reopen_does_not_retain_old_payload_bytes() {
  using namespace mesh::ota;
  reset_target_memory();
  const uint32_t total = 3u * MOTA_NRF52_FLASH_PAGE;
  const auto bytes = patterned_container(total);
  OtaStoreFlashNrf52 store;
  CHECK(store.begin(total));
  CHECK(store.write(0, bytes.data(), total));
  store.checkpoint();
  CHECK(store.reopen());
  CHECK(store.begin(total));
  const uint32_t offset = MOTA_NRF52_FLASH_PAGE + 128u;
  CHECK(store.write(offset, bytes.data() + offset, 16));
  uint8_t preceding[128];
  CHECK(store.read(MOTA_NRF52_FLASH_PAGE, preceding, sizeof(preceding)));
  for (uint8_t byte : preceding) CHECK(byte == 0xFF);
}

static void stale_header_selection_is_explicit_and_unambiguous() {
  using namespace mesh::ota;
  for (int selection = 0; selection < 7; ++selection) {
    reset_target_memory();
    auto older = patterned_container(5547);
    auto newer = patterned_container(20000);
    if (selection == 3 || selection == 4)
      std::memcpy(older.data() + 8 + 20, newer.data() + 8 + 20, 4);
    if (selection == 3) wr_u32le(older.data() + 8 + 3, 0x12345679u);
    uint32_t old_start, new_start;
    {
      OtaStoreFlashNrf52 store;
      CHECK(store.begin(older.size()));
      CHECK(store.write(0, older.data(), older.size()));
      CHECK(store.finalize());
      old_start = store.write_start();
    }
    {
      OtaStoreFlashNrf52 store;
      CHECK(store.begin(newer.size()));
      CHECK(store.write(0, newer.data(), 1024));
      store.checkpoint();
      new_start = store.write_start();
    }
    CHECK(new_start < old_start);
    if (selection == 5) *reinterpret_cast<uint8_t*>(old_start + 8) = 0;
    if (selection == 6) wr_u32le(reinterpret_cast<uint8_t*>(old_start + 8 + 15), 1);
    const auto* mapped_flash = reinterpret_cast<const uint8_t*>(FLASH_MAP_START);
    const std::vector<uint8_t> snapshot(mapped_flash, mapped_flash + FLASH_MAP_SIZE);
    OtaStoreFlashNrf52 resumed;
    uint8_t unknown_mid[4] = {0};
    const bool automatic = selection == 1 || selection == 5 || selection == 6;
    const bool adopted = automatic ? resumed.reopen() :
        resumed.reopenFor(selection == 2 ? unknown_mid : newer.data() + 8 + 20,
                          0x12345678u);
    CHECK(adopted == (selection == 0 || selection == 3 || selection >= 5));
    CHECK(std::memcmp(snapshot.data(), mapped_flash, snapshot.size()) == 0);
    if (adopted) {
      CHECK(resumed.write_start() == new_start);
      uint8_t prefix[1024];
      CHECK(resumed.read(0, prefix, sizeof(prefix)));
      CHECK(std::memcmp(prefix, newer.data(), sizeof(prefix)) == 0);
    } else {
      CHECK(resumed.staged_size() == 0);
    }
    if (selection == 3) {
      OtaStoreFlashNrf52 wildcard;
      CHECK(!wildcard.reopenFor(newer.data() + 8 + 20, 0));
      CHECK(!wildcard.reopenFor(nullptr, 0x12345678u));
    }
  }
}

static void settings_spill_lifecycle() {
  using namespace mesh::ota;
  reset_target_memory();
  OtaStoreFlashNrf52 store;
  constexpr uint32_t page = MOTA_NRF52_FLASH_PAGE;
  constexpr uint32_t prefix = 0xED000 - (0x26000 + 0x80000 + 2 * page);
  constexpr uint32_t normal = prefix + MOTA_NRF52_HYBRID_RAM_SIZE;
  auto plan = [&](uint32_t size) {
    return store.plan_layout(false, 0x81000, 205, size - 210, false);
  };
  auto* const fs = reinterpret_cast<uint8_t*>(MOTA_NRF52_APP_END);
  auto* const marker = reinterpret_cast<uint8_t*>(MOTA_NRF52_BL_START + 48);
  char reply[100];
  // Pre-spill loaders can still receive a normal flash + RAM delta.
  CHECK(plan(normal));
  CHECK(!plan(normal + 5 * page));
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  CHECK(!std::strstr(reply, "spill="));
  // Internal-only loaders (including T096) put MOTAFS01 directly after
  // MOTARAMA. Adaptive loaders insert a storage record between the two.
  std::memcpy(marker, "MOTAFS01", 8);
#if !MOTA_PREAPP_PAGES
  // A new loader alone does not opt the running firmware into this layout.
  std::memcpy(marker + 8, "MOTAGP11", 8);
#endif
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  CHECK(std::strstr(reply, "spill=28672"));
  CHECK(!std::strstr(reply, "preapp="));
  CHECK(plan(normal + 5 * page));
  CHECK(!ota_settings().owner && !InternalFS.locked && !g_flash_writes);
  std::memcpy(marker, "MOTASTOR", 8);
  std::memcpy(marker + 16, "MOTAFS01", 8);
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  constexpr unsigned work = 2 * page;
  CHECK(std::strstr(reply, "spill=28672"));
  CHECK(!ota_settings().owner && !InternalFS.locked && !g_flash_writes);
  CHECK(!plan(normal + work + 5 * page + 1));
  InternalFS.used = 0x13; // pages 2, 3, 5, 6 are free
  CHECK(!plan(normal + work + 4 * page + 1));
  CHECK(plan(normal + work + 4 * page));
  InternalFS.used = 0x80; // invalid logical block
  CHECK(!plan(normal + work + 1));
  InternalFS.used = 3;
  lfs_file_t writer{LFS_O_WRONLY, nullptr};
  InternalFS.fs.files = &writer;
  CHECK(!plan(normal + work + 1));
  CHECK(plan(normal + work));
  InternalFS.fs.files = nullptr;
  for (unsigned extra : {0u, 1u, 4u, 5u, 6u, 4097u, work, work + 1u, work + 5u, work + 6u,
                         work + 2 * page + 2, work + 4 * page, work + 5 * page, work + 6 * page}) {
    InternalFS.used = extra > work + 5 * page ? 1 : extra > work + 4 * page ? 3 : 0x13;
    const uint32_t total = normal + extra;
    auto data = patterned_container(total);
    std::vector<uint8_t> bytes(total);
    std::memset(fs, 0xA5, 7 * page);
    CHECK(plan(total) && store.begin(total));
    CHECK(store.flash_len() == prefix && store.spill_bytes() == extra);
    CHECK(store.write(total - 5, data.data() + total - 5, 5));
    CHECK(store.write(0, data.data(), normal - 8));
    CHECK(!ota_settings().owner && InternalFS.fs.cfg == &InternalFS.original);
    CHECK(store.write(normal - 8, data.data() + normal - 8, extra + 3));
    CHECK((ota_settings().owner != nullptr) == (extra > work + 5));
    CHECK(store.finalize());
    CHECK(!InternalFS.locked && (ota_settings().owner != nullptr) == (extra > work));
    if (extra > work) {
      const auto* cfg = InternalFS.fs.cfg;
      CHECK(cfg->prog(cfg, 0, 0, nullptr, 0) == LFS_ERR_NOSPC);
      CHECK(cfg->erase(cfg, 0) == LFS_ERR_NOSPC);
      CHECK(!ota_settings().inspect().bytes());
    }
    CHECK(store.read(0, bytes.data(), total) && bytes == data);
    unsigned mask = 0, pos = work;
    CHECK(!std::memcmp(reinterpret_cast<void*>(uintptr_t(store.write_start() - work)),
                       data.data() + normal, extra < work ? extra : work));
    for (unsigned i = 0; i < 7; ++i) {
      if (!(InternalFS.used & (1u << i)) && pos < extra) {
        mask |= 1u << i;
        unsigned n = extra - pos < page ? extra - pos : page;
        CHECK(!std::memcmp(fs + i * page, data.data() + normal + pos, n));
        pos += n;
      } else {
        for (unsigned j = 0; j < page; ++j) CHECK(fs[i * page + j] == 0xA5);
      }
    }
    uint8_t hash[32] = {1};
    CHECK(store.approve_for_application(hash) && store.publish_hybrid_handoff());
    auto* auth = reinterpret_cast<uint8_t*>(MOTA_HYBRID_AUTH_ADDR);
    CHECK(mota_hybrid_auth_valid(auth));
    CHECK(mota_hybrid_rd16(auth + 14) == mask);
    store.clear();
    CHECK(!ota_settings().owner && InternalFS.fs.cfg == &InternalFS.original);
  }
  InternalFS.used = 3;
  for (int failure = 0; failure < 3; ++failure) {
    CHECK(plan(normal + work + 100) && store.begin(normal + work + 100));
    CHECK(!ota_settings().owner);
    const uint32_t writes = g_flash_writes;
    if (!failure) InternalFS.used = 127;
    if (failure == 1) InternalFS.flush_ok = false;
    if (failure == 2) g_fail_next_flash_write = true;
    uint8_t b = 0;
    CHECK(!store.write(normal + work, &b, 1));
    CHECK(g_flash_writes == writes + (failure == 2));
    CHECK(!ota_settings().owner && InternalFS.fs.cfg == &InternalFS.original);
    CHECK(!store.finalize() && !store.publish_hybrid_handoff());
    InternalFS.used = 3;
    InternalFS.flush_ok = true;
  }
}

#if MOTA_PREAPP_PAGES == 11
namespace preapp {
using namespace mesh::ota;

// Independently derive logical offsets for the 0x80000-byte running app.
constexpr uint32_t page = 4096;
constexpr uint32_t work = 2 * page;
constexpr uint32_t prefix = 0xED000 - (0x26000 + 0x80000 + work);
constexpr uint32_t normal = prefix + 65536;
constexpr uint32_t first = normal + work;
constexpr uint32_t capacity = 0x26000 - 0x1B000;
auto* const marker = reinterpret_cast<uint8_t*>(MOTA_NRF52_BL_START + 48);
auto* const gap = reinterpret_cast<uint8_t*>(0x1B000u);

static bool plan(OtaStoreFlashNrf52& store, uint32_t size) {
  return store.plan_layout(false, 0x81000, 205, size - 210, false);
}

static void check_capabilities() {
  reset_target_memory();
  CHECK(!mota_preapp_span(0, page));
  CHECK(!mota_preapp_span(0x1AFFF, 2));
  CHECK(!mota_preapp_span(0x1B000, 0));
  CHECK(mota_preapp_span(0x1B000, page));
  CHECK(!mota_preapp_span(0x1BFFF, 2));
  CHECK(mota_preapp_span(0x25FFF, 1));
  CHECK(!mota_preapp_span(0x25FFF, 2));
  CHECK(!mota_preapp_span(0x26000, 1));
  CHECK(!mota_preapp_span(0x1B000, UINT32_MAX));
  auto* const sd = reinterpret_cast<uint32_t*>(MOTA_TEST_SD_INFO);
  OtaStoreFlashNrf52 store;
  InternalFS.used = 0x7F; // Never let a settings page hide a missing capability.
  auto check = [&](bool available) {
    char reply[160];
    ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
    if (available) CHECK(std::strstr(reply, " preapp=45056"));
    else CHECK(!std::strstr(reply, " preapp="));
    CHECK(!plan(store, first + capacity + 1));
    CHECK(plan(store, first + 1) == available);
    CHECK(plan(store, first + capacity) == available);
    CHECK(!ota_settings().owner && !InternalFS.locked && !g_flash_writes);
  };

  std::memcpy(marker, "MOTAGP11", 8);
  check(false);
  std::memcpy(marker, "MOTAFS01MOTAGP10MOTAGP11", 24);
  check(false); // A misplaced marker is not authorization.
  CHECK(plan(store, first));
  std::memcpy(marker + 8, "MOTAGP11", 8);
  std::memset(marker + 16, 0xFF, 8);
  check(true);
  marker[15] = '0';
  CHECK(!store.begin(first + capacity)); // Lost capability after planning.
  marker[15] = '1';
  // One byte could fit in a settings page. A disappearing capability
  // must not silently redirect a planned pre-app write there.
  InternalFS.used = 1;
  CHECK(plan(store, first + 1));
  marker[15] = '0';
  CHECK(!store.begin(first + 1));
  marker[15] = '1';
  InternalFS.used = 0x7F;
  sd[0] = 0x51B1E5DB;
  check(false);
  sd[0] = UINT32_MAX;
  for (uint32_t size : {0x26000u, 0x27000u}) {
    sd[1] = size;
    check(false);
  }
  sd[1] = UINT32_MAX;
  std::memcpy(marker, "MOTASTOR", 8);
  std::memcpy(marker + 16, "MOTAFS01MOTAGP11", 16);
  check(true);
  InternalFS.used = 1;
  CHECK(plan(store, first + capacity + 6 * page));
  CHECK(!plan(store, first + capacity + 6 * page + 1));
  CHECK(plan(store, first + capacity) && store.begin(first + capacity));
  sd[1] = 0x26000; // Recheck the live device before the first actual write.
  const uint8_t byte = 0;
  CHECK(!store.write(first, &byte, 1));
  CHECK(!g_flash_writes && !ota_settings().owner);
}

static void lifecycle() {
  reset_target_memory();
  std::memcpy(marker, "MOTAFS01MOTAGP11", 16);
  auto* const fs = reinterpret_cast<uint8_t*>(MOTA_NRF52_APP_END);
  auto* const auth = reinterpret_cast<uint8_t*>(MOTA_HYBRID_AUTH_ADDR);
  std::memset(gap - page, 0xA7, page);
  std::memset(gap + capacity, 0x58, page);
  InternalFS.used = 0x7F;
  // An interruption leaves dirty, explicitly reserved pages. They must
  // remain usable by a fresh transfer but cannot authorize the old one.
  {
    OtaStoreFlashNrf52 interrupted;
    std::vector<uint8_t> stale(capacity, 0xA6);
    CHECK(plan(interrupted, first + capacity) && interrupted.begin(first + capacity));
    CHECK(interrupted.write(first, stale.data(), capacity - 5));
    CHECK(!std::memcmp(gap, stale.data(), capacity - 5));
    g_fail_next_flash_write = true;
    CHECK(!interrupted.write(first, stale.data(), 1));
    CHECK(!interrupted.finalize() && !interrupted.publish_hybrid_handoff());
    CHECK(!mota_hybrid_auth_valid(auth) && !ota_settings().owner);
  }
  OtaStoreFlashNrf52 store;
  CHECK(!store.reopen());
  // Exercise every count, including split trailers at both noncontiguous
  // boundaries, then spill into nonconsecutive free settings pages.
  std::vector<unsigned> sizes = {capacity, 0, 1, 5, 6, page + 2, capacity - 1,
                                 capacity + 1, capacity + 5, capacity + 6,
                                 capacity + page + 2, capacity + 4 * page,
                                 capacity + 6 * page};
  for (unsigned n = 1; n < 11; ++n) sizes.push_back(n * page);
  for (unsigned extra : sizes) {
    const uint32_t total = first + extra;
    const unsigned used = extra < capacity ? extra : capacity;
    const unsigned count = (used + page - 1) / page;
    // Usually leave pages 2, 3, 5 and 6 free, even for pre-app-only transfers.
    InternalFS.used = extra == capacity ? 0x7F : extra > capacity + 4 * page ? 1 : 0x13;
    std::memset(fs, 0xA5, 7 * page);
    auto data = patterned_container(total);
    // The fixture pattern repeats every 256 bytes. Distinguish physical pages.
    for (unsigned i = normal; i < total; ++i) data[i] ^= 1 + (i - normal) / page;
    std::vector<uint8_t> bytes(total);
    CHECK(plan(store, total) && store.begin(total));
    CHECK(store.flash_len() == prefix && store.spill_bytes() == work + extra);
    CHECK(store.write(total - 5, data.data() + total - 5, 5));
    CHECK(store.write(0, data.data(), first - 8));
    CHECK(!ota_settings().owner);
    const unsigned end = total - 5;
    const unsigned boundary = first + capacity;
    const unsigned split = end < boundary ? end : boundary;
    CHECK(store.write(first - 8, data.data() + first - 8, split - (first - 8)));
    CHECK(!ota_settings().owner);
    if (end > split) CHECK(store.write(split, data.data() + split, end - split));
    CHECK((ota_settings().owner == &store) == (extra > capacity + 5));
    CHECK(store.read(0, bytes.data(), total) && bytes == data);
    CHECK(store.finalize());
    CHECK((ota_settings().owner == &store) == (extra > capacity));
    CHECK(!InternalFS.locked);
    CHECK(!std::memcmp(reinterpret_cast<void*>(MOTA_NRF52_HYBRID_RAM_START),
                       data.data() + prefix, 65536));
    CHECK(!std::memcmp(reinterpret_cast<void*>(uintptr_t(store.write_start() - work)),
                       data.data() + normal, work));
    CHECK(!std::memcmp(gap, data.data() + first, used));
    unsigned mask = 0, pos = first + used;
    for (unsigned i = 0; i < 7; ++i) {
      if (!(InternalFS.used & (1u << i)) && pos < total) {
        const unsigned n = total - pos < page ? total - pos : page;
        CHECK(!std::memcmp(fs + i * page, data.data() + pos, n));
        mask |= 1u << i;
        pos += n;
      } else {
        for (unsigned j = 0; j < page; ++j) CHECK(fs[i * page + j] == 0xA5);
      }
    }
    CHECK(pos == total);
    uint8_t hash[32] = {0x31};
    CHECK(store.approve_for_application(hash));
    if (extra == capacity) {
      marker[15] = '0';
      CHECK(!store.publish_hybrid_handoff() && !mota_hybrid_auth_valid(auth));
      marker[15] = '1';
    }
    CHECK(store.publish_hybrid_handoff());
    CHECK(mota_hybrid_auth_valid(auth));
    CHECK(auth[14] == mask && auth[15] == count);
    store.clear();
    CHECK(!ota_settings().owner && InternalFS.fs.cfg == &InternalFS.original);
    for (unsigned i = 0; i < page; ++i) {
      CHECK((gap - page)[i] == 0xA7);
      CHECK(gap[capacity + i] == 0x58);
    }
  }
  InternalFS.used = 3;
}

static void reject_invalid_handoffs() {
  auto valid = [](uint32_t extra, uint16_t mask) {
    const uint32_t total = first + extra;
    return mota_hybrid_auth_geometry_valid(total, 0xED000 - prefix, prefix,
                                           total - prefix, mask);
  };
  CHECK(valid(1, 0x0100));
  CHECK(!valid(0, 0x0100));
  CHECK(!valid(1, 0x0200));
  CHECK(!valid(page + 1, 0x0100));
  CHECK(!valid(page + 1, 0x0102)); // Settings before exhausting the gap.
  CHECK(!valid(capacity + 1, 0x0C00));
  CHECK(!valid(capacity + 1, 0x0B01)); // Settings superblock.
  CHECK(!valid(capacity + 1, 0x0B80)); // Invalid settings page.
  CHECK(!valid(capacity + 6 * page + 1, 0x0B7E));
  // A forged workspace below 0x28000 would overlap the reserved pages.
  constexpr uint32_t bad_prefix = 0xED000 - 0x27000;
  constexpr uint32_t tail = 65536 + work + 1;
  CHECK(!mota_hybrid_auth_geometry_valid(bad_prefix + tail, 0x27000,
                                        bad_prefix, tail, 0x0100));
}
}  // namespace preapp
#endif

int main() {
  map_target_region(FLASH_MAP_START, FLASH_MAP_SIZE);
  map_target_region(RAM_MAP_START, RAM_MAP_SIZE);
  full_hybrid_lifecycle_crosses_the_backing_boundary();
  std::puts("PASS: hybrid boundary lifecycle");
  split_trailer_is_committed_to_flash_and_ram();
  std::puts("PASS: split trailer");
  failed_persistence_never_publishes_a_handoff();
  std::puts("PASS: persistence failure stays closed");
  hybrid_state_is_one_shot_and_not_reopened_after_restart();
  std::puts("PASS: restart cannot reopen volatile suffix");
  checkpointed_flash_resume_restores_deferred_trailer();
  std::puts("PASS: checkpointed flash resume restores deferred trailer");
  dirty_flash_partial_checkpoint_finishes(true);
  std::puts("PASS: dirty flash partial checkpoint resumes and finishes");
  dirty_flash_partial_checkpoint_finishes(false);
  std::puts("PASS: dirty flash partial checkpoint continues without reboot");
  resumed_partial_payload_pages_preserve_committed_prefixes();
  std::puts("PASS: resumed payload pages preserve checkpointed prefixes");
  resumed_out_of_order_writes_survive_another_checkpoint();
  std::puts("PASS: resumed out-of-order writes survive repeated checkpoints");
  fresh_begin_after_reopen_does_not_retain_old_payload_bytes();
  std::puts("PASS: fresh captures after reopen discard stale payload bytes");
  stale_header_selection_is_explicit_and_unambiguous();
  std::puts("PASS: stale headers require unique explicit MID and target selection");
  settings_spill_lifecycle();
  std::puts("PASS: conditional settings overflow and cancellation");
#if MOTA_PREAPP_PAGES == 11
  preapp::check_capabilities();
  std::puts("PASS: pre-app staging requires a matching live layout");
  preapp::lifecycle();
  std::puts("PASS: pre-app page ordering, interrupted reuse and settings boundary");
  preapp::reject_invalid_handoffs();
  std::puts("PASS: invalid pre-app handoff geometry is rejected");
  std::puts("15 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
#else
  std::puts("12 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
#endif
  return 0;
}
