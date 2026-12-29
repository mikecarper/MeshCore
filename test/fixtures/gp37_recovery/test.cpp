// GP37 receiver integration. The hardware-facing store, loader and final
// image verification are probes. Manifest bytes traverse the real manager,
// parser, allowlist and Ed25519 verifier before the first store operation.
#include <helpers/ota/OtaManager.h>
#include <helpers/ota/OtaResident.h>
#include <helpers/ota/OtaManifestPolicy.h>
#include <helpers/ota/OtaByteIO.h>
#include <helpers/ota/OtaSelf.h>
#include <helpers/ota/OtaVerify.h>
#include <Utils.h>
#include <openssl/evp.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

namespace mesh::ota {
static bool intact, zephyr, loader, sd03, trusted;
static uint8_t last_rc, reboot, pins[128], public_key[32];
static SelfFwInfo running;
static EVP_PKEY* key;
bool ota_s140_loan;
bool ota_s140_intact() { return intact; }
bool ota_zephyr_intact() { return zephyr; }
const uint8_t* ota_resident_pins() { return sd03 ? pins : nullptr; }
bool ota_self_firmware(SelfFwInfo& out) { out = running; return out.valid; }
void ota_arm_resident_reboot(uint8_t r) { assert(!reboot); reboot = r; }
static uint8_t ota_bootloader_last_rc() { return last_rc; }
static uint32_t ota_nrf52_effective_stage_ceiling() { return MOTA_NRF52_STAGE_CEILING_EXPANDED; }
struct Caps { const uint8_t* resident_pins; };
static Caps ota_bootloader_ram_caps() { return {ota_resident_pins()}; }
static uint32_t ota_preapp_capacity(Caps) {
  const uint32_t flash = MOTA_PREAPP_END - mota_gp37_storage_begin();
  return flash ? flash + MOTA_LOW_RAM_BYTES : 0;
}

VerifyResult ota_verify(const OtaStore&, const SignerAllowlist&, const uint8_t*) {
  VerifyResult r;
  r.parsed = r.root_ok = r.payload_ok = r.image_ok = r.is_signed = r.sig_ok = r.container_hash_ok = true;
  r.trusted = trusted;
  memset(r.container_hash, intact ? 0x22 : 0x11, 32);
  return r;
}

struct Store : OtaStoreRam<160 * 1024> {
  unsigned plans = 0, begins = 0, writes = 0, discards = 0, approvals = 0;
  bool plan_layout(bool, uint32_t, uint32_t, uint32_t, bool) override { ++plans; return true; }
  bool begin(uint32_t n) override { ++begins; return OtaStoreRam::begin(n); }
  bool write(uint32_t pos, const uint8_t* data, uint32_t n) override {
    ++writes;
    return OtaStoreRam::write(pos, data, n);
  }
  bool discard() override { ++discards; return OtaStoreRam::discard(); }
  bool is_hybrid() const { return false; }
  uint32_t write_start() const { return RESIDENT_STAGE; }
  bool approve_for_application(const uint8_t* hash) {
    assert(hash[0] == (intact ? 0x22 : 0x11));
    ++approvals;
    return true;
  }
};

// Only the final block-complete notification is simulated. Use the real
// manager for transfer start, signed admission, failure and cancellation.
struct Manager : OtaManager {
  bool completed = false;
  FetchState fetchState() const { return completed ? COMPLETE : OtaManager::fetchState(); }
};

struct OtaContext {
  Manager manager;
  Store fetch_store;
  SignerAllowlist allow;
  bool fetch_to_folder = false, apply_pending = false, bootloader_apply_pending = false;
  Store* folder_dest = nullptr;
  uint32_t session_started_ms = 0;
  unsigned sent = 0;
  bool installHandoffPending() const { return apply_pending || bootloader_apply_pending; }
  void register_policy();
  OtaContext();
};

#include "recovery.inc"

OtaContext::OtaContext() {
  recovery = S140Recovery::Pending;
  intact = zephyr = ota_s140_loan = false;
  loader = sd03 = trusted = true;
  reboot = last_rc = 0;
  for (int i = 0; i < 4; ++i) memset(pins + i * 32, 0x11 * (1 + i), 32);
  running = {};
  running.valid = true;
  running.target_id = RESIDENT_BOARD;
  strcpy(running.hw_id, MOTA_HW_ID);
  memset(running.body_hash, 0xA5, 8);
  allow.add(public_key);
  manager.begin(RESIDENT_BOARD, [](void* ctx, const uint8_t*, uint16_t, bool) {
    ++static_cast<OtaContext*>(ctx)->sent;
    return true;
  }, this);
  manager.set_fetch_store(&fetch_store);
  manager.set_apply_codec(CODEC_DETOOLS_INPLACE);
  manager.set_accept_full(false);
  register_policy();
}

static std::string command(OtaContext& c, const std::string& args) {
  char reply[160] = {};
  if (args == "cancel") assert(cancel(c, reply));
  else handle_resident(args.c_str(), reply, c);
  return reply;
}

using Manifest = std::array<uint8_t, MOTA_MFL>;
static Manifest manifest(uint32_t target) {
  Manifest bytes{};
  uint8_t* p = bytes.data();
  const bool app = target == RESIDENT_BOARD, s140 = target == RESIDENT_S140;
  p[0] = MOTA_APP_FORMAT_VER;
  p[1] = app ? MFLAG_SIGNED : MFLAG_SIGNED | MFLAG_FULL;
  p[2] = HASH_ALGO_SHA256;
  wr_u32le(p + 3, target);
  wr_u32le(p + 7, 1);
  wr_u32le(p + 11, app ? RESIDENT_APP_LIMIT : s140 ? RESIDENT_S140_SIZE : RESIDENT_ZEPHYR_SIZE);
  wr_u32le(p + 15, app ? 4096 : rd_u32le(p + 11));
  p[19] = 10;
  if (app) memset(p + 20, 0xF1, 4);
  else memcpy(p + 20, s140 ? S140_MID : ZEPHYR_MID, 4);
  memcpy(p + 24, app ? pins + 96 : s140 ? S140_SHA256 : ZEPHYR_SHA256, 32);
  p[56] = app ? CODEC_DETOOLS_INPLACE : CODEC_FULL;
  memcpy(p + 57, app ? running.hw_id : RESIDENT_HW, 32);
  if (app) memcpy(p + 89, running.body_hash, 8);
  memcpy(p + 97, public_key, 32);
  return bytes;
}

static void deliver(OtaContext& c, Manifest m, bool accept, bool corrupt = false) {
  EVP_MD_CTX* ctx = EVP_MD_CTX_new();
  size_t len = 64;
  assert(ctx && EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, key) == 1);
  assert(EVP_DigestSign(ctx, m.data() + MOTA_SIGNED_LEN, &len, m.data(), MOTA_SIGNED_LEN) == 1);
  EVP_MD_CTX_free(ctx);
  if (corrupt) m[MOTA_SIGNED_LEN] ^= 1;
  assert(c.manager.fetchState() == OtaManager::WANT_MANIFEST);
  auto& store = c.fetch_store;
  ManifestMsg msg{};
  memcpy(msg.manifest_id, c.manager.fetchManifestId(), 4);
  msg.frag_total = (MOTA_MFL + OTA_MF_FRAG - 1) / OTA_MF_FRAG;
  for (msg.frag_idx = 0; msg.frag_idx < msg.frag_total; ++msg.frag_idx) {
    assert(!store.plans && !store.begins && !store.writes);
    const unsigned off = msg.frag_idx * OTA_MF_FRAG;
    msg.bytes = m.data() + off;
    msg.len = std::min<unsigned>(OTA_MF_FRAG, MOTA_MFL - off);
    uint8_t wire[256];
    const uint16_t n = encode_manifest(wire, sizeof(wire), msg);
    assert(n);
    c.manager.on_message(wire, n);
  }
  if (accept) {
    assert(c.manager.fetchState() == OtaManager::FETCHING);
    assert(store.plans == 1 && store.begins == 1 && store.writes == 3);
  } else {
    assert(c.manager.fetchState() == OtaManager::FAILED);
    assert(c.manager.fetchError() == OtaManager::FETCH_ERROR_MANIFEST);
    assert(!store.plans && !store.begins && !store.writes && !store.approvals && !reboot);
  }
}

static void bootloader_admission() {
  enum Case { Good, Loan, NoS140, NoPolicy, Untrusted, BadSignature };
  for (int test = Good; test <= BadSignature; ++test) {
    OtaContext c;
    intact = test != NoS140;
    ota_s140_loan = test == Loan;
    c.manager.set_accept_bootloader(true);
    if (test == NoPolicy) c.manager.set_manifest_admission(nullptr, nullptr);
    if (test == Untrusted) c.allow.clear();
#if defined(GAT562_30S_MESH_KIT)
    const uint32_t target = 0xD50D2D44u;
    const char* hw = "NRF_BL_239A0029_GAT562_DFU";
#elif defined(HELTEC_TOWER_V2)
    const uint32_t target = 0x1150F50Eu;
    const char* hw = "NRF_BL_239A0071_TOWER_V2_OTA";
#else
    const bool rak = RESIDENT_BOARD == 0x5A340110;
    const uint32_t target = rak ? 0x23818A80u : 0x42354C85u;
    const char* hw = rak ? "NRF_BL_239A0029_3401_DFU" : "NRF_BL_239A0071_T096_DFU";
#endif
    Manifest m = manifest(target);
    m[0] = MOTA_BOOT_FORMAT_VER;
    m[1] = MFLAG_FULL | MFLAG_SIGNED | MFLAG_BOOTLOADER;
    wr_u32le(m.data() + 7, 0x02041701);
    wr_u32le(m.data() + 11, 40960);
    wr_u32le(m.data() + 15, 40960);
    memset(m.data() + 57, 0, 32);
    strcpy(reinterpret_cast<char*>(m.data() + 57), hw);
    assert(c.manager.pull(m.data() + 20, target) == OtaManager::PULL_STARTED);
    deliver(c, m, test == Good, test == BadSignature);
  }
}

static void app_admission() {
  // Alter each field before signing. A valid signature alone cannot
  // authorize a different board, running base, codec or application pin.
  enum Case { Good, FirstApp, WrongHw, WrongTarget, WrongBase, BadSize, BadCodec,
              WrongImage, AbsentPin, NoPolicy, Untrusted, Unsigned, BadSignature };
  for (int test = Good; test <= BadSignature; ++test) {
    OtaContext c;
    intact = ota_s140_loan = true;
    Manifest m = manifest(RESIDENT_BOARD);
    switch (test) {
      case FirstApp: memcpy(m.data() + 24, pins + 64, 32); break;
      case WrongHw: m[57] ^= 1; break;
      case WrongTarget: m[3] ^= 1; break;
      case WrongBase: m[89] ^= 1; break;
      case BadSize: wr_u32le(m.data() + 11, RESIDENT_APP_LIMIT + 1); break;
      case BadCodec: m[56] = CODEC_DETOOLS_SEQUENTIAL; break;
      case WrongImage: m[24] ^= 1; break;
      case AbsentPin: memset(pins + 96, 0, 32); memset(m.data() + 24, 0, 32); break;
      case NoPolicy: c.manager.set_manifest_admission(nullptr, nullptr); break;
      case Untrusted: c.allow.clear(); break;
      case Unsigned: m[1] = 0; break;
    }
    assert(c.manager.pull(m.data() + 20, RESIDENT_BOARD) == OtaManager::PULL_STARTED);
    deliver(c, m, test == Good || test == FirstApp || test == Unsigned, test == BadSignature);
  }

  // A catalog advertisement cannot grant permission to borrow S140.
  for (bool loan : {false, true}) {
    OtaContext c;
    intact = true;
    ota_s140_loan = loan;
    const auto m = manifest(RESIDENT_BOARD);
    uint8_t row[OTA_HAVE_ROW_BYTES]{}, wire[64];
    memcpy(row, m.data() + 20, 4);
    wr_u32le(row + 4, RESIDENT_BOARD);
    wr_u32le(row + 8, 1);
    row[12] = CODEC_DETOOLS_INPLACE;
    row[13] = MFLAG_SIGNED;
    HaveMsg have{{1,2,3,4}, {}, 0, 1, 1, row};
    c.manager.set_autofetch(OtaManager::AUTOFETCH_ANY);
    c.manager.on_message(wire, encode_have(wire, sizeof(wire), have));
    deliver(c, m, !loan);
  }
}

static void recovery_admission() {
  enum Case { Good, WrongHw, WrongImage, WrongTarget, Untrusted, BadSignature };
  for (int test = Good; test <= BadSignature; ++test) {
    OtaContext c;
    ota_s140_recovery_tick(c);
    assert(!memcmp(c.manager.fetchManifestId(), S140_MID, 4));
    auto m = manifest(RESIDENT_S140);
    if (test == WrongHw) m[57] ^= 1;
    if (test == WrongImage) m[24] ^= 1;
    if (test == WrongTarget) wr_u32le(m.data() + 3, RESIDENT_ZEPHYR);
    if (test == Untrusted) c.allow.clear();
    deliver(c, m, test == Good, test == BadSignature);
    const auto sent = c.sent;
    ota_s140_recovery_tick(c);
    assert(recovery == (test == Good ? S140Recovery::Fetching : S140Recovery::Done));
    assert(c.sent == sent && !reboot);
  }
}

static void recovery_gate() {
  enum Case { Stored, Loan, NoKey, NoLoader, Folder, Busy, Probe };
  for (int test = Stored; test <= Probe; ++test) {
    OtaContext c;
    if (test == Stored) intact = true;
    if (test == Loan) ota_s140_loan = true;
    if (test == NoKey) c.allow.clear();
    if (test == NoLoader) loader = false;
    if (test == Folder) c.fetch_to_folder = true;
    if (test == Busy) assert(c.manager.pull(S140_MID, RESIDENT_BOARD) == OtaManager::PULL_STARTED);
    if (test == Probe) { zephyr = true; last_rc = 0xA9; }
    const auto sent = c.sent;
    ota_s140_recovery_tick(c);
    assert(recovery == S140Recovery::Done && c.sent == sent && !c.fetch_store.plans && !reboot);
  }
}

#if defined(MESH_GP37_RETAIN_LOW_RAM)
#define GP37_TIERS " tiers=3 dfu=1 MCRFLR20"
#elif defined(MESH_GP37_BLE_RECOVERY)
#define GP37_TIERS " tiers=3 dfu=1"
#else
#define GP37_TIERS " tiers=3"
#endif
static void recovery_completion() {
  enum Case { Absent, AfterDelta, Legacy, GoodReturn, PinMismatch, BadVerification };
  for (int test = Absent; test <= BadVerification; ++test) {
    OtaContext c;
    c.apply_pending = true;
    ota_s140_recovery_tick(c);
    assert(recovery == S140Recovery::Pending && !c.sent);
    c.apply_pending = false;
    if (test == AfterDelta) { zephyr = true; last_rc = 0xB8; }
#if defined(MESH_GP37_BLE_RECOVERY)
    if (test == PinMismatch || test == GoodReturn) { zephyr = true; last_rc = 0xA7; }
#endif
    if (test == Legacy) sd03 = false;
    ota_s140_recovery_tick(c);
    deliver(c, manifest(RESIDENT_S140), true);
    c.manager.completed = true;
    if (test == PinMismatch) pins[0] ^= 1;
    if (test == BadVerification) trusted = false;
    ota_s140_recovery_tick(c);
    ota_s140_recovery_tick(c);
    const bool success = test != PinMismatch && test != BadVerification;
    assert(recovery == S140Recovery::Done && c.apply_pending == success);
    assert(reboot == (success ? RESIDENT_APPLY : 0) && c.fetch_store.approvals == unsigned(success));
    if (success) {
      assert(command(c, "cancel").find("ERR") == 0);
      assert(!c.fetch_store.discards);
    }
  }
}

static void cancellation() {
  for (bool metadata : {false, true}) {
    OtaContext c;
    ota_s140_recovery_tick(c);
    if (metadata) deliver(c, manifest(RESIDENT_S140), true);
    assert(command(c, "cancel").find("OK dropped") == 0);
    const auto sent = c.sent;
    ota_s140_recovery_tick(c);
    ota_s140_recovery_tick(c);
    assert(c.sent == sent && c.manager.fetchState() == OtaManager::IDLE);
    assert(c.fetch_store.discards == 1 && !c.fetch_store.staged_size() && !reboot);
    assert(command(c, "pull 0A058357") == "OK resident pull");
    ota_s140_recovery_tick(c);
    assert(recovery == S140Recovery::Done && c.manager.fetchState() == OtaManager::WANT_MANIFEST);
  }
}

static void resident_cli() {
  OtaContext c;
  intact = true;
  assert(command(c, "") == "resident=s140 loan=off preapp=0 restore=0A058357 MCRFSD37" GP37_TIERS);
  assert(command(c, "pins") == "s140=" + std::string(64,'1') + " zephyr=" + std::string(64,'2'));
  assert(command(c, "apps") == "app=" + std::string(64,'3') + " app2=" + std::string(64,'4'));
  assert(command(c, "loan on").find("OK") == 0);
#if defined(MESH_GP37_BLE_RECOVERY)
  assert(reboot == GP37_LOAN_REQUEST && !ota_s140_loan && c.apply_pending);
  assert(command(c, "loan on").find("ERR") == 0);
  c.apply_pending = false;
  reboot = 0;
  ota_s140_loan = true; // New boot with confirmed direct MBR routing.
#endif
  assert(command(c, "status") == "resident=s140 loan=on preapp=151552 restore=0A058357 MCRFSD37" GP37_TIERS);
  char mid[9];
  mesh::Utils::toHex(mid, ZEPHYR_MID, 4);
  const auto pull = std::string("pull ") + mid;
  assert(command(c, pull).find("ERR") == 0);
  assert(command(c, "loan off").find("OK") == 0);
#if defined(MESH_GP37_BLE_RECOVERY)
  assert(reboot == GP37_RELEASE_REQUEST && ota_s140_loan && c.apply_pending);
  c.apply_pending = false;
  reboot = 0;
  ota_s140_loan = false;
#endif
  assert(command(c, "pull 0A058357").find("ERR") == 0);
  assert(command(c, pull) == "OK resident pull");
  assert(command(c, "loan on").find("ERR") == 0 && !ota_s140_loan);
  deliver(c, manifest(RESIDENT_ZEPHYR), true);
  c.manager.completed = true;
  assert(command(c, "install " + std::string(64,'1')).find("ERR") == 0 && !reboot);
  assert(command(c, "install " + std::string(64,'2')).find("OK") == 0);
  assert(reboot == RESIDENT_APPLY && c.fetch_store.approvals == 1);
}

static void zephyr_cli() {
  OtaContext c;
  zephyr = true;
  assert(command(c, "") == "resident=zephyr loan=off preapp=98304 restore=0A058357 MCRFSD37" GP37_TIERS);
  assert(command(c, "loan on").find("ERR") == 0 && !ota_s140_loan);
#if defined(MESH_GP37_BLE_RECOVERY)
  assert(command(c, "probe").find("ERR") == 0 && !reboot);
  assert(command(c, "dfu").find("OK") == 0 && reboot == RESIDENT_PROBE);
#else
  assert(command(c, "probe").find("OK") == 0 && reboot == RESIDENT_PROBE);
#endif
}

} // namespace mesh::ota

extern "C" bool mota_preapp_loader_present(void) { return mesh::ota::loader; }
extern "C" uint32_t mota_gp37_storage_begin(void) {
  using namespace mesh::ota;
  return intact && !ota_s140_loan ? MOTA_PREAPP_END : zephyr ? RESIDENT_TAIL_START : RESIDENT_START;
}

int main() {
  using namespace mesh::ota;
  EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
  assert(ctx && EVP_PKEY_keygen_init(ctx) == 1 && EVP_PKEY_keygen(ctx, &key) == 1);
  EVP_PKEY_CTX_free(ctx);
  size_t len = sizeof(public_key);
  assert(EVP_PKEY_get_raw_public_key(key, public_key, &len) == 1);
  app_admission();
  bootloader_admission();
  recovery_admission();
  recovery_gate();
  recovery_completion();
  cancellation();
  resident_cli();
  zephyr_cli();
  EVP_PKEY_free(key);
}
