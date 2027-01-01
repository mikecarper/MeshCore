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

#if defined(MOTA_PREAPP_PAGES)
#include "../../../src/helpers/ota/OtaPreApp.h"
#endif
#if defined(MESH_NRF52_RESIDENT_UPDATE)
#include "../../../src/helpers/ota/MerkleTree.h"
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
static uint32_t g_app_size = 0x80000u;

#if defined(MESH_NRF52_RESIDENT_UPDATE)
// Use separate storage for low addresses protected by the host kernel.
// Derive offsets independently from the production profile definitions.
#if MOTA_PREAPP_PAGES >= 37
static constexpr uint32_t low_start = 0x1000;
#if defined(MESH_GP37_STANDARD_PACK)
static constexpr char loader_markers[] = "MOTAFS01" MOTA_PREAPP_MARKER "MOTASD06";
#else
static constexpr char loader_markers[] = "MOTAFS01MOTAGP37MOTASD02";
#endif
#else
static constexpr uint32_t low_start = 0xE000;
static constexpr char loader_markers[] = "MOTAFS01MOTAGP24MOTASD01";
#endif
static uint8_t g_tail[MOTA_PREAPP_END - low_start];
static uint8_t* tail_view(uint32_t address) {
  CHECK(address >= low_start && address < MOTA_PREAPP_END);
  return g_tail + (address - low_start);
}
#define MOTA_TEST_PREAPP_VIEW(address) tail_view(address)

extern "C" bool mota_preapp_loader_present(void) {
#if defined(MESH_GP37_STANDARD_PACK)
  const auto* end = reinterpret_cast<const uint8_t*>(0xFE000u);
  for (auto* p = reinterpret_cast<const uint8_t*>(0xF4000u); p <= end - 92; p += 4)
    if (!std::memcmp(p, loader_markers, 24) && mota_gp37_pins(p + 16, end - p - 16)) return true;
  return false;
#elif MOTA_PREAPP_PAGES >= 37
  auto* p = reinterpret_cast<uint8_t*>(0xF4000u + 48);
#if defined(MESH_GP37_RETAIN_LOW_RAM) && !defined(MESH_GP37_LOCAL_PACK)
  if (std::memcmp(p, "MOTALR20", 8)) return false;
  p += 8;
#endif
  if (!std::memcmp(p, loader_markers, 16) && mota_gp37_pins(p + 16, 136)) return true;
#endif
  return !std::memcmp(reinterpret_cast<void*>(0xF4000u + 48), loader_markers, 24);
}

#if defined(MESH_GP37_BLE_RECOVERY)
static bool sd_forwarding;
#endif
extern "C" bool mesh_nrf52_has_s140(void) {
#if defined(MESH_GP37_BLE_RECOVERY)
  return sd_forwarding;
#else
  auto* sd = reinterpret_cast<uint32_t*>(MOTA_TEST_SD_INFO);
  return sd[0] == 0x51B1E5DB && sd[1] == 0x26000;
#endif
}
#endif

static int write_mapped_flash(uint32_t address, const void* data, uint32_t length) {
  ++g_flash_writes;
  if (g_fail_next_flash_write) {
    g_fail_next_flash_write = false;
    return -1;
  }
  void* dst = reinterpret_cast<void*>(static_cast<uintptr_t>(address));
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  if (address < MOTA_PREAPP_END) dst = tail_view(address);
#endif
  std::memcpy(dst, data, length);
  return static_cast<int>(length);
}

extern "C" int flash_nrf5x_write(uint32_t address, const void* data,
                                  uint32_t length) {
  // No ordinary store write may touch the MBR, reserved pages or live app.
  CHECK(address >= 0xA6000u && uint64_t(address) + length <= 0xF4000u);
  return write_mapped_flash(address, data, length);
}

#if defined(MOTA_PREAPP_PAGES)
extern "C" int mesh_flash_nrf5x_write_preapp(uint32_t address, const void* data,
                                              uint32_t length
#ifdef MOTA_SD06_BOARD
                                              , uint32_t* scratch
#endif
                                              ) {
#ifdef MOTA_SD06_BOARD
  CHECK(scratch && !(uintptr_t(scratch) & 3u));
  std::memset(scratch, 0xa5, 4096);
#endif
#if defined(MESH_NRF52_RESIDENT_UPDATE)
  CHECK(address >= low_start && uint64_t(address) + length <= MOTA_PREAPP_END);
  CHECK(mota_preapp_loader_present() && mota_preapp_no_softdevice());
#else
  CHECK(address >= 0x16000u && uint64_t(address) + length <= MOTA_PREAPP_END);
#endif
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
  out.image_len = g_app_size;
  return true;
}

}  // namespace ota
}  // namespace mesh

// Leave the host's protected low addresses alone. The two SD header words
// are relocated into a page separate from the pre-application storage.
// The dev-resume fixture shares the mappings starting at this declaration.
static constexpr uintptr_t FLASH_MAP_START =
#if defined(MOTA_PREAPP_PAGES)
    MOTA_TEST_SD_INFO;
#else
    0x00020000u;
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

#if defined(HELTEC_TOWER_V2)
  bootloader[10] = 5;
  bootloader[12] = 0x09; // SD bootloader updates, internal application fallback only
  uint8_t* const ram_cap = bootloader + 16;
  std::memcpy(ram_cap + 16, "MOTASTOR\x01\x00\x10\x00\x02\x00\x00\x00", 16);
#else
#if defined(GAT562_30S_MESH_KIT)
  bootloader[10] = 5;
  bootloader[12] = 0x0A;
#endif
  uint8_t* const ram_cap = bootloader + 32;
#endif
  std::memcpy(ram_cap, MOTA_RAM_CAP_MAGIC, sizeof(MOTA_RAM_CAP_MAGIC));
  mota_hybrid_wr16(ram_cap + 8, MOTA_RAM_CAP_ABI);
  mota_hybrid_wr16(ram_cap + 10, MOTA_HYBRID_AUTH_LEN);
  mota_hybrid_wr32(ram_cap + 12, MOTA_NRF52_HYBRID_RAM_SIZE);
}

#if defined(MESH_GP37_STANDARD_PACK)
#include "sd06_return.inc"
#else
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
#if MOTA_PREAPP_PAGES == 37
  std::memset(g_tail, 0xFF, sizeof(g_tail));
  mesh::ota::ota_s140_loan = false;
  mesh::ota::s140_intact = -1;
  mesh::ota::zephyr_intact = -1;
#endif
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
#if MOTA_PREAPP_PAGES == 37
  s140_intact = 1; // Baseline covers settings-only staging with S140 present.
#endif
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
  CHECK(ota_delta_estimate(store.capacity(), ota_bootloader_ram_caps()) == normal);
  CHECK(plan(normal));
  CHECK(!plan(normal + 5 * page));
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  CHECK(!std::strstr(reply, "spill="));
  // Internal-only loaders (including T096) put MOTAFS01 directly after
  // MOTARAMA. Adaptive loaders insert a storage record between the two.
  std::memcpy(marker, "MOTAFS01", 8);
#if !MOTA_PREAPP_PAGES
  // A new loader alone does not opt the running firmware into this layout.
  std::memcpy(marker + 8, "MOTAGP16", 8);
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
  CHECK(ota_delta_estimate(store.capacity(), ota_bootloader_ram_caps()) == normal + work + 5 * page);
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

#if MOTA_PREAPP_PAGES == 16
namespace preapp {
using namespace mesh::ota;

// Independently derive logical offsets for the 0x80000-byte running app.
constexpr uint32_t page = 4096;
constexpr uint32_t work = 2 * page;
constexpr uint32_t prefix = 0xED000 - (0x26000 + 0x80000 + work);
constexpr uint32_t normal = prefix + 65536;
constexpr uint32_t first = normal + work;
constexpr uint32_t capacity = 0x26000 - 0x16000;
auto* const marker = reinterpret_cast<uint8_t*>(MOTA_NRF52_BL_START + 48);
auto* const gap = reinterpret_cast<uint8_t*>(0x16000u);

static bool plan(OtaStoreFlashNrf52& store, uint32_t size) {
  return store.plan_layout(false, 0x81000, 205, size - 210, false);
}

static void check_capabilities() {
  reset_target_memory();
  CHECK(!mota_preapp_span(0, page));
  CHECK(!mota_preapp_span(0x15FFF, 2));
  CHECK(!mota_preapp_span(0x16000, 0));
  CHECK(mota_preapp_span(0x16000, page));
  CHECK(!mota_preapp_span(0x16FFF, 2));
  CHECK(mota_preapp_span(0x25FFF, 1));
  CHECK(!mota_preapp_span(0x25FFF, 2));
  CHECK(!mota_preapp_span(0x26000, 1));
  CHECK(!mota_preapp_span(0x16000, UINT32_MAX));
  auto* const sd = reinterpret_cast<uint32_t*>(MOTA_TEST_SD_INFO);
  OtaStoreFlashNrf52 store;
  InternalFS.used = 0x7F; // Never let a settings page hide a missing capability.
  auto check = [&](bool available) {
    char reply[160];
    ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
    if (available) CHECK(std::strstr(reply, " preapp=65536"));
    else CHECK(!std::strstr(reply, " preapp="));
    CHECK(!plan(store, first + capacity + 1));
    CHECK(plan(store, first + 1) == available);
    CHECK(plan(store, first + capacity) == available);
    CHECK(!ota_settings().owner && !InternalFS.locked && !g_flash_writes);
  };

  std::memcpy(marker, "MOTAGP16", 8);
  check(false);
  std::memcpy(marker, "MOTAFS01MOTAGP10MOTAGP16", 24);
  check(false); // A misplaced marker is not authorization.
  CHECK(plan(store, first));
  std::memcpy(marker + 8, "MOTAGP16", 8);
  std::memset(marker + 16, 0xFF, 8);
  check(true);
  marker[15] = '0';
  CHECK(!store.begin(first + capacity)); // Lost capability after planning.
  marker[15] = '6';
  // One byte could fit in a settings page. A disappearing capability
  // must not silently redirect a planned pre-app write there.
  InternalFS.used = 1;
  CHECK(plan(store, first + 1));
  marker[15] = '0';
  CHECK(!store.begin(first + 1));
  marker[15] = '6';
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
  std::memcpy(marker + 16, "MOTAFS01MOTAGP16", 16);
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
  std::memcpy(marker, "MOTAFS01MOTAGP16", 16);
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
  for (unsigned n = 1; n < 16; ++n) sizes.push_back(n * page);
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
      marker[15] = '6';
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
  CHECK(!valid(capacity + 1, 0x1100));
  CHECK(!valid(capacity + 1, 0x1001)); // Settings superblock.
  CHECK(!valid(capacity + 1, 0x1080)); // Invalid settings page.
  CHECK(!valid(capacity + 6 * page + 1, 0x107E));
  // A forged workspace below 0x28000 would overlap the reserved pages.
  constexpr uint32_t bad_prefix = 0xED000 - 0x27000;
  constexpr uint32_t tail = 65536 + work + 1;
  CHECK(!mota_hybrid_auth_geometry_valid(bad_prefix + tail, 0x27000,
                                        bad_prefix, tail, 0x0100));
}
}  // namespace preapp
#endif

#if defined(MESH_NRF52_RESIDENT_UPDATE)
namespace resident {
using namespace mesh::ota;

// Independent wire and flash geometry of the pinned S140 6.1.1 image.
constexpr uint32_t payload = 37 * 4096;
constexpr uint32_t header = 797;
constexpr uint32_t split = header + 13 * 4096;
constexpr uint32_t total = header + payload + 5;
auto* const marker = reinterpret_cast<uint8_t*>(0xF4000u + 48);
auto* const stage = reinterpret_cast<uint8_t*>(0xDF000u);
auto* const trailer = reinterpret_cast<uint8_t*>(0xEC31Du);

static bool plan(OtaStoreFlashNrf52& store) {
  return store.plan_layout(true, payload, header, payload, false);
}

// The browser asks for the same staging budget before the pull and before
// installation. At full capacity four settings pages are held by this store.
static void capacity_through_handoff(const char* path, unsigned pages) {
  reset_target_memory();
  g_app_size = 696 * 1024;
  InternalFS.used = 0x13;
#if defined(MESH_GP37_RETAIN_LOW_RAM) && !defined(MESH_GP37_LOCAL_PACK)
  auto* const marker = resident::marker + 8;
  std::memcpy(resident::marker, loader_markers, 24);
  CHECK(!ota_bootloader_ram_caps().settings_spill);
  std::memcpy(resident::marker, "MOTALR20", 8);
#endif
  std::memcpy(marker, loader_markers, 24);
  const unsigned budget = (180 + 4 * pages) * 1024;
  std::vector<uint8_t> bytes(budget), copy(budget);
  FILE* file = std::fopen(path, "rb");
  CHECK(file && std::fread(bytes.data(), 1, budget, file) == budget);
  CHECK(std::fgetc(file) == EOF && !std::fclose(file));
  MotaManifest manifest;
  CHECK(mota_parse_manifest(bytes.data() + 8, MOTA_MFL, manifest));
  CHECK(manifest.flags == MFLAG_SIGNED && manifest.codec_id == CODEC_DETOOLS_INPLACE);
  CHECK(manifest.target_id == RESIDENT_BOARD && manifest.image_size == g_app_size);
#if MOTA_PREAPP_PAGES == 37
  marker[23] = '3';
  for (unsigned i = 0; i < 128; ++i) marker[24 + i] = i;
  std::memcpy(marker + 24 + 64, manifest.image_hash, 32);
  mh32(marker + 24 + 96, reinterpret_cast<const uint8_t*>(MOTA_PREAPP_END), g_app_size);
#if defined(MESH_GP37_RETAIN_LOW_RAM) && defined(MESH_GP37_LOCAL_PACK)
  CHECK(!ota_bootloader_ram_caps().resident_pins);
  marker[23] = '4';
  CHECK(!ota_bootloader_ram_caps().resident_pins);
  marker[23] = '5';
  mh32(marker + 24 + 32, tail_view(0xd000), 25 * 4096);
  CHECK(ota_bootloader_ram_caps().resident_pins == marker + 24);
  CHECK(!ota_preapp_capacity(ota_bootloader_ram_caps()));
  sd_forwarding = true;
  ota_s140_loan = true;
  CHECK(!ota_preapp_capacity(ota_bootloader_ram_caps()));
  sd_forwarding = false;
  CHECK(ota_preapp_capacity(ota_bootloader_ram_caps()) == 17 * 4096);
  CHECK(!mota_preapp_span(0xd000, 1));
#elif defined(MESH_GP37_RETAIN_LOW_RAM)
  s140_intact = 0;
  zephyr_intact = pages == 29;
  sd_forwarding = true;
  CHECK(!ota_preapp_capacity(ota_bootloader_ram_caps()));
  sd_forwarding = false;
  CHECK(ota_preapp_capacity(ota_bootloader_ram_caps()) == pages * 4096);
#else
  s140_intact = ota_s140_loan = pages == 37;
  zephyr_intact = pages == 24;
#endif
#endif
  OtaStoreFlashNrf52 store, other;
  auto check_budget = [&](bool held) {
    const auto caps = ota_bootloader_ram_caps();
    const auto writes = g_flash_writes;
    char reply[120];
    ota_ram_caps_reply(reply, sizeof(reply), caps, &store);
#if defined(MESH_GP37_RETAIN_LOW_RAM) && defined(MESH_GP37_LOCAL_PACK)
    CHECK(std::strstr(reply, " spill=24576 preapp=49152 lowram=20480"));
#elif defined(MESH_GP37_RETAIN_LOW_RAM)
    CHECK(std::strstr(reply, pages == 29 ? " spill=24576 preapp=98304 lowram=20480" :
                                           " spill=24576 preapp=151552 lowram=20480"));
#else
    CHECK(std::strstr(reply, pages == 37 ? " spill=24576 preapp=151552" : " spill=24576 preapp=98304"));
#endif
    CHECK(ota_delta_estimate(store.capacity(), caps, &store) == budget);
    if (held) {
      ota_ram_caps_reply(reply, sizeof(reply), caps, &other);
      CHECK(std::strstr(reply, " spill=8192 "));
      CHECK(ota_delta_estimate(other.capacity(), caps, &other) == budget - 16384);
      CHECK(ota_settings().owner == &store && ota_settings().held.mask == 0x6C);
    } else CHECK(!ota_settings().owner && InternalFS.fs.cfg == &InternalFS.original);
    CHECK(!InternalFS.locked && g_flash_writes == writes);
  };
  check_budget(false);
  CHECK(store.plan_layout(false, g_app_size, 205 + 4 * manifest.block_count, manifest.payload_size, false));
  CHECK(store.begin(budget) && store.preapp_bytes() == pages * 4096);
  CHECK(store.write(0, bytes.data(), budget - 16384));
#if defined(MESH_GP37_RETAIN_LOW_RAM) && defined(MESH_GP37_LOCAL_PACK)
  CHECK(!std::memcmp(reinterpret_cast<void*>(0x20001000u), bytes.data() + 164 * 1024, 20 * 1024));
  CHECK(!*reinterpret_cast<uint8_t*>(0x20000fffu) && !*reinterpret_cast<uint8_t*>(0x20006000u));
  CHECK(!std::memcmp(g_tail, bytes.data() + 184 * 1024, 48 * 1024));
  for (unsigned i = 48 * 1024; i < sizeof g_tail; ++i) CHECK(g_tail[i] == 0xff);
#elif defined(MESH_GP37_RETAIN_LOW_RAM)
  const unsigned physical = (pages - 5) * 4096;
  CHECK(!std::memcmp(reinterpret_cast<void*>(0x20001000u), bytes.data() + 164 * 1024 + physical, 20 * 1024));
  CHECK(!*reinterpret_cast<uint8_t*>(0x20000fffu) && !*reinterpret_cast<uint8_t*>(0x20006000u));
  CHECK(!std::memcmp(tail_view(0x26000 - physical), bytes.data() + 164 * 1024, physical));
  for (unsigned i = 0; i < sizeof g_tail - physical; ++i) CHECK(g_tail[i] == 0xff);
#endif
  check_budget(false);
  CHECK(store.write(budget - 16384, bytes.data() + budget - 16384, 16384));
  check_budget(true);
  CHECK(store.finalize() && store.read(0, copy.data(), budget) && copy == bytes);
  check_budget(true);
  uint8_t hash[32];
  std::memset(copy.data() + 8 + MOTA_OFF_APPROVAL, 0, 4);
  mh32(hash, copy.data(), budget);
  CHECK(store.approve_for_application(hash));
  check_budget(true);
  CHECK(store.publish_hybrid_handoff());
  check_budget(true);
  store.clear();
  check_budget(false);
  g_app_size = 0x80000u;
  InternalFS.used = 3;
}

#if MOTA_PREAPP_PAGES == 24
static void maximum_app_delta_budget() {
  g_app_size = 696 * 1024;
  for (bool nordic : {false, true}) {
    for (unsigned spare : {0u, 3u, 4u, 6u}) {
      reset_target_memory();
      std::memcpy(marker, "MOTAFS01MOTAGP24MOTASD01", 24);
      if (nordic) {
        auto* sd = reinterpret_cast<uint32_t*>(MOTA_TEST_SD_INFO);
        sd[0] = 0x51B1E5DB;
        sd[1] = 0x26000;
      }
      std::memset(g_tail, 0xA6, sizeof(g_tail));
      InternalFS.used = (1u << (7 - spare)) - 1;
      // There are 25 upper pages. Two of them are rewrite pages, counted once.
      const unsigned budget = (nordic ? 164u : 260u) * 1024 + spare * 4096;
      OtaStoreFlashNrf52 store;
      CHECK(ota_delta_estimate(store.capacity(), ota_bootloader_ram_caps()) == budget);
      CHECK(!ota_settings().owner && !InternalFS.locked && !g_flash_writes);
      auto fits = [&](unsigned size) {
        const unsigned offset = 205 + 4 * ((size - 210 + 1027) / 1028);
        return store.plan_layout(false, g_app_size, offset, size - offset - 5, false);
      };
      CHECK(!fits(budget + 1));
      CHECK(fits(budget) && store.begin(budget));
      CHECK(store.flash_len() == 92 * 1024 && store.write_start() == 0xD6000);
      CHECK(store.preapp_bytes() == (nordic ? 0 : sizeof(g_tail)));
      CHECK(!ota_settings().owner);
      auto bytes = patterned_container(budget);
      wr_u32le(bytes.data() + 8 + 3, RESIDENT_BOARD);
      wr_u32le(bytes.data() + 8 + 11, g_app_size);
      bytes[8 + 56] = CODEC_DETOOLS_INPLACE;
      for (unsigned i = 4096; i < budget; i += 4096) bytes[i] = i / 4096;
      CHECK(store.write(0, bytes.data(), budget) && store.finalize());
      CHECK((ota_settings().owner == &store) == (spare != 0));
      std::vector<uint8_t> copy(budget);
      CHECK(store.read(0, copy.data(), budget) && copy == bytes);
      if (nordic) {
        for (auto b : g_tail) CHECK(b == 0xA6);
      } else {
        CHECK(!std::memcmp(g_tail, bytes.data() + 164 * 1024, sizeof(g_tail)));
      }
    }
  }
  g_app_size = 0x80000u;
  InternalFS.used = 3;
}

static void reject_incompatible_layout() {
  reset_target_memory();
  OtaStoreFlashNrf52 store;
  CHECK(!plan(store));
  std::memcpy(marker, "MOTAFS01MOTAGP24MOTASD01", 24);
  CHECK(store.plan_layout(false, 696 * 1024, 205, 8192, false));
  CHECK(!store.plan_layout(false, 696 * 1024 + 1, 205, 8192, false));
  CHECK(!store.plan_layout(true, payload, header + 1, payload, false));
  CHECK(!store.plan_layout(true, payload - 1, header, payload - 1, false));
  CHECK(plan(store) && !store.begin(total - 1));
  CHECK(plan(store));
  marker[23] = '0';
  CHECK(!ota_bootloader_ram_caps().preapp);
  CHECK(!store.begin(total));
  marker[23] = '1';
  auto* sd = reinterpret_cast<uint32_t*>(MOTA_TEST_SD_INFO);
  CHECK(plan(store));
  sd[1] = 0x26000;  // torn header after planning
  CHECK(!store.begin(total) && !plan(store));
  sd[0] = 0x51B1E5DB;
  CHECK(!plan(store));  // never overwrite an installed S140
  CHECK(!g_flash_writes);
}
#elif MOTA_PREAPP_PAGES == 37
// A maximum app leaves 92 KiB above the two work pages, 64 KiB of RAM,
// the two work pages and four noncontiguous free settings pages.
constexpr unsigned first = (92 + 64 + 8) * 1024;
constexpr unsigned normal = first + 4 * 4096;
constexpr unsigned limit = normal + 37 * 4096;

static void prepare_loan() {
  reset_target_memory();
  g_app_size = 696 * 1024;
  InternalFS.used = 0x13;  // pages 2, 3, 5, 6 are free
  std::memcpy(marker, loader_markers, 24);
  std::memset(g_tail, 0xA6, sizeof(g_tail));
  s140_intact = 1;  // Model a cached successful digest without embedding the Nordic binary.
}

static bool plan_delta(OtaStoreFlashNrf52& store, unsigned size) {
  const unsigned offset = 205 + 4 * ((size - 210 + 1027) / 1028);
  return store.plan_layout(false, g_app_size, offset, size - offset - 5, false);
}

static void loan_gates() {
  prepare_loan();
  OtaStoreFlashNrf52 store;
  char reply[100];
  CHECK(!mota_preapp_span(0xFFF, 1) && mota_preapp_span(0x1000, 4096));
  CHECK(mota_preapp_span(0x25FFF, 1) && !mota_preapp_span(0x26000, 1));
  CHECK(!resident_destination() && !plan(store));
  CHECK(!ota_s140_loan && !mota_preapp_no_softdevice());
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  CHECK(std::strstr(reply, "spill=24576") && !std::strstr(reply, "preapp="));
  CHECK(ota_delta_estimate(store.capacity(), ota_bootloader_ram_caps()) == normal);
  CHECK(plan_delta(store, normal) && !plan_delta(store, normal + 1));
  ota_s140_loan = true;
#if defined(MESH_GP37_BLE_RECOVERY)
  sd_forwarding = true;
  CHECK(!mota_preapp_no_softdevice() && !plan_delta(store, normal + 1));
  sd_forwarding = false;
#endif
  CHECK(!resident_destination() && !plan(store));
  CHECK(!ota_ram_caps_scan_aligned(marker - 16, 16 + 23).preapp);
  CHECK(ota_ram_caps_scan_aligned(marker - 16, 16 + 24).preapp);
  for (auto bad : {"MOTAFS01MOTAGP24MOTASD01", "MOTAFS01MOTAGP24MOTASD02",
                   "MOTAFS01MOTAGP37MOTASD01", "MOTAFS01MOTAGP37MOTASD0"}) {
    std::memcpy(marker, bad, 24);
    CHECK(!ota_bootloader_ram_caps().preapp && !plan_delta(store, limit));
  }
  std::memcpy(marker, loader_markers, 24);
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  CHECK(std::strstr(reply, "spill=24576 preapp=151552"));
  CHECK(ota_delta_estimate(store.capacity(), ota_bootloader_ram_caps()) == limit);
  CHECK(!plan_delta(store, limit + 1));
  CHECK(plan_delta(store, limit));
  marker[23] = '1';
  CHECK(!store.begin(limit));
  marker[23] = '2';
  CHECK(plan_delta(store, limit));
  ota_s140_loan = false;
  CHECK(!store.begin(limit));
  ota_s140_loan = true;
  CHECK(plan_delta(store, normal));
  InternalFS.used = 0x7F;
  CHECK(!store.begin(normal));  // Never silently change a settings-only plan.
  CHECK(!g_flash_writes && !ota_settings().owner && s140_intact == 1);
  InternalFS.used = 0x13;
  CHECK(plan_delta(store, limit) && store.begin(limit));
  g_fail_next_flash_write = true;
  uint8_t byte = 0;
  CHECK(!store.write(first, &byte, 1));
  CHECK(s140_intact == -1 && !store.publish_hybrid_handoff());
  InternalFS.used = 3;
  g_app_size = 0x80000u;
}

static void loan_lifecycle(uint8_t delta_flags) {
  auto* const fs = reinterpret_cast<uint8_t*>(0xED000);
  auto* const auth = reinterpret_cast<uint8_t*>(MOTA_HYBRID_AUTH_ADDR);
  for (unsigned size : {first, first + 1, normal, normal + 1, first + payload,
                        first + payload + 1, limit}) {
    prepare_loan();
    ota_s140_loan = true;
    std::memset(fs, 0xA5, 7 * 4096);
    OtaStoreFlashNrf52 store;
    const unsigned borrowed = size <= normal ? 0 : size < first + payload ? size - first : payload;
    const unsigned pages = (borrowed + 4095) / 4096;
    CHECK(plan_delta(store, size) && store.begin(size));
    CHECK(store.flash_len() == 92 * 1024 && store.write_start() == 0xD6000);
    CHECK(store.preapp_bytes() == pages * 4096);
    auto data = patterned_container(size);
    data[8 + 1] = delta_flags;
    wr_u32le(data.data() + 8 + 3, RESIDENT_BOARD);
    wr_u32le(data.data() + 8 + 11, g_app_size);
    data[8 + 56] = CODEC_DETOOLS_INPLACE;
    for (unsigned i = first; i < size; ++i) data[i] ^= 1 + (i - first) / 4096;
    // Staging data can look like an intact S140 header after a cold reset.
    if (size == limit) {
      wr_u32le(data.data() + first + 0x2004, 0x51B1E5DB);
      wr_u32le(data.data() + first + 0x2008, 0x26000);
    }
    CHECK(store.write(0, data.data(), first));
    CHECK(!ota_settings().owner && s140_intact == 1);
    for (auto b : g_tail) CHECK(b == 0xA6);
    if (borrowed) CHECK(store.write(first, data.data() + first, borrowed));
    CHECK(!ota_settings().owner);
    unsigned pos = first + borrowed;
    if (size > pos) CHECK(store.write(pos, data.data() + pos, size - pos));
    CHECK(store.finalize());
    CHECK((ota_settings().owner == &store) == (size > pos));
    std::vector<uint8_t> copy(size);
    CHECK(store.read(0, copy.data(), size) && copy == data);
    CHECK(ota_s140_intact() == !borrowed);
    CHECK(!std::memcmp(g_tail, data.data() + first, borrowed));
    for (unsigned i = borrowed; i < sizeof(g_tail); ++i) CHECK(g_tail[i] == 0xA6);
    unsigned mask = 0;
    for (unsigned i = 0; i < 7; ++i) {
      if (!(InternalFS.used & (1u << i)) && pos < size) {
        mask |= 1u << i;
        const unsigned n = size - pos < 4096 ? size - pos : 4096;
        CHECK(!std::memcmp(fs + i * 4096, data.data() + pos, n));
        pos += n;
      } else {
        for (unsigned j = 0; j < 4096; ++j) CHECK(fs[i * 4096 + j] == 0xA5);
      }
    }
    CHECK(pos == size);
    uint8_t hash[32] = {1};
    CHECK(store.approve_for_application(hash) && store.publish_hybrid_handoff());
    CHECK(mota_hybrid_auth_valid(auth) && auth[14] == mask && auth[15] == pages);
    store.clear();
    CHECK(!ota_settings().owner && InternalFS.fs.cfg == &InternalFS.original);
  }
  std::memset(reinterpret_cast<void*>(RAM_MAP_START), 0, RAM_MAP_SIZE);
  std::memcpy(reinterpret_cast<void*>(MOTA_TEST_SD_INFO), tail_view(0x3004), 8);
  ota_s140_loan = false;
  s140_intact = -1;
  OtaStoreFlashNrf52 cold;
#if defined(MESH_GP37_BLE_RECOVERY)
  CHECK(!mesh_nrf52_has_s140() && !ota_s140_intact());
#else
  CHECK(mesh_nrf52_has_s140() && !ota_s140_intact());
#endif
  CHECK(!cold.reopen() && !mota_hybrid_auth_valid(auth));
  auto* const staged = reinterpret_cast<uint8_t*>(0xD6000);
  CHECK(!std::memcmp(staged, MOTA_MAGIC, 4));
  CHECK(!std::memcmp(staged + 8 + MOTA_OFF_APPROVAL, APPROVAL_YES, 4));
  const uint32_t before = g_flash_writes;
  wr_u32le(staged + 8 + 3, RESIDENT_BOARD - 0x10);  // GP24 application
  CHECK(cold.discard() && g_flash_writes == before);
  wr_u32le(staged + 8 + 3, RESIDENT_BOARD);
  staged[8 + 1] = delta_flags | MFLAG_FULL;  // Only deltas use this hybrid layout.
  CHECK(cold.discard() && g_flash_writes == before);
  staged[8 + 1] = delta_flags;
  CHECK(cold.discard());
  CHECK(std::memcmp(staged, MOTA_MAGIC, 4));
  CHECK(std::memcmp(staged + 8 + MOTA_OFF_APPROVAL, APPROVAL_YES, 4));
  CHECK(resident_destination() == RESIDENT_S140 && plan(cold));
  InternalFS.used = 3;
  g_app_size = 0x80000u;
}

static void tiered_loader() {
  prepare_loan();
  OtaStoreFlashNrf52 store;
  auto probe = [&]() { return store.plan_layout(true, 53248, 413, 53248, false); };
  CHECK(!probe() && !ota_resident_pins()); // SD02 has no Zephyr target.
  marker[23] = '3';
  CHECK(!probe() && !ota_bootloader_ram_caps().preapp);
  auto* pins = marker + 24;
  for (unsigned i = 0; i < 128; ++i) pins[i] = i;
  CHECK(!ota_ram_caps_scan_aligned(marker - 16, 16 + 24 + 127).preapp);
  CHECK(ota_ram_caps_scan_aligned(marker - 16, 16 + 24 + 128).resident_pins == pins);
  CHECK(ota_resident_pins() == pins && resident_destination() == RESIDENT_ZEPHYR);
  CHECK(resident_app_pinned(pins + 64) && resident_app_pinned(pins + 96));
  CHECK(!resident_app_pinned(pins));
  std::memset(pins + 96, 0, 32); // single application pair
  CHECK(ota_resident_pins() == pins && !resident_app_pinned(pins + 96));
  CHECK(!resident_restore_needed(0xB8));
  CHECK(!probe()); // Valid loader, but this running app is not enrolled.
  mh32(pins + 64, reinterpret_cast<const uint8_t*>(MOTA_PREAPP_END), g_app_size);
  CHECK(probe());
  marker[23] = '2';
  CHECK(!store.begin(53666));
  marker[23] = '3';
  ota_s140_loan = true;
  CHECK(!probe() && plan_delta(store, limit));
  ota_s140_loan = false;
  CHECK(probe() && store.begin(53666));
  CHECK(!store.is_hybrid() && store.write_start() == 0xDF000);
  auto data = patterned_container(53666);
  auto* mf = data.data() + 8;
  mf[1] = MFLAG_SIGNED | MFLAG_FULL;
  wr_u32le(mf + 3, RESIDENT_ZEPHYR);
  wr_u32le(mf + 7, 1);
  wr_u32le(mf + 11, 53248);
  mf[56] = CODEC_FULL;
  std::memcpy(mf + 57, RESIDENT_HW, 32);
  MotaManifest manifest;
  CHECK(mota_parse_manifest(mf, MOTA_MFL, manifest));
  // Test the admission metadata separately from payload verification.
  CHECK(!resident_manifest(manifest, RESIDENT_ZEPHYR));
  manifest.image_hash = ZEPHYR_SHA256;
  manifest.merkle_root = ZEPHYR_MID;
  CHECK(resident_manifest(manifest, RESIDENT_ZEPHYR));
  CHECK(!resident_manifest(manifest, RESIDENT_S140));
  CHECK(store.write(0, data.data(), data.size()) && store.finalize());
  CHECK(!std::memcmp(stage, data.data(), data.size()));
  for (auto b : g_tail) CHECK(b == 0xA6);
  store.clear();

  // Model a verified Zephyr boot. An immediate S140 restore would undo
  // the swap before the delta can start. A successful delta enables it.
  s140_intact = 0;
  zephyr_intact = 1;
  CHECK(!resident_restore_needed(0) && !resident_restore_needed(0xA9));
  CHECK(!resident_restore_needed(0xB9) && resident_restore_needed(0xB8));
#if defined(MESH_GP37_BLE_RECOVERY)
  CHECK(resident_restore_needed(0xA7));
#endif
  CHECK(resident_destination() == RESIDENT_S140 && plan(store) && !probe());
  CHECK(mota_gp37_storage_begin() == 0xE000);
  char reply[120];
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  CHECK(std::strstr(reply, "spill=24576 preapp=98304"));
  constexpr uint32_t size = 276 * 1024;
  CHECK(ota_delta_estimate(store.capacity(), ota_bootloader_ram_caps()) == size);
  CHECK(!plan_delta(store, size + 1));
  CHECK(plan_delta(store, size) && store.begin(size));
  CHECK(store.preapp_bytes() == 24 * 4096);
  data = patterned_container(size);
  for (unsigned i = first; i < size; ++i) data[i] ^= 1 + (i - first) / 4096;
  CHECK(store.write(0, data.data(), first + 24 * 4096));
  CHECK(!ota_settings().owner);
  for (unsigned i = 0; i < 13 * 4096; ++i) CHECK(g_tail[i] == 0xA6);
  CHECK(!std::memcmp(tail_view(0xE000), data.data() + first, 24 * 4096));
  CHECK(store.write(size - 16384, data.data() + size - 16384, 16384));
  CHECK(store.finalize() && ota_settings().owner == &store);
  // The full-size app leaves the delta prefix at 0xD6000. Its last 11
  // pages are also the internal bootloader package slot. Verify the
  // physical bytes, not just the advertised capacity or logical reads.
  constexpr uint32_t shared = MOTA_NRF52_SHARED_BOOT_STAGE_START;
  static_assert(MOTA_NRF52_APP_END - shared == 44u * 1024u);
  CHECK(!std::memcmp(reinterpret_cast<const void*>(shared),
                     data.data() + (shared - 0xD6000u), 44u * 1024u));
  std::vector<uint8_t> copy(size);
  CHECK(store.read(0, copy.data(), size) && copy == data);
  uint8_t hash[32] = {2};
  CHECK(store.approve_for_application(hash) && store.publish_hybrid_handoff());
  auto* auth = reinterpret_cast<uint8_t*>(MOTA_HYBRID_AUTH_ADDR);
  CHECK(mota_hybrid_auth_valid(auth) && auth[14] == 0x6C && auth[15] == 24);
  marker[23] = '2';
  CHECK(!store.publish_hybrid_handoff()); // A loader without this layout is ineligible.
  store.clear();
  zephyr_intact = 0;
  CHECK(resident_restore_needed(0)); // No resident after a failed full loan.
  InternalFS.used = 3;
  g_app_size = 0x80000u;
}
#endif

static void split_s140_lifecycle() {
  reset_target_memory();
  std::memcpy(marker, loader_markers, 24);
  std::memset(g_tail, 0xA6, sizeof(g_tail)); // stale staging pages
  InternalFS.used = 0x7F;
  auto bytes = patterned_container(total);
  auto* mf = bytes.data() + 8;
  auto* leaves = mf + MOTA_MFL;
  // Exercise full framing and real block hashes. Signature validation is
  // performed by the manager before it requests storage.
  mf[1] = MFLAG_SIGNED | MFLAG_FULL;
  wr_u32le(mf + 3, RESIDENT_S140);
  wr_u32le(mf + 7, 1);
  wr_u32le(mf + 11, payload);
  mf[56] = CODEC_FULL;
  std::memcpy(mf + 57, RESIDENT_HW, sizeof(RESIDENT_HW));
  std::memcpy(mf + MOTA_OFF_APPROVAL, APPROVAL_NOT, 4);
  std::memcpy(bytes.data() + total - 5, MOTA_TRAILER, 5);
  for (unsigned i = 0; i < payload / 1024; ++i) {
    auto* block = bytes.data() + header + i * 1024;
    wr_u32le(block, i);
    merkle_leaf(leaves + 4 * i, block, 1024);
  }
  merkle_root(mf + 20, leaves, payload / 1024);
  mh32(mf + 24, bytes.data() + header, payload);
  MotaManifest m;
  CHECK(mota_parse(bytes.data(), total, m));
#if MOTA_PREAPP_PAGES == 37
  // The synthetic payload is valid for storage and readback tests only.
  // The GP37 manifest gate independently requires BOTH Nordic pins.
  CHECK(!resident_manifest(m, RESIDENT_S140));
  m.image_hash = S140_SHA256;
  CHECK(!resident_manifest(m, RESIDENT_S140));
  m.merkle_root = S140_MID;
  CHECK(resident_manifest(m, RESIDENT_S140));
  m.image_hash = mf + 24;
  CHECK(!resident_manifest(m, RESIDENT_S140));
#else
  CHECK(resident_manifest(m, RESIDENT_S140));
#endif
  uint8_t digest[32];
  std::memset(mf + MOTA_OFF_APPROVAL, 0, 4);
  mh32(digest, bytes.data(), total);
  std::memcpy(mf + MOTA_OFF_APPROVAL, APPROVAL_NOT, 4);
  {
    OtaStoreFlashNrf52 store;
    CHECK(plan(store) && store.begin(total));
    CHECK(!store.is_hybrid() && !store.ram_len() && !store.spill_bytes());
    CHECK(store.write_start() == 0xDF000 && store.flash_len() == 14 * 4096);
    CHECK(store.staged_size() == total && store.set_meta_size(header));
    CHECK(store.write(0, bytes.data(), 8 + MOTA_MFL));
    CHECK(store.write(total - 5, MOTA_TRAILER, 5));
    for (unsigned i = 0; i < payload / 1024; ++i) {
      const uint32_t pos = header + i * 1024;
      CHECK(store.write(pos, bytes.data() + pos, 1024));
      CHECK(store.write(8 + MOTA_MFL + 4 * i, leaves + 4 * i, 4));
    }
    // Unaligned retries cross the prefix, a low-flash page and the
    // separately buffered trailer. No run may cross a physical page.
    CHECK(store.write(split - 3, bytes.data() + split - 3, 4102));
    CHECK(store.write(total - 8, bytes.data() + total - 8, 8));
    CHECK(!store.write(total - 7, bytes.data(), 8));
    std::vector<uint8_t> readback(total);
    CHECK(store.read(0, readback.data(), total) && readback == bytes);
    CHECK(store.finalize() && !store.data());
    CHECK(!std::memcmp(stage, bytes.data(), split));
    CHECK(!std::memcmp(tail_view(0xE000), bytes.data() + split, 24 * 4096));
#if MOTA_PREAPP_PAGES == 37
    for (unsigned i = 0; i < 13 * 4096; ++i) CHECK(g_tail[i] == 0xA6);
#endif
    CHECK(!std::memcmp(trailer, MOTA_TRAILER, 5));
    CHECK(store.approve_for_application(digest));
    CHECK(!store.publish_hybrid_handoff() && !ota_settings().owner);
    std::memcpy(mf + MOTA_OFF_APPROVAL, APPROVAL_YES, 4);
    CHECK(store.read(0, readback.data(), total) && readback == bytes);
    CHECK(mota_parse(readback.data(), total, m) && m.is_approved());
    CHECK(mota_check_root(m) && mota_check_payload(m) && mota_check_image_hash_full(m));
  }
  // Cancellation after a cold boot must recognize a logical 152354-byte
  // container with only its 54050-byte prefix and trailer above the app.
  std::memset(reinterpret_cast<void*>(RAM_MAP_START), 0, RAM_MAP_SIZE);
  OtaStoreFlashNrf52 rebooted;
  CHECK(!std::memcmp(stage, MOTA_MAGIC, 4));
  CHECK(!std::memcmp(stage + 8 + MOTA_OFF_APPROVAL, APPROVAL_YES, 4));
  const uint32_t before = g_flash_writes;
#if MOTA_PREAPP_PAGES == 37
  // Discard classifies the header only. An unpinned resident must never
  // receive special treatment for its split physical span.
  CHECK(rebooted.discard() && g_flash_writes == before);
  std::memcpy(mf + 20, S140_MID, 4);
  std::memcpy(mf + 24, S140_SHA256, 32);
  std::memcpy(stage + 8 + 20, mf + 20, 36);
#endif
  // A matching size alone must not make a different target eligible.
  wr_u32le(stage + 8 + 3, RESIDENT_ZEPHYR);
  CHECK(rebooted.discard() && g_flash_writes == before);
  wr_u32le(stage + 8 + 3, RESIDENT_S140);
  g_fail_next_flash_write = true;
  CHECK(!rebooted.discard());
  CHECK(!std::memcmp(stage, bytes.data(), split));
  CHECK(rebooted.discard());
  CHECK(std::memcmp(stage, MOTA_MAGIC, 4));
  CHECK(std::memcmp(stage + 8 + MOTA_OFF_APPROVAL, APPROVAL_YES, 4));
  CHECK(!std::memcmp(tail_view(0xE000), bytes.data() + split, 24 * 4096));
  CHECK(!std::memcmp(trailer, MOTA_TRAILER, 5));
  CHECK(!rebooted.reopenFor(mf + 20, RESIDENT_S140));
  CHECK(stage[-1] == 0xFF && *reinterpret_cast<uint8_t*>(0xED000u) == 0xFF);
  InternalFS.used = 3;
}
}  // namespace resident
#endif

int main(int argc, char** argv) {
  map_target_region(FLASH_MAP_START, FLASH_MAP_SIZE);
  map_target_region(RAM_MAP_START, RAM_MAP_SIZE);
#if defined(MESH_GP37_RETAIN_LOW_RAM) && defined(MESH_GP37_LOCAL_PACK)
  CHECK(argc == 2);
  resident::capacity_through_handoff(argv[1], 17);
  std::puts("PASS: SD05 signed delta crosses low RAM, protected flash and settings");
  std::puts("1 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
  return 0;
#elif defined(MESH_GP37_RETAIN_LOW_RAM)
  CHECK(argc == 3);
  resident::capacity_through_handoff(argv[1], 29);
  std::puts("PASS: Zephyr recovery with five retained pages");
  resident::capacity_through_handoff(argv[2], 42);
  std::puts("PASS: full flash loan with five retained pages");
  std::puts("2 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
  return 0;
#endif
#if MOTA_PREAPP_PAGES == 37 && (defined(HELTEC_TOWER_V2) || defined(GAT562_30S_MESH_KIT))
  // These field loaders have no older SD02 lab layout. Exercise only the
  // SD03 flows with the actual board's capability record sequence.
  using namespace mesh::ota;
  CHECK(argc == 3);
  reset_target_memory();
  auto* bl = reinterpret_cast<uint8_t*>(MOTA_NRF52_BL_START);
  auto* marker = resident::marker;
  std::memcpy(marker, loader_markers, 24);
  CHECK(!ota_bootloader_ram_caps().present);
  marker[23] = '3';
  for (unsigned i = 0; i < 128; ++i) marker[24 + i] = i;
  CHECK(ota_bootloader_ram_caps().resident_pins == marker + 24);
  CHECK(ota_nrf52_effective_stage_ceiling() == 0xED000);
#if defined(HELTEC_TOWER_V2)
  CHECK(!ota_bootloader_update_caps().present);
  for (auto flag : {0, 1, 0x14}) {
    bl[44] = flag;
    CHECK(!ota_bootloader_ram_caps().present && !ota_bootloader_app_caps().present);
    CHECK(ota_nrf52_effective_stage_ceiling() == 0xD4000);
  }
  bl[44] = 2;
  bl[12] = 0x0A;
#else
  CHECK(ota_bootloader_update_caps().present);
  bl[12] = 0x09;
#endif
  CHECK(!ota_bootloader_app_caps().present && !ota_bootloader_ram_caps().present);
  CHECK(ota_nrf52_effective_stage_ceiling() == 0xD4000 && !g_flash_writes);
  std::puts("PASS: GP37 exact field loader capabilities");
  resident::capacity_through_handoff(argv[1], 24);
  std::puts("PASS: GP37 signed 276 KiB Zephyr delta");
  resident::capacity_through_handoff(argv[2], 37);
  std::puts("PASS: GP37 signed 328 KiB S140 loan delta");
  std::puts("3 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
  return 0;
#endif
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
#if MOTA_PREAPP_PAGES == 16
  preapp::check_capabilities();
  std::puts("PASS: pre-app staging requires a matching live layout");
  preapp::lifecycle();
  std::puts("PASS: pre-app page ordering, interrupted reuse and settings boundary");
  preapp::reject_invalid_handoffs();
  std::puts("PASS: invalid pre-app handoff geometry is rejected");
  std::puts("15 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
#elif MOTA_PREAPP_PAGES == 24
  CHECK(argc == 2);
  resident::capacity_through_handoff(argv[1], 24);
  std::puts("PASS: GP24 signed 276 KiB delta budget survives through handoff");
  resident::maximum_app_delta_budget();
  std::puts("PASS: 696 KiB application staging with both residents and variable free settings pages");
  resident::reject_incompatible_layout();
  std::puts("PASS: GP24 rejects incompatible S140 staging before writes");
  resident::split_s140_lifecycle();
  std::puts("PASS: GP24 in-place S140 tail, approval and cold cancellation");
  std::puts("16 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
#elif MOTA_PREAPP_PAGES == 37
  CHECK(argc == 3);
  resident::capacity_through_handoff(argv[1], 24);
  resident::capacity_through_handoff(argv[2], 37);
  std::puts("PASS: GP37 signed 276 and 328 KiB delta budgets survive through handoff");
  resident::loan_gates();
  std::puts("PASS: GP37 loader, permission and capacity gates");
  resident::loan_lifecycle(0);
  resident::loan_lifecycle(mesh::ota::MFLAG_SIGNED);
  std::puts("PASS: GP37 preserves S140 for small deltas and borrows all 37 pages when needed");
  resident::tiered_loader();
  std::puts("PASS: GP37 SD03 pins, Zephyr swap, protected 24-page staging and recovery");
  resident::split_s140_lifecycle();
  std::puts("PASS: GP37 S140 pins, in-place 24-page tail and cold cancellation");
  std::puts("17 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
#else
  std::puts("12 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
#endif
  return 0;
}
#endif
