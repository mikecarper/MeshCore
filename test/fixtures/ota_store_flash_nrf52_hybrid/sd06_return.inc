// Exercise the receiver's physical split, approval and prefix commit with
// the actual board-specific archive produced by package_sd06_return.
int main(int argc, char** argv) {
  using namespace mesh::ota;
  CHECK(argc == 2 || argc == 3);
  map_target_region(FLASH_MAP_START, FLASH_MAP_SIZE);
  map_target_region(RAM_MAP_START, RAM_MAP_SIZE);
  std::memset(reinterpret_cast<void*>(FLASH_MAP_START), 0xff, FLASH_MAP_SIZE);
  std::memset(g_tail, 0xff, sizeof(g_tail));
  uint8_t* marker;
  if (argc == 3) {
    auto* loader = reinterpret_cast<uint8_t*>(0xF4000u);
    FILE* bin = std::fopen(argv[2], "rb");
    CHECK(bin && std::fread(loader, 1, 40960, bin) == 40960 && std::fgetc(bin) == EOF);
    std::fclose(bin);
    const auto caps = ota_bootloader_ram_caps();
    CHECK(caps.removal && caps.resident_pins && !std::memcmp(caps.resident_pins, S140_SHA256, 32));
    CHECK(ota_bootloader_can_apply(2, 3));
    marker = const_cast<uint8_t*>(caps.resident_pins) - 24;
    std::memset(marker + 92, 0xff, 8);
  } else {
    install_bootloader_capabilities();
    marker = reinterpret_cast<uint8_t*>(0xF4000u + 48);
    std::memcpy(marker, loader_markers, 24);
    std::memcpy(marker + 24, S140_SHA256, 32);
    std::memset(marker + 56, 0xa1, 32);
    wr_u32le(marker + 88, MOTA_SD06_RECOVERY_ID);
  }
  ota_s140_loan = ota_full_loan = true;
  CHECK(!mota_full_loan() && !resident_destination());
  std::memcpy(marker + 92, "MOTARM01", 8);
#ifdef MOTA_SD06_BOARD
  // 2.4.25 can start a role via S140 but cannot grant it a loan.
  std::memset(marker + 100, 0xff, 8);
  CHECK(!mota_preapp_loader_present() && !mota_full_loan() && !ota_resident_pins());
  std::memcpy(marker + 100, "MOTARL01", 8);
  wr_u32le(marker + 88, MOTA_TARGET_ID);
  CHECK(!mota_preapp_loader_present() && !ota_resident_pins());
  wr_u32le(marker + 88, MOTA_SD06_BOARD);
  CHECK(RESIDENT_S140 == MOTA_SD06_BOARD + 2 && RESIDENT_BOARD == MOTA_TARGET_ID);
#endif
  CHECK(mota_full_loan() && resident_destination() == RESIDENT_S140);
  char reply[160];
  ota_ram_caps_reply(reply, sizeof(reply), ota_bootloader_ram_caps());
  CHECK(std::strstr(reply, MOTA_PREAPP_PAGES == 38 ? "preapp=155648 lowram=20480" : "preapp=151552 lowram=20480"));

  constexpr unsigned header = 205 + 16 * MOTA_PREAPP_PAGES;
  constexpr unsigned payload = 4096 * MOTA_PREAPP_PAGES;
  constexpr unsigned total = header + payload + 5;
  std::vector<uint8_t> bytes(total), copy(total);
  FILE* f = std::fopen(argv[1], "rb");
  CHECK(f && std::fread(bytes.data(), 1, total, f) == total && std::fgetc(f) == EOF);
  std::fclose(f);
  MotaManifest m;
  CHECK(mota_parse_manifest(bytes.data() + 8, MOTA_MFL, m) && resident_manifest(m, RESIDENT_S140));
  ++m.target_id;
  CHECK(!resident_manifest(m, RESIDENT_S140));
  OtaStoreFlashNrf52 store;
  sd_forwarding = true;
  CHECK(!store.plan_layout(true, payload, header, payload, false));
  sd_forwarding = false;
  CHECK(store.plan_layout(true, payload, header, payload, false) && store.begin(total));
  CHECK(store.write_start() == 0xDF000 && !store.is_hybrid() && store.set_meta_size(header));
  CHECK(store.write(0, bytes.data(), header) && store.write(total - 5, MOTA_TRAILER, 5));
  for (unsigned pos = header; pos < header + payload; pos += 1024) {
    CHECK(store.write(pos, bytes.data() + pos, 1024));
#ifdef MOTA_SD06_BOARD
    // Revisit the partially written payload page after the scratch buffer
    // has been reused for the first out-of-order SoftDevice tail block.
    if (pos == header + 4096)
      CHECK(store.write(RESIDENT_TAIL, bytes.data() + RESIDENT_TAIL, 1024));
#endif
  }
  CHECK(store.finalize() && store.read(0, copy.data(), total) && bytes == copy);
  CHECK(!std::memcmp(g_tail + 13 * 4096, &bytes[header + 13 * 4096], payload - 13 * 4096));
  for (unsigned i = 0; i < 13 * 4096; ++i) CHECK(g_tail[i] == 0xff);
  uint8_t digest[32];
  std::memset(copy.data() + 8 + MOTA_OFF_APPROVAL, 0, 4);
  mh32(digest, copy.data(), total);
  CHECK(store.approve_for_application(digest));
  g_fail_next_flash_write = true;
  CHECK(!commit_s140_prefix() && g_tail[0] == 0xff);
  CHECK(commit_s140_prefix() && !std::memcmp(g_tail, &bytes[header], payload));
  s140_intact = -1;
  CHECK(ota_s140_intact() && !resident_destination());
  std::puts("PASS: SD06 signed return archive, split storage and retry");
  std::puts("1 OtaStoreFlashNrf52 hybrid lifecycle checks passed");
}
