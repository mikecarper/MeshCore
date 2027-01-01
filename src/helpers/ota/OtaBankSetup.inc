// Included in OtaCli.cpp for opt-in whole-bank Companion builds only.
// Provision A once. On the first A request the loader takes the B snapshot
// from live flash. Neither firmware has to cooperate on subsequent switches.
#if !defined(MOTA_BOOT_SLOTS_SUPPORTED) || !defined(COMPANION_RADIO_FULL)
#error Whole banks require an external storage Companion Full target
#endif
#if defined(MOTA_X1_LFS_SLOTS)
bool bank_lfs_block(unsigned, const wb_block&, uint32_t&);
#elif defined(MOTA_T1000_MANUAL_SLOTS)
bool bank_t1000_block(unsigned, const wb_block&, uint32_t&);
#endif

static bool bank_empty(uint32_t address, size_t bytes) {
  const auto* p = reinterpret_cast<const uint8_t*>(address);
  while (bytes--) if (*p++ != 255) return false;
  return true;
}

static bool bank_loader(OtaContext& c) {
  const auto& id = c.bootloaderIdentity();
  if (!id.crc_ok || !id.continuity_present || id.app_base != mota_nrf52_app_base() ||
      !ota_bootloader_identity_allowed_for_build(id)) return false;
  for (uint32_t p = MOTA_NRF52_BL_START; p + 8 <= MOTA_NRF52_BL_END; p += 4)
    if (!memcmp(reinterpret_cast<const void*>(p), "MC2BANK1", 8)) return true;
  return false;
}

struct BankSetup {
  wb_record r{};
#ifdef MOTA_MANUAL_NOR
  // A manual-only store has no concurrent data cache. Reuse its aligned page.
  OtaStoreQspiNrf52 nor;
  wb_block& block = *new (nor.bankBuffer()) wb_block;
#else
  wb_block block;
#endif
  BaseSerialInterface* owner;
  uint32_t generation, touched, size, pos = 0, fill = 0, next = 1;
  uint8_t digest[32];
  SHA256 hash;
#if defined(OTA_SD_STORE) && !defined(MOTA_MANUAL_NOR) && !defined(MOTA_X1_LFS_SLOTS) && !defined(MOTA_T1000_MANUAL_SLOTS)
  OtaSdFile* file = nullptr;
  ~BankSetup() { OtaStoreSdNrf52::bankClose(file); }
  uint32_t first;
#endif

  bool begin(OtaContext& c, BaseSerialInterface* route, const uint8_t* frame, uint8_t& error) {
    owner = route;
    generation = route->sessionGeneration();
    r.map.base = mota_nrf52_app_base();
    size = rd_u32le(frame + 2);
    if (size < 8 || size > WB_END - r.map.base || rd_u32le(frame + 38) != r.map.base) return false;
    // Distinguish an existing pair from an occupied scratch page or unavailable storage.
    error = 0x41;
    if (!bank_empty(WB_CONTROL, sizeof r) || !bank_empty(WB_NEXT, sizeof r)) return false;
    error = 0x42;
    if (!bank_empty(WB_SETUP, WB_PAGE)) return false;
    error = 0x43;
    SelfFwInfo info;
    if (!ota_self_firmware(info) || !info.valid || info.image_len > WB_SETUP - r.map.base) return false;
    error = 0x44;
    memcpy(digest, frame + 6, 32);
    memcpy(r.map.owner, frame + 42, 8);
    r.map.magic = WB_PLAN;
    r.slot = 1;
    r.done = UINT32_MAX;
    r.map.medium = 0x51;
#if defined(MOTA_X1_LFS_SLOTS) || defined(MOTA_T1000_MANUAL_SLOTS)
    return true;
#elif defined(MOTA_MANUAL_NOR)
#ifdef MOTA_MANUAL_WISBLOCK
#ifdef OTA_RAK15002_SD_STORE
    if (ota_rak15002_sd_card_present()) return false;
#endif
    if (!OtaStoreQspiNrf52::autoDetect()) return false;
#endif
    return nor.bankReserve(r.map.medium);
#elif defined(OTA_SD_STORE)
    r.map.medium = WB_SD;
    file = c.sdStagingStore().bankOpen(first);
    return file != nullptr;
#else
#error Missing bank reservation adapter
#endif
  }

  bool commitBlock(unsigned index) {
    if (index >= 2 * WB_BLOCKS) return false;
    if (NRF_WDT->RUNSTATUS) mesh::nrf52_reload_watchdog();
    uint32_t& sector = r.map.sector[index / WB_BLOCKS][index % WB_BLOCKS];
    block.cookie = wb_tag(&r.map, index / WB_BLOCKS, index % WB_BLOCKS);
#if defined(MOTA_X1_LFS_SLOTS)
    return bank_lfs_block(index, block, sector);
#elif defined(MOTA_T1000_MANUAL_SLOTS)
    return bank_t1000_block(index, block, sector);
#elif defined(MOTA_MANUAL_NOR)
    return nor.bankBlock(index, &block, sector);
#elif defined(OTA_SD_STORE)
    sector = first + 8 * index;
    return OtaStoreSdNrf52::bankWrite(file, index, &block);
#endif
  }

  bool append(const uint8_t* data, uint32_t n) {
    if (n > size - pos || (!pos && (n < 8 || !boot_slot_vectors(data, size)))) return false;
    hash.update(data, n);
    pos += n;
    while (n) {
      uint32_t count = sizeof(block.data) - fill;
      if (count > n) count = n;
      memcpy(block.data + fill, data, count);
      fill += count;
      data += count;
      n -= count;
      if (fill == sizeof(block.data)) {
        if (!commitBlock(next++)) return false;
        fill = 0;
      }
    }
    return true;
  }

  bool publish() {
    if (pos != size) return false;
    wb_header h{};
    h.magic = WB_HEADER;
    h.size = size;
    // Pad the last partial guest page, then synthesize the erased tail.
    const uint32_t raw = (size + WB_PAGE - 1) & ~(WB_PAGE - 1);
    for (unsigned i = 0; i < raw / WB_PAGE; ++i) h.lengths[i] = WB_PAGE;
    uint8_t ff[128];
    memset(ff, 255, sizeof ff);
    size = raw;
    while (pos < raw) if (!append(ff, min(uint32_t(sizeof ff), raw - pos))) return false;
    for (unsigned p = raw; p < WB_END - r.map.base; p += sizeof ff) hash.update(ff, sizeof ff);
    hash.finalize(h.digest, 32);
    if (memcmp(h.digest, digest, 32)) return false;
    memset(block.data + fill, 255, sizeof(block.data) - fill);
    if (fill && !commitBlock(next++)) return false;
    memset(block.data, 255, sizeof(block.data));
    while (next < 2 * WB_BLOCKS) if (!commitBlock(next++)) return false;
    h.crc = wb_crc(&h, offsetof(wb_header, crc));
    Utils::sha256(r.seal[0], 32, reinterpret_cast<const uint8_t*>(&h), sizeof h);
    memcpy(block.data, &h, sizeof h);
    if (!commitBlock(0)) return false;
    r.crc = wb_crc(&r, offsetof(wb_record, crc));
    return bank_empty(WB_SETUP, WB_PAGE) && flash_nrf5x_write(WB_SETUP, &r, sizeof r) == int(sizeof r) &&
           mesh_flash_nrf5x_flush_checked() && !memcmp(reinterpret_cast<const void*>(WB_SETUP), &r, sizeof r);
  }
};

static_assert(sizeof(BankSetup) <= 7168, "Update whole-bank upload RAM allowance");
static BankSetup* bank_setup;
static void stop_bank_setup() {
  delete bank_setup;
  bank_setup = nullptr;
}

bool ota_slot_upload_busy() {
  if (bank_setup && (!bank_setup->owner->isConnected() ||
      bank_setup->owner->sessionGeneration() != bank_setup->generation ||
      millis() - bank_setup->touched > 90000)) stop_bank_setup();
  return bank_setup != nullptr;
}

size_t ota_slot_upload_frame(mesh::MainBoard& board, BaseSerialInterface* route, const uint8_t* frame,
                             size_t len, uint8_t* reply, uint8_t& error) {
  error = 6;
  if (!route || !route->isConnected() || len < 2) return 0;
  const uint8_t action = frame[1];
  reply[0] = 0;
  reply[1] = action;
  bool busy = ota_slot_upload_busy();
  uint32_t ack = 0;
  error = 4;
  if (action == 0x20 || action == 0x21) {
    if (busy || !ota_acquire_context(nullptr, 0)) return 0;
    auto& c = ota_ctx();
    if (!bank_loader(c) || board.isOTAUpdateRunning() || c.apply_pending || c.bootloader_apply_pending ||
        c.serve_expected || c.folder_active || c.fetch_store.staged_size()) return 0;
    if (action == 0x20 && len == 2) {
      memcpy(reply + 2, "BANK", 4);
      wr_u32le(reply + 6, mota_nrf52_app_base());
      wr_u32le(reply + 10, c.bootloaderIdentity().board_id);
      return 14;
    }
    if (action != 0x21 || len != 58 || memcmp(frame + 50, "MC2BANK1", 8)) return 0;
    error = 0x40;
    bank_setup = new (std::nothrow) BankSetup;
    if (!bank_setup || !bank_setup->begin(c, route, frame, error)) { stop_bank_setup(); return 0; }
  } else {
    if (!busy || bank_setup->owner != route) return 0;
    error = 5;
    if (action == 0x24 && len == 2) stop_bank_setup();
    else if (action == 0x22 && len > 6 && len <= 166 && rd_u32le(frame + 2) == bank_setup->pos) {
      if (!bank_setup->append(frame + 6, len - 6)) { stop_bank_setup(); return 0; }
      ack = bank_setup->pos;
    } else if (action == 0x23 && len == 34 && !memcmp(frame + 2, bank_setup->digest, 32)) {
      ack = bank_setup->pos;
      bool ok = bank_setup->publish();
      stop_bank_setup();
      if (!ok) return 0;
    } else return 0;
  }
  if (bank_setup) bank_setup->touched = millis();
  wr_u32le(reply + 2, ack);
  return 6;
}

static void handle_boot_slots(const char*, char* reply, OtaContext&, mesh::MainBoard&) {
  strcpy(reply, "Use USB DFU to select A or B.");
}
bool handle_boot_slot_setting(const char* cmd, mesh::MainBoard&, char* reply, size_t cap, bool, bool) {
  if (!is_boot_slot_setting(cmd)) return false;
  snprintf(reply, cap, "Use USB DFU to select A or B.");
  return true;
}
