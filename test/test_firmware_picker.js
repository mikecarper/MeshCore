"use strict";

const assert = require("assert");
const fs = require("fs");
const path = require("path");
const vm = require("vm");
const picker = require("../docs/_javascript/firmware_picker.js");

// A stale test artifact must not create a second normal firmware choice.
for (const board of ["PCA10056", "RAK_4631", "LilyGo_T-Echo-Lite"]) {
  const version = "v1.19.0.3-halo-keymind-cascade-dev-1234abcd";
  for (const suffix of ["", "-full-ota", "-reduced-ota", "-with-bootloader-2.4.25-full-ota",
                        "-with-bootloader-2.4.26-reduced-ota"]) {
    const file = target => ({ name: target + suffix + "-" + version + ".uf2" });
    assert.equal(picker.parseFirmwareAsset(file(board + "_repeater_sd06"), version), null);
    assert(picker.parseFirmwareAsset(file(board + "_repeater"), version));
  }
}

const bootloaderManifest = require("../docs/_data/bootloader_manifest.json");
for (const sensor of ["full", "reduced"]) {
  const target = "RAK_4631_repeater_unified_lora_ota-" + sensor;
  const lora = {storage: "adaptive_internal_or_external_qspi"};
  const profile = {...picker.parseTargetProfile(target), ota: "lora-receiver",
    controls: {platform: "NRF52_PLATFORM", updateRequirements: {lora}}};
  assert(!picker.boardNotes(profile).some(note => note.includes("MOTARL01")));
  lora.s140_recovery = "MOTARL01";
  assert(picker.boardNotes(profile).some(note => note.includes("MOTARL01") && note.includes("internal staging")));
}
const bootloaderCatalog = picker.buildBootloaderCatalog(bootloaderManifest);
const manifest2425 = require("../docs/_data/bootloader_2_4_25_manifest.json");
const manifest2426 = require("../docs/_data/bootloader_2_4_26_manifest.json");
for (const manifest of [manifest2425, manifest2426]) {
  const release = {
    tag_name: manifest.tag, html_url: manifest.releaseUrl,
    assets: manifest.profiles.flatMap(profile => Object.values(profile.files).map(file => ({
      name: file.name, browser_download_url: file.url, digest: "sha256:" + file.sha256, size: file.size
    })))
  };
  // Pages syncs the published manifest before building. Check an upgrade
  // with the last public board map as well as the new offline catalog.
  assert.throws(() => picker.buildBootloaderCatalog(manifest2425, {...release, draft: true}), /stable/);
  const count = manifest === manifest2426 ? 32 : 23;
  for (const [catalog, expectedCount] of [[picker.buildBootloaderCatalog(manifest), count],
                                         [picker.buildBootloaderCatalog(manifest, release), count],
                                         [picker.buildBootloaderCatalog(manifest2425, release), 23]]) {
    assert.strictEqual(catalog.profiles.length, expectedCount);
    const known = expectedCount === 23 ? manifest2425 : manifest;
    for (const profile of known.profiles) {
      const expected = manifest.profiles.find(p => p.id === profile.id);
      const actual = catalog.profiles.find(profile => profile.id === expected.id);
      assert.deepStrictEqual(actual.files, expected.files, expected.id);
    }
    const rak = picker.bootloaderForHardware(catalog, "RAK_3401", "nrf52");
    assert(rak.files.bootloaderZip.url.endsWith("/wiscore_rak3401_auto_bootloader-" + manifest.tag + "-bl.zip"));
    assert(rak.files.zip.url.endsWith("_s140_6.1.1.zip"));
  }
  // The legacy 2.4.12 snapshot predates X1. Never invent its board mapping.
  if (bootloaderManifest.version === "2.4.12") {
    const legacy = picker.buildBootloaderCatalog(bootloaderManifest, release);
    assert.strictEqual(picker.bootloaderForHardware(legacy, "MeshTracker_X1", "nrf52"), null);
    assert.strictEqual(picker.bootloaderForHardware(legacy, "RAK_3401", "nrf52").id, "wiscore_rak3401_auto");
  }
  const missingDfu = structuredClone(manifest);
  delete missingDfu.profiles.find(p => p.id === "wiscore_rak3401_auto").files.bootloaderZip;
  assert.strictEqual(picker.bootloaderForHardware(picker.buildBootloaderCatalog(missingDfu), "RAK_3401", "nrf52"), null);
}

const catalog2426 = picker.buildBootloaderCatalog(manifest2426);
for (const profile of manifest2426.profiles) {
  for (const hardware of profile.meshcoreHardware) {
    assert.strictEqual(picker.bootloaderForHardware(catalog2426, hardware, "nrf52").id, profile.id);
    assert.strictEqual(picker.unavailableBootloaderForHardware(catalog2426, hardware, "nrf52"), null);
  }
}
assert.strictEqual(picker.bootloaderForHardware(catalog2426, "muzi_base", "nrf52").id, "muzi_base");
for (const hardware of ["wio_wm1110", "ThinkNode_M4", "ThinkNode_M8"]) {
  assert.strictEqual(picker.bootloaderForHardware(catalog2426, hardware, "nrf52"), null);
  const excluded = picker.unavailableBootloaderForHardware(catalog2426, hardware, "nrf52");
  assert.strictEqual(excluded.qualification.status, hardware === "wio_wm1110" ? "swd-only" : "source-pending");
}

assert.strictEqual(bootloaderCatalog.profiles.length, 23);
for (const profile of bootloaderCatalog.profiles) {
  for (const hardware of profile.meshcoreHardware) {
    assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, hardware, "nrf52").id, profile.id);
    assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, hardware, "esp32"), null);
    assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, hardware, "rp2040"), null);
  }
}
assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "Heltec_t096", "nrf52").id, "heltec_t096");
assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "Heltec_t114", "nrf52").id, "heltec_t114");
assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "Heltec_tower_v2_sdcard", "nrf52").storage, "sd");
assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "Heltec_tower_v2", "nrf52"), null);
assert(picker.unavailableBootloaderForHardware(bootloaderCatalog, "Heltec_tower_v2", "nrf52").reason.includes("one-time local installation"));
assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "RAK_3401", "nrf52").storage, "adaptive");
assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "RAK_4631", "nrf52").id, "wiscore_rak4631_auto");
assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "ThinkNode_M8", "nrf52"), null);
assert.strictEqual(picker.unavailableBootloaderForHardware(
  picker.buildBootloaderCatalog(manifest2425), "muzi_base", "nrf52").id, "muzi_base");
for (const [hardware, name] of Object.entries({
  "LilyGo_T-Echo_Card": "LTECARD_DFU", LilyGo_T_Impulse_Plus: "LTIMP_DFU",
  GAT562_Mesh_Watch13: "GATW13_DFU", Meshtiny: "MT001_DFU",
  muzi_base: "MUZIB_DFU", Nano_G2_Ultra: "NANOG2_DFU", ThinkNode_M8: "TNM8_DFU",
})) {
  const target = hardware + "_repeater-full";
  const profile = {...picker.parseTargetProfile(target), ota: "lora-receiver",
    controls: {platform: "NRF52_PLATFORM", updateRequirements: {lora: {storage: "external_qspi"}}}};
  assert(picker.boardNotes(profile).some(note => note.includes(name)), hardware);
  assert(!picker.boardNotes({...profile, controls: {}}).some(note => note.includes(name)));
}
for (const [hardware, name] of Object.entries({
  Heltec_mesh_solar: "SOLARINT_DFU", heltec_meshpocket_v2: "MESH_PKT_V2_OTA",
  heltec_rc52: "RC52_DFU", heltec_rc52_without_display: "RC52_DFU",
})) {
  const target = hardware + "_room_server_lora_ota_no_external_sensors-reduced";
  const profile = {...picker.parseTargetProfile(target), ota: "lora-receiver",
    controls: {platform: "NRF52_PLATFORM", updateRequirements: {lora: {storage: "internal_flash_and_retained_ram"}}}};
  assert(picker.boardNotes(profile).some(note => note.includes(name) && note.includes("S140")), hardware);
  assert(!picker.boardNotes({...profile, controls: {}}).some(note => note.includes(name)));
}
{
  assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, "ThinkNode_M4", "nrf52"), null);
  const lora = {storage: "internal_flash_and_retained_ram", s140_recovery: "MOTARL01"};
  const m4 = {...picker.parseTargetProfile("ThinkNode_M4_repeater_lora_ota_no_external_sensors-full"),
    ota: "lora-receiver", controls: {platform: "NRF52_PLATFORM", updateRequirements: {lora}}};
  assert(picker.boardNotes(m4).some(note => note.includes("TNM4_DFU") && note.includes("compile-only")));
  delete lora.s140_recovery;
  assert(!picker.boardNotes(m4).some(note => note.includes("TNM4_DFU")));
}
// An RF-module choice changes application identity, while keeping the exact
// MCU/flash bootloader. Keep the picker and embedded-resource aliases aligned.
const m33BootloaderHardware = {
  ProMicro_m33s: "ProMicro",
  ProMicro_400m33s: "ProMicro",
  Xiao_nrf52_m33s: "Xiao_nrf52",
  Xiao_nrf52_400m33s: "Xiao_nrf52",
  ikoka_handheld_nrf_e22_33dbm: "Xiao_nrf52",
  ikoka_handheld_nrf_e22_33dbm_096: "Xiao_nrf52",
  ikoka_handheld_nrf_e22_400m33s: "Xiao_nrf52",
  ikoka_handheld_nrf_e22_400m33s_096: "Xiao_nrf52",
  ikoka_nano_nrf_400m33s: "Xiao_nrf52",
  ikoka_stick_nrf_400m33s: "Xiao_nrf52",
  solarxiao_400M33S: "Xiao_nrf52",
};
for (const [hardware, bootHardware] of Object.entries(m33BootloaderHardware)) {
  const expected = picker.bootloaderForHardware(bootloaderCatalog, bootHardware, "nrf52");
  assert(expected, bootHardware);
  assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, hardware, "nrf52").id,
    expected.id, hardware);
  assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, hardware, "esp32"), null);
}
const nrf52Hardware = require("./fixtures/firmware_picker_nrf52_1_17_1_7.json").hardware;
assert.strictEqual(nrf52Hardware.length, 53);
let mappedNrf52 = 0;
for (const hardware of nrf52Hardware) {
  const download = picker.bootloaderForHardware(bootloaderCatalog, hardware, "nrf52");
  const unavailable = picker.unavailableBootloaderForHardware(bootloaderCatalog, hardware, "nrf52");
  assert.strictEqual(Number(!!download) + Number(!!unavailable), 1, hardware + " needs an explicit coverage decision");
  if (download) mappedNrf52++;
  else {
    assert(unavailable.reason.length > 20);
    assert.strictEqual(unavailable.files, undefined);
  }
  assert.strictEqual(picker.unavailableBootloaderForHardware(bootloaderCatalog, hardware, "esp32"), null);
}
assert.strictEqual(mappedNrf52, 38);
for (const hardware of nrf52Hardware.filter(h => /^(ikoka_|solarxiao_)/.test(h))) {
  assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, hardware, "nrf52").id, "xiao_nrf52840_ble");
}
for (const hardware of ["WioTrackerL1-1W", "WioTrackerL1Eink"]) {
  assert.strictEqual(picker.bootloaderForHardware(bootloaderCatalog, hardware, "nrf52").id, "wio_tracker_l1");
}
assert(picker.unavailableBootloaderForHardware(bootloaderCatalog, "GAT562_Mesh_Watch13", "nrf52").reason.includes("vibration motor"));
assert(picker.unavailableBootloaderForHardware(bootloaderCatalog, "wio_wm1110", "nrf52").reason.includes("not proven native-USB UF2"));
const nextBootloaderTag = "v0.11.0-OTAFIX2.4.13";
const nextBootloaderRelease = {
  tag_name: nextBootloaderTag, draft: false, prerelease: false,
  html_url: "https://github.com/" + bootloaderManifest.repository + "/releases/tag/" + nextBootloaderTag,
  assets: bootloaderManifest.profiles.flatMap(function (profile) {
    return Object.values(profile.files).map(function (file) {
      return { name: file.name.replace(bootloaderManifest.tag, nextBootloaderTag),
        browser_download_url: file.url.replaceAll(bootloaderManifest.tag, nextBootloaderTag),
        size: file.size, digest: "sha256:" + file.sha256 };
    });
  }),
};
const nextBootloaderCatalog = picker.buildBootloaderCatalog(bootloaderManifest, nextBootloaderRelease);
assert.strictEqual(nextBootloaderCatalog.version, "2.4.13");
assert(picker.bootloaderForHardware(nextBootloaderCatalog, "t1000e", "nrf52").files.uf2.url.includes(nextBootloaderTag));
const ambiguousBootloader = structuredClone(nextBootloaderRelease);
ambiguousBootloader.assets.push(ambiguousBootloader.assets.find(a => a.name.startsWith("update-heltec_t096_")));
assert.strictEqual(picker.bootloaderForHardware(picker.buildBootloaderCatalog(bootloaderManifest, ambiguousBootloader), "Heltec_t096", "nrf52"), null);
const badBootloader = structuredClone(nextBootloaderRelease);
badBootloader.assets.find(a => a.name.startsWith("update-heltec_t096_")).browser_download_url = "https://example.com/wrong.uf2";
assert.strictEqual(picker.bootloaderForHardware(picker.buildBootloaderCatalog(bootloaderManifest, badBootloader), "Heltec_t096", "nrf52"), null);
const ambiguousMapping = structuredClone(bootloaderManifest);
ambiguousMapping.profiles[1].meshcoreHardware.push(ambiguousMapping.profiles[0].meshcoreHardware[0]);
assert.throws(() => picker.buildBootloaderCatalog(ambiguousMapping), /Ambiguous bootloader hardware/);
const shadowedMapping = structuredClone(bootloaderManifest);
shadowedMapping.unavailableProfiles[0].meshcoreHardware.push("ikoka_stick_nrf_33dbm");
assert.throws(() => picker.buildBootloaderCatalog(shadowedMapping), /Ambiguous bootloader hardware/);
assert.throws(() => picker.buildBootloaderCatalog(bootloaderManifest, Object.assign({}, nextBootloaderRelease, {prerelease: true})), /stable OTAFIX/);
console.log("exact bootloader downloads, storage variants, chip gating, latest version and unsafe catalog rejection passed");

const family = "v2.0.0-dev-abcd1234";

function asset(name, size) {
  return {
    name: name,
    browser_download_url:
      "https://github.com/mikecarper/MeshCore/releases/download/test/" + name,
    size: size || 1000000,
  };
}

function release(tag, publishedAt, assets, extra) {
  return Object.assign({
    name: tag,
    tag_name: tag,
    html_url: "https://github.com/mikecarper/MeshCore/releases/tag/" + tag,
    published_at: publishedAt,
    prerelease: true,
    draft: false,
    assets: assets,
  }, extra || {});
}

const releases = [
  release(family, "2026-08-23T12:00:06Z", [
    asset("Station_G2_companion_radio_full-" + family + "-merged.bin"),
    asset("Station_G2_companion_radio_full-" + family + ".bin"),
    asset("Station_G2_logging_repeater-" + family + "-merged.bin"),
    asset("Station_G2_logging_repeater-" + family + ".bin"),
    asset("Station_G3_ESP32_repeater-" + family + "-merged.bin"),
    asset("Station_G3_ESP32_repeater-" + family + ".bin"),
    asset("Station_G3_ESP32_logging_repeater-" + family + "-merged.bin"),
    asset("Station_G3_ESP32_logging_repeater-" + family + ".bin"),
    asset("Heltec_t096_companion_radio_ble_ps_femon-" + family + ".uf2"),
    asset("Heltec_t096_companion_radio_ble_ps_femon-" + family + ".zip"),
    asset("RAK_4631_companion_radio_full-" + family + ".uf2"),
    asset("RAK_4631_companion_radio_full-" + family + ".zip"),
    asset("RAK_4631_companion_radio_usb-logging-" + family + ".uf2"),
    asset("RAK_4631_companion_radio_usb-logging-" + family + ".zip"),
    asset(
      "heltec_v4_2_v4_3_companion_radio_full_femon-" + family +
        "-merged.bin"
    ),
    asset(
      "heltec_v4_2_v4_3_companion_radio_full_femon-" + family + ".bin"
    ),
    asset("heltec_v4_companion_radio_usb-" + family + "-merged.bin"),
    asset("heltec_v4_companion_radio_usb-" + family + ".bin"),
    asset("heltec_v4_companion_radio_ble-" + family + "-merged.bin"),
    asset("heltec_v4_companion_radio_ble-" + family + ".bin"),
    asset(
      "heltec_v4_companion_radio_wifi_femon-" + family + "-merged.bin"
    ),
    asset("heltec_v4_companion_radio_wifi_femon-" + family + ".bin"),
  ]),
  release("repeater-room-" + family, "2026-08-23T12:00:05Z", [
    asset("Station_G2_repeater-" + family + "-deadbee-merged.bin"),
    asset("Station_G2_repeater-" + family + "-deadbee.bin"),
    asset("Station_G2_repeater-" + family + "-merged.bin"),
    asset("Station_G2_repeater-" + family + ".bin"),
    asset("solarxiao_33S_repeater-ota-" + family + ".uf2"),
    asset("solarxiao_33S_repeater-ota-" + family + ".zip"),
    asset("wio-e5-repeater_bridge_rs232-" + family + ".hex"),
  ]),
  release("utility-" + family, "2026-08-23T12:00:04Z", [
    asset("RAK_4631_sensor-" + family + ".uf2"),
    asset("RAK_4631_sensor-" + family + ".zip"),
  ]),
  release("logging-" + family, "2026-08-23T12:00:03Z", [
    asset("ProMicro_terminal_chat-logging-" + family + ".uf2"),
    asset("ProMicro_terminal_chat-logging-" + family + ".zip"),
  ]),
  release("lora-ota-" + family, "2026-08-23T12:00:02Z", [
    asset(
      "Station_G2_repeater_lora_ota_no_external_sensors-ota-" +
        family + "-merged.bin"
    ),
    asset(
      "Station_G2_repeater_lora_ota_no_external_sensors-ota-" +
        family + ".bin"
    ),
    asset(
      "solarxiao_33S_repeater_lora_ota_no_external_sensors-ota-" +
        family + ".uf2"
    ),
    asset(
      "solarxiao_33S_repeater_lora_ota_no_external_sensors-ota-" +
        family + ".zip"
    ),
  ]),
  release("full-profiles-" + family, "2026-08-23T12:00:01Z", [
    asset(
      "Generic_ESPNOW_repeatr-full-logging-ota-" + family + "-merged.bin"
    ),
    asset("Generic_ESPNOW_repeatr-full-logging-ota-" + family + ".bin"),
    asset(
      "Station_G2_repeater_observer_mqtt-full-usb-wifi-ota-" +
        family + "-merged.bin"
    ),
    asset(
      "Station_G2_repeater_observer_mqtt-full-usb-wifi-ota-" + family + ".bin"
    ),
  ]),
  release(
    "nrf52-mota-v1.0.0-to-" + family,
    "2026-08-23T12:00:07Z",
    [asset("Unrelated_repeater-" + family + ".uf2")]
  ),
  release("v1.9.9", "2026-08-20T12:00:00Z", [], {
    prerelease: false,
  }),
];

const releaseSet = picker.selectReleaseSet(releases);
assert.strictEqual(releaseSet.familyTag, family);
assert.strictEqual(releaseSet.releases.length, 6);
assert(!releaseSet.releases.some(function (item) {
  return item.tag_name.startsWith("nrf52-mota-");
}));

// Numbered pages are emitted when a category exceeds the asset limit.
// Include them only for the exact family and known category names.
const chunkTags = ["companion-2-", "lora-ota-2-", "full-profiles-10-"];
const chunkedReleases = releases.concat(chunkTags.map(function (prefix, index) {
  return release(prefix + family, "2026-08-23T12:00:00Z", [
    asset("Extra" + index + "_repeater-" + family + ".uf2")
  ]);
}));
for (const prefix of ["companion-1-", "lora-ota-0-", "lora-ota-02-", "unknown-2-"]) {
  chunkedReleases.push(release(prefix + family, "2026-08-23T12:00:00Z", []));
}
chunkedReleases.push(release("lora-ota-2-" + family + "-other", "2026-08-23T12:00:00Z", []));
chunkedReleases.push(release("lora-ota-3-" + family, "2026-08-23T12:00:00Z", [], { draft: true }));
const chunkedSet = picker.selectReleaseSet(chunkedReleases);
assert.strictEqual(chunkedSet.releases.length, releaseSet.releases.length + chunkTags.length);
for (const prefix of chunkTags) assert(chunkedSet.releases.some(r => r.tag_name === prefix + family));
const chunkedCatalog = picker.buildCatalog(chunkedReleases);
for (let index = 0; index < chunkTags.length; ++index) {
  assert(chunkedCatalog.profiles.some(p => p.target === "Extra" + index + "_repeater"));
}

const catalog = picker.buildCatalog(releases);
assert.strictEqual(catalog.releaseSet.familyTag, family);
assert.strictEqual(catalog.profiles.length, 12);
assert.strictEqual(catalog.rows.length, 41);

function profile(target) {
  const found = catalog.profiles.find(function (item) {
    return item.target === target;
  });
  assert(found, "missing profile " + target);
  return found;
}

const companionFull = profile("Station_G2_companion_radio_full");
assert.strictEqual(companionFull.hardware, "Station_G2");
assert.strictEqual(companionFull.role, "companion");
assert.strictEqual(companionFull.mode, "full");
assert.strictEqual(companionFull.logging, "usb-runtime");
assert.deepStrictEqual(companionFull.loggingModes, ["none", "usb"]);
assert.strictEqual(companionFull.dedicatedUsbLogging, false);
assert.strictEqual(companionFull.ota, "lora-source");
assert.strictEqual(companionFull.feature, "full");
assert.strictEqual(companionFull.variant, "default");

const rakFull = profile("RAK_4631_companion_radio_full");
assert.strictEqual(rakFull.logging, "usb-runtime");
assert.deepStrictEqual(rakFull.loggingModes, ["none", "usb"]);
assert.strictEqual(rakFull.dedicatedUsbLogging, true);
assert(!catalog.profiles.some(function (item) {
  return item.target === "RAK_4631_companion_radio_usb-logging";
}));
assert(catalog.rows.some(function (item) {
  return item.target === "RAK_4631_companion_radio_usb-logging";
}));

const rakSensor = profile("RAK_4631_sensor");
assert.strictEqual(rakSensor.logging, "usb-runtime");
assert.deepStrictEqual(rakSensor.loggingModes, ["none", "usb"]);

const standardBesideFull = picker.applyMergedStandardUsbLoggingCapabilities([
  Object.assign(picker.parseTargetProfile("Example_repeater"), {
    hardware: "Example",
    role: "repeater",
    variant: "default",
    feature: "standard",
    logging: "none",
    ota: "none",
  }),
  Object.assign(picker.parseTargetProfile("Example_repeater-full-logging-ota"), {
    hardware: "Example",
    role: "repeater",
    variant: "default",
    feature: "full",
    logging: "usb",
    ota: "lora-receiver",
  }),
]);
assert.strictEqual(standardBesideFull[0].logging, "usb-runtime");
assert.deepStrictEqual(standardBesideFull[0].loggingModes, ["none", "usb"]);

const v4Full = profile("heltec_v4_2_v4_3_companion_radio_full_femon");
assert.strictEqual(v4Full.logging, "usb-runtime");
assert.deepStrictEqual(v4Full.loggingModes, ["none", "usb"]);
assert.strictEqual(v4Full.dedicatedUsbLogging, false);
["usb", "ble", "wifi"].forEach(function (mode) {
  assert(!catalog.profiles.some(function (item) {
    return item.hardware === "heltec_v4" && item.role === "companion" &&
      item.mode === mode;
  }));
});

["RAK_3112", "heltec_rc32", "heltec_rc32_without_display"].forEach(
  function (hardware) {
    const candidates = ["full", "usb", "ble", "wifi"].map(function (mode) {
      return Object.assign(
        picker.parseTargetProfile(
          hardware + "_companion_radio_" + mode
        ),
        { installKinds: ["bin"] }
      );
    });
    const classified = picker.applyFullCompanionCapabilities(candidates);
    assert.strictEqual(classified[0].logging, "usb-runtime");
    assert.deepStrictEqual(classified[0].loggingModes, ["none", "usb"]);
    assert.strictEqual(classified[0].dedicatedUsbLogging, false);
    assert.deepStrictEqual(
      picker.omitTransportsReplacedByFull(classified).map(function (item) {
        return item.target;
      }),
      [hardware + "_companion_radio_full"]
    );
  }
);

const combinedUsbBle = [
  picker.parseTargetProfile("Heltec_E290_companion_usb"),
  picker.parseTargetProfile("Heltec_E290_companion_ble"),
  picker.parseTargetProfile("Heltec_E290_companion_usb_ble"),
];
combinedUsbBle.forEach(function (item) {
  item.installKinds = ["bin"];
});
assert.strictEqual(combinedUsbBle[2].mode, "usb-ble");
assert.strictEqual(combinedUsbBle[2].variant, "default");
assert.deepStrictEqual(
  picker.omitTransportsReplacedByFull(combinedUsbBle).map(function (item) {
    return item.target;
  }),
  ["Heltec_E290_companion_usb_ble"]
);

const fullWithWiredTransports = [
  "ThinkNode_M7_companion_radio_full",
  "ThinkNode_M7_companion_radio_usb",
  "ThinkNode_M7_companion_radio_ble",
  "ThinkNode_M7_companion_radio_wifi",
  "ThinkNode_M7_companion_radio_serial",
  "ThinkNode_M7_companion_radio_ethernet",
  "ThinkNode_M7_terminal_chat",
].map(function (target) {
  return Object.assign(picker.parseTargetProfile(target), {
    installKinds: ["bin"],
  });
});
assert.deepStrictEqual(
  picker.omitTransportsReplacedByFull(fullWithWiredTransports).map(
    function (item) { return item.target; }
  ),
  ["ThinkNode_M7_companion_radio_full"]
);

const terminalWithUsb = [
  "PicoW_terminal_chat",
  "PicoW_companion_radio_usb",
].map(function (target) {
  return Object.assign(picker.parseTargetProfile(target), {
    installKinds: ["uf2"],
  });
});
assert.deepStrictEqual(
  picker.omitTransportsReplacedByFull(terminalWithUsb).map(
    function (item) { return item.target; }
  ),
  ["PicoW_companion_radio_usb"]
);

const companionBle = picker.parseTargetProfile(
  "Heltec_t096_companion_radio_ble_ps_femon"
);
assert.strictEqual(companionBle.hardware, "Heltec_t096");
assert.strictEqual(companionBle.mode, "ble");
assert.strictEqual(companionBle.variant, "default");
assert(!catalog.profiles.some(function (item) {
  return item.target === "Heltec_t096_companion_radio_ble_ps_femon";
}));
assert(catalog.rows.some(function (item) {
  return item.target === "Heltec_t096_companion_radio_ble_ps_femon";
}));

const fullWifiLogging = picker.parseTargetProfile(
  "Heltec_v2_companion_radio_wifi-full-logging"
);
assert.strictEqual(fullWifiLogging.mode, "wifi");
assert.strictEqual(fullWifiLogging.logging, "usb");
assert.strictEqual(fullWifiLogging.feature, "full");
assert.strictEqual(fullWifiLogging.variant, "default");

const fullUsbLogging = picker.parseTargetProfile(
  "Meshadventurer_sx1262_companion_radio_usb-full-logging"
);
assert.strictEqual(fullUsbLogging.mode, "usb");
assert.strictEqual(fullUsbLogging.variant, "default");

const partitionExpander = picker.parseTargetProfile(
  "Xiao_S3_WIO_partition_expander"
);
assert.strictEqual(partitionExpander.role, "partition-expander");
assert.strictEqual(partitionExpander.hardware, "Xiao_S3_WIO");
assert.strictEqual(partitionExpander.explicitOta, "lora-receiver");
assert.strictEqual(picker.ROLE_LABELS[partitionExpander.role],
  "Partition Expander");
assert(picker.installSteps(partitionExpander, "bin").some(function (step) {
  return step.includes("temporary bridge");
}));

const heltecV4Full = picker.parseTargetProfile(
  "heltec_v4_2_v4_3_companion_radio_full_femon"
);
assert.strictEqual(heltecV4Full.target,
  "heltec_v4_2_v4_3_companion_radio_full_femon");
assert.strictEqual(heltecV4Full.hardware, "heltec_v4");
assert.strictEqual(heltecV4Full.mode, "full");
assert.strictEqual(heltecV4Full.variant, "default");
assert.strictEqual(
  picker.canonicalHardware("heltec_v4_2_v4_3"),
  "heltec_v4"
);
assert.strictEqual(
  picker.canonicalHardware("heltec_v4_3_tft"),
  "heltec_v4_3_tft"
);
assert.strictEqual(
  picker.canonicalHardware("heltec_v4_3_expansionkit_tft"),
  "heltec_v4_3_expansionkit_tft"
);

const heltecV4FemOff = picker.parseTargetProfile(
  "heltec_v4_3_companion_radio_ble_femoff"
);
assert.strictEqual(heltecV4FemOff.hardware, "heltec_v4_3");
assert.strictEqual(heltecV4FemOff.variant, "default");

const heltecV4TftFemOff = picker.parseTargetProfile(
  "heltec_v4_3_tft_companion_radio_wifi_femoff"
);
assert.strictEqual(heltecV4TftFemOff.hardware, "heltec_v4_3_tft");
assert.strictEqual(heltecV4TftFemOff.variant, "default");

const directWifiMqtt = picker.parseTargetProfile(
  "Heltec_v3_companion_radio_wifi_mqtt"
);
assert.strictEqual(directWifiMqtt.mode, "wifi");
assert.strictEqual(directWifiMqtt.logging, "wifi");
assert.deepStrictEqual(directWifiMqtt.loggingModes, ["wifi"]);
assert.strictEqual(directWifiMqtt.variant, "default");

const consolidatedV3 = [
  "Heltec_v3_companion_radio_full",
  "Heltec_v3_companion_radio_wifi_mqtt",
].map(function (target) {
  return Object.assign(picker.parseTargetProfile(target), {
    installKinds: ["bin", "merged-bin"],
  });
});
picker.applyFullCompanionCapabilities(consolidatedV3);
assert.deepStrictEqual(
  consolidatedV3[0].loggingModes,
  ["none", "usb"]
);
assert(!picker.profileMatches(consolidatedV3[0], { logging: "wifi" }));
assert.deepStrictEqual(
  picker.omitTransportsReplacedByFull(consolidatedV3).map(function (item) {
    return item.target;
  }),
  ["Heltec_v3_companion_radio_full"]
);

const consolidatedV4 = [
  "heltec_v4_2_v4_3_companion_radio_full_femon",
  "heltec_v4_companion_radio_wifi_mqtt_femon",
  "heltec_v4_3_companion_radio_wifi_mqtt_femoff",
].map(function (target) {
  return Object.assign(picker.parseTargetProfile(target), {
    installKinds: ["bin", "merged-bin"],
  });
});
picker.applyFullCompanionCapabilities(consolidatedV4);
assert.deepStrictEqual(
  picker.omitTransportsReplacedByFull(consolidatedV4).map(function (item) {
    return item.target;
  }),
  ["heltec_v4_2_v4_3_companion_radio_full_femon"]
);

const consolidatedSenseCap = [
  "SenseCapIndicator-LoRa_companion_radio_full",
  "SenseCapIndicator-LoRa_comp_radio_usb_wifi",
].map(function (target) {
  return Object.assign(picker.parseTargetProfile(target), {
    installKinds: ["bin", "merged-bin"],
  });
});
assert.strictEqual(consolidatedSenseCap[1].variant, "default");
picker.applyFullCompanionCapabilities(consolidatedSenseCap);
assert.deepStrictEqual(
  picker.omitTransportsReplacedByFull(consolidatedSenseCap).map(
    function (item) { return item.target; }
  ),
  ["SenseCapIndicator-LoRa_companion_radio_full"]
);

const nrfUf2OnlyFull = Object.assign(
  picker.parseTargetProfile("RAK_4631_companion_radio_full"),
  { installKinds: ["uf2"] }
);
picker.applyFullCompanionCapabilities([nrfUf2OnlyFull]);
assert.strictEqual(nrfUf2OnlyFull.dedicatedUsbLogging, true);
assert.strictEqual(nrfUf2OnlyFull.logging, "usb-runtime");

// WM1110's wired companion is a single USB-UART bridge. DFU packaging and
// absent/stale release controls must never advertise a second CDC interface.
for (const kinds of [["zip", "uf2"], ["zip"], ["uf2"], ["bin"]]) {
  const wm1110 = Object.assign(picker.parseTargetProfile("wio_wm1110_companion_radio_full"),
    {installKinds: kinds});
  picker.applyFullCompanionCapabilities([wm1110]);
  assert.strictEqual(wm1110.dedicatedUsbLogging, false);
  assert(!picker.installSteps(wm1110, kinds[0]).join("\n").includes("interface 02"));
}
for (const dedicated of [undefined, false, true]) {
  const wmSource = "abcd1234" + "0".repeat(32), wmTarget = "wio_wm1110_companion_radio_full";
  const wmReleases = [release(family, "2026-08-23T12:00:00Z",
    [asset(wmTarget + "-" + family + ".zip"), asset(wmTarget + "-" + family + ".uf2")])];
  const wmControls = {familyTag: family, source: wmSource, profiles: {[wmTarget]: {
    platform: "NRF52_PLATFORM", dedicatedUsbLogging: dedicated,
    dedicatedUsbLoggingSource: wmSource,
    wm1110CombinedCompanion: true, wm1110CombinedCompanionSource: wmSource,
  }}};
  const wmProfile = picker.buildCatalog(wmReleases, wmControls).profiles[0];
  assert.strictEqual(wmProfile.dedicatedUsbLogging, false);
  const wmDirections = picker.installSteps(wmProfile, "zip").join("\n");
  assert(!wmDirections.includes("interface 02"));
  assert(wmDirections.includes("starts in its ASCII terminal"));
}

const g2RxBoosted = picker.parseTargetProfile(
  "Station_G2_logging_repeater"
);
assert.strictEqual(g2RxBoosted.sourceHardware, "Station_G2_logging");
assert.strictEqual(g2RxBoosted.hardware, "Station_G2");
assert.strictEqual(g2RxBoosted.variant, "rx-boosted");
assert.strictEqual(
  picker.humanizeVariant(g2RxBoosted.variant),
  "RX Boosted"
);
assert(!catalog.profiles.some(function (item) {
  return item.target === "Station_G2_logging_repeater";
}));
assert(catalog.rows.some(function (item) {
  return item.target === "Station_G2_logging_repeater";
}));

const g3Standard = profile("Station_G3_ESP32_repeater");
assert.strictEqual(g3Standard.hardware, "Station_G3_ESP32");
assert(!catalog.profiles.some(function (item) {
  return item.target === "Station_G3_ESP32_logging_repeater";
}));
assert(catalog.rows.some(function (item) {
  return item.target === "Station_G3_ESP32_logging_repeater";
}));

assert.deepStrictEqual(
  picker.omitNrf52TransportsReplacedByFull([
    {
      target: "RAK_4631_companion_radio_full",
      hardware: "RAK_4631",
      variant: "default",
      role: "companion",
      mode: "full",
      logging: "none",
      installKinds: ["zip", "uf2"],
    },
    {
      target: "RAK_4631_companion_radio_usb",
      hardware: "RAK_4631",
      variant: "default",
      role: "companion",
      mode: "usb",
      logging: "none",
      installKinds: ["zip", "uf2"],
    },
    {
      target: "RAK_4631_companion_radio_ble",
      hardware: "RAK_4631",
      variant: "default",
      role: "companion",
      mode: "ble",
      logging: "none",
      installKinds: ["zip", "uf2"],
    },
    {
      target: "RAK_4631_companion_radio_usb-logging",
      hardware: "RAK_4631",
      variant: "default",
      role: "companion",
      mode: "usb",
      logging: "usb",
      installKinds: ["zip", "uf2"],
    },
  ]).map(function (item) { return item.target; }),
  ["RAK_4631_companion_radio_full"]
);

const standardRepeater = profile("Station_G2_repeater");
assert.strictEqual(standardRepeater.hardwareFamily, "Station_G2");
assert.strictEqual(standardRepeater.role, "repeater");
assert.strictEqual(standardRepeater.logging, "usb-runtime");
assert.deepStrictEqual(standardRepeater.loggingModes, ["none", "usb"]);
assert.strictEqual(standardRepeater.ota, "none");
assert.strictEqual(standardRepeater.mode, "standard");
assert.strictEqual(standardRepeater.feature, "standard");

const mergedLoggingProfiles = picker.applyMergedStandardUsbLoggingCapabilities([
  Object.assign(picker.parseTargetProfile("PicoW_room_server"), {
    ota: "none",
  }),
  Object.assign(picker.parseTargetProfile("PicoW_kiss_modem"), {
    ota: "none",
  }),
]);
assert.strictEqual(mergedLoggingProfiles[0].logging, "usb-runtime");
assert.deepStrictEqual(mergedLoggingProfiles[0].loggingModes, ["none", "usb"]);
assert.strictEqual(mergedLoggingProfiles[1].logging, "none");
assert.strictEqual(
  picker.canonicalAsset(standardRepeater.files, "merged-bin").name,
  "Station_G2_repeater-" + family + "-merged.bin"
);
assert.strictEqual(picker.CANDIDATE_RESULT_LIMIT, 5);
assert(picker.shouldShowCandidateResults(new Array(5).fill(standardRepeater)));
assert(!picker.shouldShowCandidateResults(new Array(6).fill(standardRepeater)));
assert.deepStrictEqual(
  picker.resolveProfileAssets([standardRepeater], "merged-bin").map(
    function (entry) {
      return [entry.profile.target, entry.asset.name, entry.installKind];
    }
  ),
  [[
    "Station_G2_repeater",
    "Station_G2_repeater-" + family + "-merged.bin",
    "merged-bin",
  ]]
);
assert.deepStrictEqual(
  picker.resolveProfileAssets([standardRepeater], "").map(function (entry) {
    return entry.installKind;
  }),
  ["bin", "merged-bin"]
);

const fullLogging = profile("Generic_ESPNOW_repeatr-full-logging");
assert.strictEqual(fullLogging.logging, "usb-runtime");
assert.deepStrictEqual(fullLogging.loggingModes, ["none", "usb"]);
assert.strictEqual(fullLogging.ota, "lora-receiver");
assert.strictEqual(fullLogging.feature, "full");
assert.strictEqual(fullLogging.variant, "default");

const mqtt = profile("Station_G2_repeater_observer_mqtt-full-usb-wifi");
assert.strictEqual(mqtt.logging, "runtime");
assert.deepStrictEqual(mqtt.loggingModes, ["none", "usb", "wifi", "both"]);
assert.strictEqual(mqtt.mode, "standard");
assert.strictEqual(mqtt.ota, "lora-receiver");
assert.strictEqual(mqtt.variant, "default");
assert.strictEqual(
  picker.parseTargetProfile("Station_G2_repeater_observer_mqtt").mode,
  "standard"
);
assert.strictEqual(
  picker.MODE_LABELS.standard,
  "Standard / no separate bridge"
);
assert(!Object.prototype.hasOwnProperty.call(picker.MODE_LABELS, "mqtt"));
assert(!picker.uniqueValues(catalog.profiles, "mode").includes("mqtt"));
assert(picker.profileMatchesFacets(mqtt, {
  role: "repeater",
  logging: "wifi",
  ota: "lora-receiver",
  mode: "standard",
  feature: "full",
}));

// Phase one of the same-partition ESP32 migration keeps the legacy observer
// artifact downloadable for its distinct deployed mOTA identity, but offers
// the ordinary target's exact-identity Full successor in the picker. An
// unmatched observer profile remains visible.
const observerMigrationCatalog = picker.buildCatalog([
  release(family, "2026-09-18T12:00:00Z", [
    asset("Heltec_v3_repeater-full-usb-wifi-ota-" + family + ".bin"),
    asset(
      "Heltec_v3_repeater_observer_mqtt-full-usb-wifi-ota-" +
        family + ".bin"
    ),
    asset(
      "Heltec_v3_room_server_observer_mqtt-full-usb-wifi-ota-" +
        family + ".bin"
    ),
  ]),
]);
assert.strictEqual(observerMigrationCatalog.rows.length, 3);
assert.deepStrictEqual(
  observerMigrationCatalog.profiles.map(function (item) { return item.target; }),
  [
    "Heltec_v3_repeater-full-usb-wifi",
    "Heltec_v3_room_server_observer_mqtt-full-usb-wifi",
  ]
);

const fullCompanionSteps = picker.installSteps(v4Full, "merged-bin");
assert(fullCompanionSteps.some(step => step.includes("pairings even without a separate erase")));
assert(picker.installSteps(v4Full, "bin").some(step =>
  step.includes("pairings when the Bluetooth stack and storage layout stay the same")));
assert(fullCompanionSteps.some(function (step) {
  return step.includes("usb.logging");
}));
assert(!fullCompanionSteps.some(function (step) {
  return step.includes("logging.output");
}));
const observerSteps = picker.installSteps(mqtt, "merged-bin");
assert(observerSteps.some(function (step) {
  return step.includes("logging.output");
}));

const lora = profile(
  "Station_G2_repeater_lora_ota_no_external_sensors"
);
assert.strictEqual(lora.ota, "lora-receiver");
assert.strictEqual(lora.variant, "no-external-sensors");
assert.strictEqual(
  picker.OTA_LABELS["lora-receiver"],
  "Receives LoRa OTA"
);
assert(!Object.prototype.hasOwnProperty.call(
  picker.OTA_LABELS,
  "ota-enabled"
));
assert(!picker.uniqueValues(catalog.profiles, "ota").includes("ota-enabled"));

const solarXiao = profile("solarxiao_33S_repeater");
assert.strictEqual(solarXiao.ota, "lora-receiver");
assert.strictEqual(solarXiao.variant, "default");
assert(!catalog.profiles.some(function (item) {
  return item.target ===
    "solarxiao_33S_repeater_lora_ota_no_external_sensors";
}));
assert(catalog.rows.some(function (item) {
  return item.target ===
    "solarxiao_33S_repeater_lora_ota_no_external_sensors";
}));
assert.deepStrictEqual(
  picker.facetValues(
    catalog.profiles,
    {
      hardware: "solarxiao_33S",
      role: "repeater",
      logging: "none",
    },
    "ota"
  ),
  ["lora-receiver"]
);

const wio = profile("wio-e5-repeater_bridge_rs232");
assert.strictEqual(wio.hardware, "wio-e5");
assert.strictEqual(wio.role, "repeater");
assert.strictEqual(wio.mode, "rs232");

const mergedRs232 = [
  "RAK_4631_repeater",
  "RAK_4631_repeater_bridge_rs232_serial1",
  "RAK_4631_repeater_bridge_rs232_serial2",
].map(function (target) {
  return Object.assign(picker.parseTargetProfile(target), {
    installKinds: ["uf2"],
  });
});
const mergedRs232Visible = picker.applyMergedRak4631RepeaterCapabilities(
  picker.omitTransportsReplacedByFull(mergedRs232)
);
assert.deepStrictEqual(
  mergedRs232Visible.map(function (item) {
    return item.target;
  }),
  ["RAK_4631_repeater"]
);
assert.deepStrictEqual(
  picker.profileFieldValues(mergedRs232Visible[0], "mode"),
  ["standard", "rs232"]
);
assert(picker.profileMatches(
  mergedRs232Visible[0],
  { mode: "standard" },
  ["mode"]
));
assert(picker.profileMatches(
  mergedRs232Visible[0],
  { mode: "rs232" },
  ["mode"]
));

// Exact legacy target rows must stay attached to their own compatibility
// downloads. They disappear only from recommendations when the canonical
// merged image is present; advertising RS232 on that image must not rewrite
// or coalesce the legacy files into the canonical profile.
const rakCompatibilityCatalog = picker.buildCatalog([
  release(family, "2026-08-23T13:00:02Z", []),
  release("repeater-room-" + family, "2026-08-23T13:00:01Z", [
    asset("RAK_4631_repeater-" + family + ".uf2"),
    asset(
      "RAK_4631_repeater_bridge_rs232_serial1-" + family + ".uf2"
    ),
    asset(
      "RAK_4631_repeater_bridge_rs232_serial2-" + family + ".uf2"
    ),
  ]),
  release("lora-ota-" + family, "2026-08-23T13:00:00Z", [
    asset(
      "RAK_4631_repeater_lora_ota_no_external_sensors-ota-" +
        family + ".zip"
    ),
    asset(
      "RAK_4631_repeater_bridge_rs232_serial1_" +
        "lora_ota_no_external_sensors-ota-" + family + ".zip"
    ),
    asset(
      "RAK_4631_repeater_bridge_rs232_serial2_" +
        "lora_ota_no_external_sensors-ota-" + family + ".zip"
    ),
  ]),
]);
const expectedCompatibilityTargets = [
  "RAK_4631_repeater_bridge_rs232_serial1",
  "RAK_4631_repeater_bridge_rs232_serial2",
  "RAK_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors",
  "RAK_4631_repeater_bridge_rs232_serial2_lora_ota_no_external_sensors",
];
expectedCompatibilityTargets.forEach(function (target) {
  assert(rakCompatibilityCatalog.rows.some(function (row) {
    return row.target === target;
  }), "missing exact compatibility row " + target);
  assert(!rakCompatibilityCatalog.profiles.some(function (item) {
    return item.target === target;
  }), "legacy compatibility target was recommended " + target);
});
[
  "RAK_4631_repeater",
  "RAK_4631_repeater_lora_ota_no_external_sensors",
].forEach(function (target) {
  const canonical = rakCompatibilityCatalog.profiles.find(function (item) {
    return item.target === target;
  });
  assert(canonical, "missing canonical RAK4631 profile " + target);
  assert.deepStrictEqual(
    picker.profileFieldValues(canonical, "mode"),
    ["standard", "rs232"]
  );
  assert(canonical.files.every(function (file) {
    return file.target === target;
  }), "legacy compatibility file was mapped to " + target);
});

const constrainedRs232 = [
  "wio-e5_repeater",
  "wio-e5-repeater_bridge_rs232",
].map(function (target) {
  return Object.assign(picker.parseTargetProfile(target), {
    installKinds: ["hex"],
  });
});
assert.strictEqual(
  picker.omitTransportsReplacedByFull(constrainedRs232).length,
  2
);

const matches = catalog.profiles.filter(function (item) {
  return picker.profileMatches(item, {
    hardware: "Station_G2",
    role: "repeater",
    logging: "usb",
  });
});
assert.deepStrictEqual(
  matches.map(function (item) { return item.target; }).sort(),
  [
    "Station_G2_repeater",
    "Station_G2_repeater_observer_mqtt-full-usb-wifi",
  ]
);

assert.deepStrictEqual(
  picker.FACET_FIELDS,
  [
    "chipFamily",
    "hardwareFamily",
    "hardware",
    "role",
    "logging",
    "ota",
    "mode",
    "feature",
    "variant",
    "install",
  ]
);
const hardwareNames = [
  "heltec_v4",
  "heltec_v4_3",
  "heltec_v4_3_tft",
  "heltec_v4_r8",
  "wio-e5",
  "wio-e5-mini",
];
assert.strictEqual(
  picker.hardwareFamilyFor("heltec_v4_3_tft", hardwareNames),
  "heltec_v4"
);
assert.strictEqual(
  picker.hardwareFamilyFor("wio-e5-mini", hardwareNames),
  "wio-e5"
);
assert.strictEqual(
  picker.humanizeHardwareVariant("heltec_v4", "heltec_v4"),
  "Base / standard (V4.2 / V4.3 auto-detect)"
);
assert.strictEqual(
  picker.humanizeHardwareVariant("heltec_v4_3_tft", "heltec_v4"),
  "V4.3 + TFT"
);
const groupedHardwareProfiles = [
  {
    hardwareFamily: "heltec_v4",
    hardware: "heltec_v4",
    installKinds: ["bin"],
  },
  {
    hardwareFamily: "heltec_v4",
    hardware: "heltec_v4_3_tft",
    installKinds: ["bin"],
  },
  {
    hardwareFamily: "wio-e5",
    hardware: "wio-e5",
    installKinds: ["hex"],
  },
];
assert.deepStrictEqual(
  picker.facetValues(
    groupedHardwareProfiles,
    { hardwareFamily: "heltec_v4", hardware: "heltec_v4_3_tft" },
    "hardwareFamily",
    ["hardware"]
  ).sort(),
  ["heltec_v4", "wio-e5"]
);
assert.deepStrictEqual(
  picker.facetValues(
    groupedHardwareProfiles,
    { hardwareFamily: "heltec_v4" },
    "hardware"
  ).sort(),
  ["heltec_v4", "heltec_v4_3_tft"]
);
assert.strictEqual(
  picker.INSTALL_LABELS["merged-bin"],
  "Full install / layout migration (merged .bin)"
);
assert.strictEqual(
  picker.INSTALL_LABELS.bin,
  "Update existing install (.bin)"
);
assert(picker.profileMatchesFacets(wio, { install: "hex" }));
assert(!picker.profileMatchesFacets(wio, { install: "merged-bin" }));
assert.deepStrictEqual(
  picker.facetValues(catalog.profiles, { install: "hex" }, "hardware"),
  ["wio-e5"]
);
assert.deepStrictEqual(
  picker.facetValues(catalog.profiles, { hardware: "wio-e5" }, "install"),
  ["hex"]
);
assert.deepStrictEqual(
  picker.facetValues(catalog.profiles, { logging: "wifi" }, "hardware"),
  ["Station_G2"]
);
assert.deepStrictEqual(
  picker.facetValues(catalog.profiles, { logging: "both" }, "hardware"),
  ["Station_G2"]
);
assert.deepStrictEqual(
  picker.facetValues(
    catalog.profiles,
    {
      install: "merged-bin",
      feature: "full",
      logging: "usb",
      role: "repeater",
    },
    "hardware"
  ),
  ["Generic_ESPNOW", "Station_G2"]
);

assert.deepStrictEqual(
  picker.uniqueValues(catalog.profiles, "hardware").sort(),
  [
    "Generic_ESPNOW",
    "ProMicro",
    "RAK_4631",
    "Station_G2",
    "Station_G3_ESP32",
    "heltec_v4",
    "solarxiao_33S",
    "wio-e5",
  ].sort()
);
assert.strictEqual(picker.humanizeHardware("RAK_4631"), "RAK 4631");
assert.strictEqual(
  picker.humanizeVariant("rak13302-w25q16-lora-ota"),
  "RAK13302 + External storage board (W25Q16) LoRa OTA"
);
const rakStorageTargets = [
  "RAK_4631_repeater_unified_lora_ota",
  "RAK_4631_repeater_lora_ota_no_external_sensors",
  "RAK_4631_repeater_rak15001_slot_c_lora_ota",
  "RAK_4631_repeater_w25q16_lora_ota",
  "RAK_3401_repeater_unified_lora_ota",
  "RAK_3401_repeater_lora_ota_no_external_sensors",
  "RAK_3401_repeater_rak13302_w25q16_lora_ota",
];
const rakStorageAssets = rakStorageTargets.map(function (target) {
  return asset(target + "-ota-" + family + ".uf2");
});
const rakUnifiedCatalog = picker.buildCatalog([
  release(family, "2026-09-25T00:00:00Z", rakStorageAssets),
]);
assert.deepStrictEqual(
  rakUnifiedCatalog.profiles.map(function (item) { return item.target; }).sort(),
  ["RAK_3401_repeater_unified_lora_ota", "RAK_4631_repeater_unified_lora_ota"].sort()
);
assert(rakUnifiedCatalog.profiles.every(function (item) {
  return item.variant === "default" && item.ota === "lora-receiver";
}));
assert.strictEqual(rakUnifiedCatalog.rows.length, rakStorageTargets.length);
const rakLegacyCatalog = picker.buildCatalog([
  release(family, "2026-09-25T00:00:00Z", rakStorageAssets.slice(1, 4).concat(rakStorageAssets.slice(5))),
]);
assert.strictEqual(rakLegacyCatalog.profiles.length, 5);
// Sensor-policy suffixes must not resurrect the storage-specific compatibility
// images. A Full successor cannot replace a missing Reduced successor.
const rakPolicyTargets = rakStorageTargets.flatMap(target =>
  ['full', 'reduced'].map(policy => target + '-' + policy));
const rakPolicyAssets = rakPolicyTargets.map(target =>
  asset(target + '-ota-' + family + '.uf2'));
const rakPolicyCatalog = picker.buildCatalog([
  release(family, '2026-10-08T00:00:00Z', rakPolicyAssets),
]);
assert.deepStrictEqual(rakPolicyCatalog.profiles.map(item => item.target).sort(),
  ['RAK_3401', 'RAK_4631'].flatMap(board =>
    ['full', 'reduced'].map(policy => board + '_repeater_unified_lora_ota-' + policy)).sort());
assert.deepStrictEqual(rakPolicyCatalog.rows.map(item => item.target).sort(), rakPolicyTargets.sort(),
  'All exact legacy OTA identities must remain in the raw catalog');
const rakMissingReducedCatalog = picker.buildCatalog([
  release(family, '2026-10-08T00:00:00Z', rakPolicyAssets.filter(file =>
    !file.name.includes('_unified_lora_ota-reduced-'))),
]);
assert.deepStrictEqual(rakMissingReducedCatalog.profiles.map(item => item.target).sort(),
  rakPolicyTargets.filter(target => target.endsWith('_unified_lora_ota-full') ||
    (target.endsWith('-reduced') && !target.includes('_unified_lora_ota-'))).sort());
assert.strictEqual(picker.formatBytes(2097152), "2.00 MiB");
assert.strictEqual(
  picker.parseFirmwareAsset(
    { name: "wrong-version.bin", url: "", size: 1 },
    family
  ),
  null
);

console.log("generalized firmware picker tests passed");

// Shared features must produce the same commands for every role.
// Keep the old release's workarounds and replacement-image checks independent
// of whichever release the live site currently serves.
const controls = require('./fixtures/firmware_picker_1_17_1_5_controls.json');
const liveFamily = controls.familyTag;
const controlledReleases = [release(liveFamily, '2026-09-01T00:00:00Z', [
  asset('heltec_v4_2_v4_3_companion_radio_full_femon-' + liveFamily + '.bin'),
  asset('RAK_4631_companion_radio_full-' + liveFamily + '.uf2'),
  asset('Heltec_v3_companion_radio_full-' + liveFamily + '.bin'),
  asset('SenseCapIndicator-LoRa_companion_radio_full-' + liveFamily + '.bin'),
]), release('full-profiles-' + liveFamily, '2026-09-01T00:00:00Z', [
  asset('heltec_v4_repeater_observer_mqtt-full-usb-wifi-ota-' + liveFamily + '.bin'),
]), release('repeater-room-' + liveFamily, '2026-09-01T00:00:00Z', [
  asset('RAK_4631_repeater-' + liveFamily + '.uf2'),
  asset('Station_G3_ESP32_repeater-' + liveFamily + '.bin'),
])];
const controlled = picker.buildCatalog(controlledReleases, controls);
const findControlled = name => controlled.profiles.find(p => p.target === name);
const commands = sections => sections.flatMap(s => s.actions.flatMap(a => a.commands || []));
const observer = findControlled('heltec_v4_repeater_observer_mqtt-full-usb-wifi');
for (const mode of ['none', 'usb', 'wifi', 'both']) {
  const directions = picker.runtimeDirections(observer, {logging: mode});
  assert.deepStrictEqual(directions[0].actions[0].commands,
    (mode === 'usb' || mode === 'both' ? ['set powersaving off'] : []).concat(
      ['set logging.output ' + (mode === 'none' ? 'off' : mode), 'get logging.output']));
}
const mqttCompanion = findControlled('heltec_v4_2_v4_3_companion_radio_full_femon');
assert.deepStrictEqual(mqttCompanion.loggingModes, ['none', 'usb', 'wifi', 'both']);
for (const mode of ['usb', 'both']) {
  assert.deepStrictEqual(picker.runtimeDirections(mqttCompanion, {logging: mode})[0].actions[0].commands,
    ['set powersaving off', 'set logging.output ' + mode, 'get logging.output']);
}
assert(picker.installSteps(mqttCompanion, 'bin').some(step => step.includes('set powersaving off')));
// The workaround belongs to the affected release, not every future ESP32 build.
for (const releaseFamily of ['v1.17.1.4-old', 'v1.17.1.5-halo-keymind-cascade-dev-newfix',
                             'v1.17.1.6-next', 'v1.17.1.50-next', '']) {
  const otherRelease = {...mqttCompanion, releaseFamily};
  assert.deepStrictEqual(picker.runtimeDirections(otherRelease, {logging: 'usb'})[0].actions[0].commands,
    ['set logging.output usb', 'get logging.output']);
  assert(!picker.installSteps(otherRelease, 'bin').some(step => step.includes('set powersaving off')));
}
const companionWifi = picker.runtimeDirections(mqttCompanion, {logging: 'wifi'});
assert.deepStrictEqual(companionWifi[0].actions[0].commands, ['set logging.output wifi', 'get logging.output']);
assert(companionWifi[0].actions[0].text.includes('enable the desired MQTT'));
assert(commands(companionWifi).includes('set mqtt.enabled on'));
assert(commands(companionWifi).includes('get wifi.cli'));
assert(commands(companionWifi).includes('set usb.logging on') === false);
assert(commands(companionWifi).includes('set gps on'));
const companionOff = picker.runtimeDirections(mqttCompanion, {logging: 'none'});
assert(companionOff[0].actions[0].text.includes('saved broker settings'));
for (const title of ['Device power saving', 'GPS', 'MQTT broker connections', 'WebConfig command terminal']) {
  assert.deepStrictEqual(companionWifi.find(s => s.title === title).actions,
    picker.runtimeDirections(observer, {}).find(s => s.title === title).actions);
}
const nrf = findControlled('RAK_4631_companion_radio_full');
assert.deepStrictEqual(picker.runtimeDirections(nrf, {logging: 'usb'})[0].actions[0].commands,
  ['set usb.logging on reboot']);
const rakRepeater = findControlled('RAK_4631_repeater');
const g3Repeater = findControlled('Station_G3_ESP32_repeater');
assert.deepStrictEqual(picker.runtimeDirections(g3Repeater, {logging: 'usb'})[0].actions[0].commands,
  ['set powersaving off', 'set usb.logging on']);
assert.deepStrictEqual(picker.runtimeDirections(g3Repeater, {logging: 'none'})[0].actions[0].commands,
  ['set usb.logging off']);
const rakCommands = picker.runtimeDirections(rakRepeater, {logging: 'usb', mode: 'standard'});
assert.deepStrictEqual(rakCommands[0].actions[0].commands, ['set usb.logging on']);
assert.strictEqual(rakCommands.find(s => s.title.startsWith('RS232')).actions[0].label, 'Off');
assert(commands(rakCommands).includes('set gps on'));
assert(!rakCommands.some(s => s.title === 'MQTT broker connections'));
const indicator = picker.runtimeDirections(findControlled('SenseCapIndicator-LoRa_companion_radio_full'), {});
const isolation = picker.runtimeDirections(Object.assign({},
  findControlled('SenseCapIndicator-LoRa_companion_radio_full'),
  {releaseFamily: 'v1.17.1.6-halo-keymind-cascade-dev-test'}), {})
  .find(section => section.title === 'Companion tempradio2: transmit on both');
assert(isolation);
assert.deepStrictEqual(isolation.actions.find(action => action.label === 'Default isolation').commands,
  ['set radio2.cross off']);
assert(commands(indicator).includes('set companion.transport ble'));
assert(!indicator.some(s => s.title.startsWith('MQTT')));
// Never apply old hardware capabilities to another release, or to an unknown
// exact target. Fall back to role documentation rather than invented switches.
// Capacity directions belong to the corrected image, even when the release
// tag is shared with older assets or a user opens an older offline picker.
const memoryControl = controls.profiles.Heltec_v3_companion_radio_full;
assert(memoryControl.memoryNote.includes('150 contacts'));
const replacementFilename = 'Heltec_v3_companion_radio_full-v1.17.1.5-halo-keymind-cascade-dev-aa20e927.bin';
const replacementCatalog = picker.buildCatalog([release(liveFamily, '2026-09-01T00:00:00Z', [asset(replacementFilename)])], controls);
assert.strictEqual(replacementCatalog.profiles.length, 1, 'A replacement source hash must remain visible on the original release page');
const correctedMemoryProfile = replacementCatalog.profiles[0];
assert.strictEqual(picker.parseFirmwareAsset(asset(replacementFilename.replace('1.17.1.5-', '1.17.1.50-')), liveFamily), null);
const memorySteps = picker.installSteps(correctedMemoryProfile, 'bin');
assert(memorySteps.includes(memoryControl.memoryNote));
assert(memorySteps.indexOf(memoryControl.memoryNote) < memorySteps.findIndex(step => step.startsWith('Use this app-only image')));
assert(!picker.installSteps({...correctedMemoryProfile,
  files: [{name: 'Heltec_v3_companion_radio_full-v1.17.1.5-halo-keymind-cascade-dev-26303793.bin'}]}, 'bin').includes(memoryControl.memoryNote));
// During publication, both source revisions can briefly coexist. Directions
// must describe the selected download, even if another image is corrected.
const mixedMemoryCatalog = picker.buildCatalog([release(liveFamily, '2026-09-01T00:00:00Z', [
  asset(replacementFilename),
  asset(replacementFilename.replace('aa20e927', '26303793')),
  asset(replacementFilename.replace('.bin', '-merged.bin')),
])], controls);
const mixedMemoryProfile = mixedMemoryCatalog.profiles[0];
assert(!picker.installSteps(mixedMemoryProfile, 'bin').includes(memoryControl.memoryNote));
assert(picker.installSteps(mixedMemoryProfile, 'merged-bin').includes(memoryControl.memoryNote));

const paperControl = controls.profiles.Heltec_Wireless_Paper_companion_radio_full;
assert(paperControl.memoryNote.includes('350 contacts and 40 channels'));
assert(paperControl.memoryNote.includes('128 while mOTA'));
const paperFilename = 'Heltec_Wireless_Paper_companion_radio_full-' +
  liveFamily.replace('26303793', paperControl.memorySource.slice(0, 8)) + '.bin';
const paperCatalog = picker.buildCatalog([
  release(liveFamily, '2026-09-08T00:00:00Z', [asset(paperFilename)])
], controls);
assert(picker.installSteps(paperCatalog.profiles[0], 'bin').includes(paperControl.memoryNote));
const oldPaperCatalog = picker.buildCatalog([
  release(liveFamily, '2026-09-08T00:00:00Z', [asset(paperFilename.replace('1e4d1e16', 'aa20e927'))])
], controls);
assert(!picker.installSteps(oldPaperCatalog.profiles[0], 'bin').includes(paperControl.memoryNote));

const stale = picker.buildCatalog(controlledReleases, {...controls, familyTag: 'v0.0.0'});
assert(stale.profiles.every(p => !p.controls));
assert(!picker.runtimeDirections({...mqttCompanion, controls: undefined}, {}).some(s => s.title === 'GPS'));
console.log('role-specific runtime directions tests passed');

// Every currently published profile must retain its own release-bound controls.
// Bootloader-carrying applications stay separate from ordinary applications.
const publishedControls = require('../docs/_data/firmware_controls_1.18.0.2.json');
const stableControls = require('../docs/_data/firmware_controls.json');
{
  const tag = stableControls.familyTag;
  const assets = Object.keys(stableControls.profiles)
    .filter(target => /^RAK_(3401|4631)_(repeater|room_server|sensor)/.test(target))
    .map(target => asset(target + '-ota-' + tag + '.uf2'));
  const {profiles, rows} = picker.buildCatalog([release(tag, '2026-12-01T00:00:00Z', assets)], stableControls);
  for (const hardware of ['RAK_3401', 'RAK_4631']) {
    for (const role of ['repeater', 'room', 'sensor']) {
      const scope = {hardware, role};
      const menu = picker.rakSensorSelection(profiles, scope);
      assert(menu && !menu.explicitAlternative, hardware + ' ' + role);
      assert.deepStrictEqual(menu.choices.map(choice => choice.label),
        role === 'sensor' ? ['Full', 'Reduced'] : ['Reduced', 'Full']);
      assert.deepStrictEqual(menu.choices.map(choice => choice.recommended), [true, false]);
      assert.deepStrictEqual(picker.rakSensorSelection(profiles, {...scope, ota: 'lora-receiver'}).choices,
        menu.choices, 'A partial saved OTA filter must not create a third radio button');
      const filtered = menu.profiles.filter(item => picker.profileMatchesFacets(item, scope));
      assert.deepStrictEqual(filtered.map(item => item.sensorProfile).sort(), ['full', 'reduced']);
      assert(filtered.every(item => !item.embeddedBootloader));
      if (role === 'repeater') assert(filtered.every(item => item.target.includes('_unified_')));
      assert.strictEqual(picker.firmwareProfileChoices(menu.profiles, scope).length, 2);
      assert.strictEqual(picker.rakSensorSelection(profiles.filter(item => item !== filtered[0]), scope), null);
      const stale = profiles.map(item => item === filtered[0] ? {...item, controlsSource: '0'.repeat(40)} : item);
      assert.strictEqual(picker.rakSensorSelection(stale, scope), null);

      // Exact saved links, including Ethernet, Serial1, GPS Power and embedded
      // bootloaders, must still select the same image after opening the picker.
      for (const item of profiles.filter(profile => picker.profileMatchesFacets(profile, scope))) {
        const parts = picker.firmwareProfileFilters(picker.firmwareProfileValue(item));
        const url = picker.shortSelectionUrl('https://example.test/', {...scope, ...parts, mode: item.mode}, true);
        const restored = picker.selectionFromUrl(url, profiles);
        assert.deepStrictEqual(restored.unavailable, [], item.target);
        const linked = picker.rakSensorSelection(profiles, restored.filters);
        assert.strictEqual(linked.explicitAlternative, !filtered.includes(item), item.target);
        const visible = linked.explicitAlternative ? profiles : linked.profiles;
        const matches = visible.filter(profile => picker.profileMatchesFacets(profile, restored.filters));
        assert.deepStrictEqual(matches.map(profile => profile.target), [item.target], url);
      }
    }
  }
  assert.strictEqual(picker.rakSensorSelection(profiles, {hardware: 'RAK_4631', role: 'companion'}), null);
  const room = {hardware: 'RAK_4631', role: 'room'};
  const qualified = profiles.map(item => item.hardware === room.hardware && item.role === room.role
    ? {...item, controls: {...item.controls, roomEthernet: true, roomEthernetSource: item.controlsSource}}
    : item);
  assert(picker.rakSensorSelection(qualified, room).roomEthernet);
  for (const item of qualified.filter(item => picker.profileMatchesFacets(item, room))) {
    const commands = profile => picker.runtimeDirections(profile, {}).find(s => s.title === 'RAK13800 Ethernet');
    if (item.mode === 'ethernet') {
      assert(!commands(item), 'Keep the deployed Ethernet OTA identity distinct');
      continue;
    }
    assert.deepStrictEqual(commands(item).actions.flatMap(action => action.commands),
      ['get eth', 'eth.status', 'set eth on', 'set eth off']);
    assert(picker.boardNotes(item).some(note => note.includes('RAK13800')));
    assert(!commands({...item, controls: {...item.controls, roomEthernetSource: '0'.repeat(40)}}));
    assert(!commands({...item, controls: {...item.controls, roomEthernet: false}}));
  }
  assert.deepStrictEqual(rows.map(row => row.name).sort(), assets.map(file => file.name).sort());
  console.log('RAK Full and Reduced menus preserve saved hardware links and exact downloads');
}
assert(stableControls.familyTag.startsWith('v1.19.0.2-'));
const stableEmbedded = Object.values(stableControls.profiles).filter(info => info.embeddedBootloader);
assert.strictEqual(stableEmbedded.length, 200);
assert(stableEmbedded.every(info => info.embeddedBootloader.release === '2.4.22'));
function publishedAssetTag(target) {
  const source = publishedControls.profiles[target]?.embeddedBootloaderSource;
  return source ? publishedControls.familyTag.replace(/-[0-9a-f]{8}$/, '-' + source.slice(0, 8))
    : publishedControls.familyTag;
}
const publishedAssets = Object.entries(publishedControls.profiles).map(([target, info]) =>
  asset(target + '-' + publishedAssetTag(target) +
    (info.platform === 'NRF52_PLATFORM' ? '.uf2' : '.bin')));
const publishedReleases = [release(publishedControls.familyTag, '2026-10-24T00:00:00Z', publishedAssets)];
const publishedCatalog = picker.buildCatalog(publishedReleases, publishedControls);
const historicalControls = require('../docs/_data/firmware_controls_1.18.0.1.json');
const historicalTarget = 'Heltec_t1_repeater_lora_ota_no_external_sensors-full';
const historicalAsset = asset(historicalTarget + '-ota-' + historicalControls.familyTag + '.uf2');
const currentAsset = asset(historicalTarget + '-ota-' + publishedControls.familyTag + '.uf2');
const versionReleases = [
  release(historicalControls.familyTag, '2026-10-24T00:00:00Z', [historicalAsset]),
  release(publishedControls.familyTag, '2026-11-14T00:00:00Z', [currentAsset]),
];
const historicalCatalog = picker.buildCatalog(versionReleases, historicalControls, historicalControls.familyTag);
const currentVersionCatalog = picker.buildCatalog(versionReleases, publishedControls, publishedControls.familyTag);
assert.strictEqual(historicalCatalog.releaseSet.familyTag, historicalControls.familyTag);
assert.strictEqual(currentVersionCatalog.releaseSet.familyTag, publishedControls.familyTag);
assert(historicalCatalog.rows.every(row => row.name.includes(historicalControls.familyTag)));
assert(currentVersionCatalog.rows.every(row => row.name.includes(publishedControls.familyTag)));
assert(historicalCatalog.profiles.every(profile => profile.controlsSource === historicalControls.source));
assert(currentVersionCatalog.profiles.every(profile => profile.controlsSource === publishedControls.source));
assert.strictEqual(picker.selectReleaseSet(versionReleases, publishedControls, 'v9.9.9'), null,
  'An unavailable selected version must never fall back to another release');
assert(new URL(picker.shortSelectionUrl('https://example.test/?release=1.18.0.1',
  {hardware:'Heltec_t1'}, false)).searchParams.get('release') === '1.18.0.1');
assert.strictEqual(publishedCatalog.rows.length, publishedAssets.length);
assert(publishedCatalog.profiles.every(profile => profile.controls && profile.chipFamily !== 'unknown'));
for (const file of publishedAssets) {
  assert(publishedCatalog.rows.some(row => row.name === file.name && row.url === file.browser_download_url),
    'Recommendation consolidation must preserve every exact filename and download URL: ' + file.name);
}
const embeddedRakCompatibilitySuccessors = new Map([
  ['RAK_3401_repeater_lora_ota_no_external_sensors', 'RAK_3401_repeater_unified_lora_ota'],
  ['RAK_3401_repeater_rak13302_w25q16_lora_ota', 'RAK_3401_repeater_unified_lora_ota'],
  ['RAK_4631_repeater_lora_ota_no_external_sensors', 'RAK_4631_repeater_unified_lora_ota'],
  ['RAK_4631_repeater_w25q16_lora_ota', 'RAK_4631_repeater_unified_lora_ota'],
  ['RAK_4631_repeater_rak15001_slot_c_lora_ota', 'RAK_4631_repeater_unified_lora_ota'],
  ['RAK_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors', 'RAK_4631_repeater_unified_lora_ota'],
  ['RAK_4631_repeater_bridge_rs232_serial2_lora_ota_no_external_sensors', 'RAK_4631_repeater_unified_lora_ota'],
]);
const embeddedControls = Object.entries(publishedControls.profiles).filter(([, info]) => info.embeddedBootloader);
assert.strictEqual(embeddedControls.length, 220);
assert.strictEqual(embeddedControls.filter(([, info]) =>
  info.embeddedBootloader.release === '2.4.13-preview.1' &&
  info.embeddedBootloader.hardware_tested === false).length, 26);
let consolidatedEmbeddedProfiles = 0;
for (const [target, info] of embeddedControls) {
  let profile = publishedCatalog.profiles.find(item => item.target === target);
  const base = target.replace('-with-bootloader-' + info.embeddedBootloader.release, '')
    .replace(/-(?:full|reduced)$/, '');
  const successorBase = embeddedRakCompatibilitySuccessors.get(base);
  if (successorBase) {
    assert.strictEqual(profile, undefined, target + ' must use its exact combined recommendation');
    const successor = successorBase + '-with-bootloader-' + info.embeddedBootloader.release + '-' + info.sensorProfile;
    assert(publishedCatalog.profiles.some(item => item.target === successor),
      target + ' can be consolidated only with the same bootloader release and sensor policy');
    const file = publishedAssets.find(item => item.name.startsWith(target + '-'));
    assert(file && publishedCatalog.rows.some(row => row.target === target &&
      row.name === file.name && row.url === file.browser_download_url),
    target + ' must retain its exact compatibility download');
    profile = picker.buildCatalog([
      release(publishedControls.familyTag, '2026-10-24T00:00:00Z', [file]),
    ], publishedControls).profiles.find(item => item.target === target);
    consolidatedEmbeddedProfiles += 1;
  }
  assert(profile, target + ' must remain selectable when its exact successor is unavailable');
  assert.deepStrictEqual(profile.embeddedBootloader, info.embeddedBootloader);
  const ordinaryTarget = target.replace('-with-bootloader-' + info.embeddedBootloader.release, '');
  const ordinaryAsset = publishedAssets.find(file => file.name.startsWith(ordinaryTarget + '-'));
  assert(ordinaryAsset, target + ' must retain its exact ordinary application download');
  const ordinary = picker.buildCatalog([
    release(publishedControls.familyTag, '2026-10-24T00:00:00Z', [ordinaryAsset]),
  ], publishedControls).profiles.find(item => item.target === ordinaryTarget);
  assert(ordinary, target + ' must retain its ordinary application identity');
  assert.strictEqual(ordinary.embeddedBootloader, undefined);
  assert.notStrictEqual(picker.firmwareProfileValue(profile), picker.firmwareProfileValue(ordinary));
  assert(picker.firmwareProfileLabel(profile).includes('OTAFIX ' + info.embeddedBootloader.release + ' bootloader included'));
  if (info.embeddedBootloader.hardware_tested === false) {
    assert(picker.firmwareProfileLabel(profile).includes('not hardware tested'));
  }
  assert(!picker.firmwareProfileLabel(ordinary).includes('bootloader included'));
  const instructions = picker.installSteps(profile, 'uf2').join('\n');
  assert(instructions.includes('at least 70 seconds'));
  assert(instructions.includes('Recovery and unrecognized bootloaders'));
  assert(instructions.includes('get bootloader.ver'));
}
assert.strictEqual(consolidatedEmbeddedProfiles, 14);

// Experimental board-specific bootloaders retain their version in the choice
// and visibly disclose that this project has not tested them on hardware.
{
  const [oldTarget, oldInfo] = embeddedControls[0];
  const version = '2.4.13-preview.1';
  const target = oldTarget.replace('-with-bootloader-' + oldInfo.embeddedBootloader.release,
                                   '-with-bootloader-' + version);
  const info = {...oldInfo, embeddedBootloader: {...oldInfo.embeddedBootloader,
    release: version, hardware_tested: false}};
  const tag = publishedControls.familyTag.replace(/-[0-9a-f]{8}$/,
    '-' + info.embeddedBootloaderSource.slice(0, 8));
  const preview = picker.buildCatalog([
    release(publishedControls.familyTag, '2026-10-24T00:00:00Z', [asset(target + '-' + tag + '.uf2')]),
  ], {...publishedControls, profiles: {[target]: info}}).profiles.find(item => item.target === target);
  assert(preview && preview.embeddedBootloader, 'Preview firmware must retain its exact board metadata');
  assert(picker.firmwareProfileLabel(preview).includes('OTAFIX ' + version + ' bootloader included'));
  assert(picker.firmwareProfileLabel(preview).includes('not hardware tested'));
}

const rak118Context = {hardware: 'RAK_4631', role: 'repeater', ota: 'lora-receiver'};
const rak118Bases = ['RAK_4631_repeater_unified_lora_ota', 'RAK_4631_repeater_ethernet'];
const rak118Targets = rak118Bases.flatMap(base => ['', '-with-bootloader-2.4.12'].flatMap(marker =>
  ['full', 'reduced'].map(policy => base + marker + '-' + policy)));
const rak118Profiles = publishedCatalog.profiles.filter(profile => picker.profileMatchesFacets(profile, rak118Context));
assert.deepStrictEqual(rak118Profiles.map(profile => profile.target).sort(), rak118Targets.slice().sort(),
  'RAK4631 must recommend exactly adaptive/Ethernet x Full/Reduced x ordinary/embedded');
const rak118Choices = picker.firmwareProfileChoices(publishedCatalog.profiles,
  {...rak118Context, feature: 'full', variant: 'default'});
assert.strictEqual(rak118Choices.length, 8, 'Each real RAK4631 firmware combination needs its own choice');
assert.strictEqual(new Set(rak118Choices.map(choice => choice.label)).size, 8,
  'Ordinary, Ethernet and embedded bootloader choices must have distinct labels');
assert.strictEqual(rak118Choices.filter(choice => choice.label.includes('bootloader included')).length, 4);
assert.strictEqual(rak118Choices.filter(choice => choice.label.includes('Ethernet')).length, 4);
assert.deepStrictEqual(rak118Choices.map(choice => choice.filters.feature),
  ['standard', 'standard', 'full', 'full', 'standard', 'standard', 'full', 'full'],
  'Recommend Reduced first within each group of RAK4631 repeater packages');
assert(rak118Choices.slice(0, 4).every(choice => !choice.label.includes('bootloader included')),
  'Application-only packages come before packages with an embedded bootloader');
assert.strictEqual(new Set(rak118Profiles.map(picker.firmwareProfileValue)).size, 8,
  'Embedded Ethernet must never collide with the adaptive bootloader-included choice');
for (const profile of rak118Profiles) {
  const label = picker.firmwareProfileLabel(profile);
  assert.strictEqual(label.includes('Ethernet'), profile.target.startsWith('RAK_4631_repeater_ethernet-'));
  assert.strictEqual(label.includes('bootloader included'), Boolean(profile.embeddedBootloader));
  if (profile.target.startsWith('RAK_4631_repeater_unified_lora_ota-')) {
    assert.deepStrictEqual(picker.profileFieldValues(profile, 'mode'), ['standard', 'rs232'],
      'Ordinary and embedded adaptive images must retain runtime UART2 bridge selection');
    assert(!label.includes('Unified'), 'The embedded marker must not invent a new physical Unified variant');
  }
}
const rak118LinkedSelection = picker.selectionFromUrl(
  'https://mikecarper.github.io/MeshCore/firmware_picker/?s=1.hRAK_4631.rrepeater.olora-receiver.ffull.vdefault',
  publishedCatalog.profiles);
assert.deepStrictEqual(rak118LinkedSelection.unavailable, []);
assert.deepStrictEqual(publishedCatalog.profiles.filter(profile =>
  picker.profileMatchesFacets(profile, rak118LinkedSelection.filters)).map(profile => profile.target),
['RAK_4631_repeater_unified_lora_ota-full'], 'Existing default links must retain the ordinary adaptive Full image');

function rak118PartialCatalog(targets, extraControls = {}) {
  const metadata = {...publishedControls, profiles: {...publishedControls.profiles, ...extraControls}};
  const files = targets.map(target => asset(target + '-' + publishedAssetTag(target) + '.uf2'));
  return picker.buildCatalog([
    release(publishedControls.familyTag, '2026-10-24T00:00:00Z', files),
  ], metadata);
}
for (const hardware of ['RAK_3401', 'RAK_4631']) {
  for (const policy of ['full', 'reduced']) {
    const target = hardware + '_repeater_unified_lora_ota-with-bootloader-2.4.12-' + policy;
    const oldFilters = {hardware, role: 'repeater', ota: 'lora-receiver',
      feature: policy === 'full' ? 'full' : 'standard', variant: 'unified-with-bootloader-2-4-12'};
    const oldUrl = picker.shortSelectionUrl('https://mikecarper.github.io/MeshCore/firmware_picker/', oldFilters, true);
    const restored = picker.selectionFromUrl(oldUrl, publishedCatalog.profiles);
    assert.deepStrictEqual(restored.unavailable, [], 'Saved embedded unified links must retain their exact image');
    assert.strictEqual(restored.filters.variant, 'with-bootloader-2-4-12');
    assert.deepStrictEqual(publishedCatalog.profiles.filter(profile =>
      picker.profileMatchesFacets(profile, restored.filters)).map(profile => profile.target), [target]);
    const canonicalUrl = picker.shortSelectionUrl(oldUrl, restored.filters, restored.automaticChipFamily);
    assert(!canonicalUrl.includes('unified-with-bootloader'));
    assert.deepStrictEqual(picker.selectionFromUrl(canonicalUrl, publishedCatalog.profiles), restored,
      'New canonical embedded links must round-trip without changing any selected facet');
    for (const fault of ['missing', 'invalid']) {
      const changed = JSON.parse(JSON.stringify(publishedControls.profiles[target]));
      if (fault === 'missing') delete changed.embeddedBootloader;
      else changed.embeddedBootloader.candidate_sha256 = 'invalid';
      const partial = rak118PartialCatalog([target], {[target]: changed});
      const rejected = picker.selectionFromUrl(oldUrl, partial.profiles);
      assert(rejected.unavailable.includes('variant=' + oldFilters.variant),
        'Saved unified aliases require validated embedded metadata: ' + fault);
      assert.notStrictEqual(rejected.filters.variant, 'with-bootloader-2-4-12');
    }
  }
}
for (const policy of ['full', 'reduced']) {
  const target = 'RAK_4631_repeater_ethernet-with-bootloader-2.4.12-' + policy;
  const oldFilters = {hardware: 'RAK_4631', role: 'repeater', mode: 'ethernet', ota: 'lora-receiver',
    feature: policy === 'full' ? 'full' : 'standard', variant: 'with-bootloader-2-4-12'};
  const oldUrl = picker.selectionUrl('https://mikecarper.github.io/MeshCore/firmware_picker/', oldFilters, true);
  const restored = picker.selectionFromUrl(oldUrl, publishedCatalog.profiles);
  assert.deepStrictEqual(restored.unavailable, []);
  assert.strictEqual(restored.filters.variant, 'ethernet-with-bootloader-2-4-12');
  assert.deepStrictEqual(publishedCatalog.profiles.filter(profile =>
    picker.profileMatchesFacets(profile, restored.filters)).map(profile => profile.target), [target]);
  assert.deepStrictEqual(picker.selectionFromUrl(picker.shortSelectionUrl(oldUrl, restored.filters, true),
    publishedCatalog.profiles), restored, 'Canonical Ethernet embedded links must retain the exact image');
  const noMode = picker.selectionFromUrl(picker.selectionUrl(oldUrl, {...oldFilters, mode: ''}, true),
    publishedCatalog.profiles);
  assert.strictEqual(noMode.filters.variant, 'with-bootloader-2-4-12',
    'An ambiguous old generic variant must not guess an Ethernet hardware selection');
  for (const fault of ['missing', 'invalid']) {
    const changed = JSON.parse(JSON.stringify(publishedControls.profiles[target]));
    if (fault === 'missing') delete changed.embeddedBootloader;
    else changed.embeddedBootloader.candidate_sha256 = 'invalid';
    const partial = rak118PartialCatalog([target], {[target]: changed});
    const rejected = picker.selectionFromUrl(oldUrl, partial.profiles);
    assert(rejected.unavailable.includes('variant=' + oldFilters.variant));
    assert.notStrictEqual(rejected.filters.variant, 'ethernet-with-bootloader-2-4-12',
      'An Ethernet saved-link alias requires validated embedded metadata');
  }
}
console.log('saved embedded RAK unified and explicit Ethernet links retain exact validated identities');
for (const [legacyBase, successorBase] of embeddedRakCompatibilitySuccessors) {
  for (const policy of ['full', 'reduced']) {
    const otherPolicy = policy === 'full' ? 'reduced' : 'full';
    const legacy = legacyBase + '-with-bootloader-2.4.12-' + policy;
    const successor = successorBase + '-with-bootloader-2.4.12-' + policy;
    const ordinarySuccessor = successorBase + '-' + policy;
    const anotherVersion = successorBase + '-with-bootloader-2.4.11-' + policy;
    const anotherVersionControls = {
      ...publishedControls.profiles[successor],
      embeddedBootloader: {...publishedControls.profiles[successor].embeddedBootloader, release: '2.4.11'},
    };
    for (const [fault, targets, metadata] of [
      ['other sensor policy', [legacy, successorBase + '-with-bootloader-2.4.12-' + otherPolicy], {}],
      ['ordinary application only', [legacy, ordinarySuccessor], {}],
      ['other embedded version', [legacy, anotherVersion], {[anotherVersion]: anotherVersionControls}],
    ]) {
      const partial = rak118PartialCatalog(targets, metadata);
      assert(partial.profiles.some(profile => profile.target === legacy),
        legacy + ' must remain selectable with only a successor for ' + fault);
      assert(partial.rows.some(row => row.target === legacy && row.name === legacy + '-' + publishedAssetTag(legacy) + '.uf2'),
        'Missing-successor checks must retain the exact legacy file');
    }
    const exact = rak118PartialCatalog([legacy, successor]);
    assert(!exact.profiles.some(profile => profile.target === legacy),
      'The exact same-version, same-policy combined image must replace the legacy recommendation');
    assert(exact.rows.some(row => row.target === legacy));
    const ordinaryLegacy = legacyBase + '-' + policy;
    const embeddedOnly = rak118PartialCatalog([ordinaryLegacy, successor]);
    assert(embeddedOnly.profiles.some(profile => profile.target === ordinaryLegacy),
      'An embedded successor must not hide an ordinary compatibility application');
    const missingMarker = rak118PartialCatalog([legacy, ordinarySuccessor], {
      [ordinarySuccessor]: publishedControls.profiles[successor],
    });
    assert(missingMarker.profiles.some(profile => profile.target === legacy),
      'Embedded metadata alone must not turn an ordinary filename into a matching embedded successor');
    const metadataFaults = ['missing_embedded', 'stale_embedded_source', 'stale_sensor_source',
      'invalid_candidate', 'different_candidate', 'different_profile', 'invalid_delay',
      'different_asset', 'different_manifest', 'invalid_asset', 'invalid_manifest', 'nonadaptive_storage'];
    if (legacyBase.includes('_bridge_rs232_')) metadataFaults.push('unmerged_rs232', 'stale_rs232_source');
    for (const fault of metadataFaults) {
      const changed = JSON.parse(JSON.stringify(publishedControls.profiles[successor]));
      if (fault === 'missing_embedded') delete changed.embeddedBootloader;
      if (fault === 'stale_embedded_source') changed.embeddedBootloaderSource = 'b'.repeat(40);
      if (fault === 'stale_sensor_source') changed.sensorProfileSource = 'b'.repeat(40);
      if (fault === 'invalid_candidate') changed.embeddedBootloader.candidate_sha256 = 'invalid';
      if (fault === 'different_candidate') changed.embeddedBootloader.candidate_sha256 = '0'.repeat(64);
      if (fault === 'different_profile') changed.embeddedBootloader.profile = 'another_board_profile';
      if (fault === 'invalid_delay') changed.embeddedBootloader.automatic_delay_seconds = 1;
      if (fault === 'different_asset') changed.embeddedBootloader.asset_sha256 = '0'.repeat(64);
      if (fault === 'different_manifest') changed.embeddedBootloader.manifest_sha256 = '0'.repeat(64);
      if (fault === 'invalid_asset') changed.embeddedBootloader.asset_sha256 = 'invalid';
      if (fault === 'invalid_manifest') changed.embeddedBootloader.manifest_sha256 = 'invalid';
      if (fault === 'unmerged_rs232') changed.rs232Merged = false;
      if (fault === 'stale_rs232_source') changed.rs232Source = 'b'.repeat(40);
      if (fault === 'nonadaptive_storage') changed.updateRequirements.lora.storage = 'internal_flash';
      const partial = rak118PartialCatalog([legacy, successor], {[successor]: changed});
      assert(partial.profiles.some(profile => profile.target === legacy),
        legacy + ' must remain selectable when its proposed successor has ' + fault);
    }
    const unqualifiedLegacy = JSON.parse(JSON.stringify(publishedControls.profiles[legacy]));
    unqualifiedLegacy.embeddedBootloader.candidate_sha256 = 'invalid';
    const invalidLegacy = rak118PartialCatalog([legacy, successor], {[legacy]: unqualifiedLegacy});
    assert(invalidLegacy.profiles.some(profile => profile.target === legacy),
      'A matching successor must not conceal an unqualified legacy embedded claim');
  }
}
console.log('RAK 1.18 recommendations keep eight distinct choices and exact missing-successor safety');
const [embeddedTarget] = embeddedControls[0];
for (const fault of ['stale_source', 'invalid_candidate', 'wrong_delay', 'wrong_version', 'ordinary_target']) {
  const metadata = JSON.parse(JSON.stringify(publishedControls));
  let target = embeddedTarget;
  const changed = metadata.profiles[target];
  if (fault === 'stale_source') changed.embeddedBootloaderSource = 'b'.repeat(40);
  if (fault === 'invalid_candidate') changed.embeddedBootloader.candidate_sha256 = 'invalid';
  if (fault === 'wrong_delay') changed.embeddedBootloader.automatic_delay_seconds = 1;
  if (fault === 'wrong_version') changed.embeddedBootloader.release = '2.4.11';
  if (fault === 'ordinary_target') {
    target = embeddedTarget.replace('-with-bootloader-2.4.12', '');
    metadata.profiles[target] = changed;
  }
  const profile = picker.buildCatalog(publishedReleases, metadata).profiles.find(item => item.target === target);
  assert(profile, fault);
  assert.strictEqual(profile.embeddedBootloader, undefined, fault);
  assert(!picker.firmwareProfileLabel(profile).includes('bootloader included'), fault);
  assert(!picker.installSteps(profile, 'uf2').join('\n').includes('at least 70 seconds'), fault);
}
console.log('all current release profiles, distinct embedded bootloaders and unsafe metadata rejection passed');

// Keep the published 1.17.1.9 compatibility matrix independent of the newest
// release, which can retire old recovery targets or add new firmware choices.
const currentControls = require('./fixtures/firmware_picker_1_17_1_9_controls.json');
const currentAssets = Object.entries(currentControls.profiles).map(([target, info]) => {
  const source = info.loggingSource || info.memorySource || currentControls.source;
  const tag = currentControls.familyTag.replace(/-[0-9a-f]{8}$/, '-' + source.slice(0, 8));
  return asset(target + '-' + tag + (info.platform === 'NRF52_PLATFORM' ? '.uf2' : '.bin'));
});
const currentCatalog = picker.buildCatalog([
  release(currentControls.familyTag, '2026-09-13T00:00:00Z', currentAssets),
], currentControls);
assert.strictEqual(currentCatalog.rows.length, currentAssets.length);
assert(currentCatalog.profiles.every(profile => profile.controls && profile.chipFamily !== 'unknown'));
for (const hardware of ['solarxiao_30S', 'solarxiao_33S']) {
  const roomBase = hardware + '_room_server';
  const roomProfiles = currentCatalog.profiles.filter(profile =>
    picker.profileMatchesFacets(profile, {hardware, role: 'room'}));
  assert.deepStrictEqual(roomProfiles.map(profile => profile.target).sort(),
    ['full', 'reduced'].map(policy => roomBase + '_lora_ota-' + policy),
    hardware + ' must recommend only QSPI room builds while retaining both sensor policies');
  for (const profile of roomProfiles) {
    assert.strictEqual(profile.controls.updateRequirements.lora.storage, 'external_qspi');
    assert.strictEqual(profile.sensorProfile, profile.target.endsWith('-full') ? 'full' : 'reduced');
    assert(profile.files.every(file => file.target === profile.target),
      'QSPI recommendations must keep their exact files and OTA target identities');
  }
  for (const policy of ['full', 'reduced']) {
    const target = roomBase + '-' + policy;
    const original = currentAssets.find(file => file.name.startsWith(target + '-'));
    assert(original, 'The fixture must exercise an internal-only compatibility file');
    assert(currentCatalog.rows.some(row => row.target === target &&
      row.name === original.name && row.url === original.browser_download_url),
      'Internal-only files must retain their exact names, downloads and target identities');
  }
}
const solarFullLink = picker.selectionFromUrl(
  'https://mikecarper.github.io/MeshCore/firmware_picker/?s=1.hsolarxiao_33S.olora-receiver.ffull.vdefault#firmware-picker-1-results',
  currentCatalog.profiles);
assert.deepStrictEqual(solarFullLink.unavailable, []);
const solarFullMatches = currentCatalog.profiles.filter(profile =>
  picker.profileMatchesFacets(profile, solarFullLink.filters));
assert.deepStrictEqual(solarFullMatches.map(profile => profile.target).sort(), [
  'solarxiao_33S_repeater-full', 'solarxiao_33S_room_server_lora_ota-full',
]);
assert.deepStrictEqual(solarFullMatches.filter(profile =>
  picker.profileMatchesFacets(profile, {...solarFullLink.filters, role: 'room'}))
  .map(profile => profile.target), ['solarxiao_33S_room_server_lora_ota-full']);
const internalSolarTargets = ['solarxiao_30S', 'solarxiao_33S'].flatMap(hardware =>
  ['', '-full', '-reduced', '-full-ota', '-reduced-ota'].map(suffix =>
    hardware + '_room_server' + suffix));
const internalSolarAssets = internalSolarTargets.map(target =>
  asset(target + '-ota-' + family + '.uf2'));
const internalSolarCatalog = picker.buildCatalog([
  release(family, '2026-10-16T00:00:00Z', internalSolarAssets),
]);
assert.deepStrictEqual(internalSolarCatalog.profiles, [],
  'A missing QSPI image must never restore internal-only room recommendations');
assert.deepStrictEqual(internalSolarCatalog.rows.map(row => row.target), internalSolarTargets);
assert.deepStrictEqual(internalSolarCatalog.rows.map(row => row.name),
  internalSolarAssets.map(file => file.name),
  'Every legacy publication form must remain available to exact filename search');
console.log('SolarXiao QSPI-only room recommendations and exact compatibility downloads passed');
const fixedQspiHardware = ['LilyGo_T-Echo', 'SenseCap_Solar', 'ThinkNode_M1',
  'ThinkNode_M6', 'WioTrackerL1'];
const newQspiRoomHardware = ['Xiao_nrf52', 'ikoka_handheld_nrf_e22_30dbm',
  'ikoka_nano_nrf_22dbm', 'ikoka_nano_nrf_30dbm', 'ikoka_nano_nrf_33dbm',
  'ikoka_stick_nrf_22dbm', 'ikoka_stick_nrf_30dbm', 'ikoka_stick_nrf_33dbm',
  'LilyGo_T-Echo-Lite', ...fixedQspiHardware];
for (const hardware of newQspiRoomHardware) {
  const oldRoomLink = picker.selectionFromUrl(
    'https://example.com/p/?s=1.h' + hardware + '.rroom.olora-receiver.ffull.vdefault',
    currentCatalog.profiles);
  assert.deepStrictEqual(oldRoomLink.unavailable, [],
    'Saved Room links must keep their role until a qualified QSPI replacement is published');
  assert.strictEqual(oldRoomLink.filters.role, 'room');
  assert.strictEqual(oldRoomLink.filters.ota, 'lora-receiver');
  const oldRoomMatches = currentCatalog.profiles.filter(profile =>
    picker.profileMatchesFacets(profile, oldRoomLink.filters));
  assert.strictEqual(oldRoomMatches.length, 1);
  assert.strictEqual(oldRoomMatches[0].target,
    hardware + '_room_server_lora_ota_no_external_sensors-full');
  for (const policy of ['full', 'reduced']) {
    const target = hardware + '_room_server_lora_ota_no_external_sensors-' + policy;
    assert(currentCatalog.rows.some(row => row.target === target),
      'Retired room images must remain available for exact compatibility search');
  }
}
const qspiFixtureSource = 'deadbeef' + '0'.repeat(32);
const qspiFixtureFamily = 'v1.17.1.10-halo-keymind-cascade-dev-deadbeef';
const qspiRoomControls = {familyTag: qspiFixtureFamily, profiles: {}};
const qspiRoomTargets = [];
for (const hardware of [...newQspiRoomHardware, 'solarxiao_30S', 'solarxiao_33S']) {
  for (const base of [hardware + '_room_server',
    hardware + '_room_server_lora_ota_no_external_sensors', hardware + '_room_server_lora_ota']) {
    for (const policy of ['full', 'reduced']) {
      const target = base + '-' + policy;
      qspiRoomTargets.push(target);
      qspiRoomControls.profiles[target] = {
        platform: 'NRF52_PLATFORM', otaRole: 'lora-receiver', updateMethods: ['lora'],
        sensorProfile: policy, sensorProfileSource: qspiFixtureSource,
        updateRequirements: {lora: {storage: base.endsWith('_lora_ota') ? 'external_qspi' : 'internal_flash'}},
      };
    }
  }
}
const qspiRoomAssets = qspiRoomTargets.map(target => asset(target + '-ota-' + qspiFixtureFamily + '.uf2'));
const qspiRoomCatalog = picker.buildCatalog([
  release(qspiFixtureFamily, '2026-10-16T00:00:00Z', qspiRoomAssets),
], qspiRoomControls);
assert.deepStrictEqual(qspiRoomCatalog.rows.map(row => row.target), qspiRoomTargets);
for (const hardware of [...newQspiRoomHardware, 'solarxiao_30S', 'solarxiao_33S']) {
  const visible = qspiRoomCatalog.profiles.filter(profile => profile.hardware === hardware);
  assert.deepStrictEqual(visible.map(profile => profile.target).sort(),
    ['full', 'reduced'].map(policy => hardware + '_room_server_lora_ota-' + policy));
  assert(visible.every(profile => profile.sensorProfile &&
    profile.files.every(file => file.target === profile.target)),
    'New QSPI room recommendations must retain qualified sensor policies and exact identities');
}
const retiredRoomOnly = picker.buildCatalog([
  release(qspiFixtureFamily, '2026-10-16T00:00:00Z', qspiRoomAssets.filter(file =>
    !file.name.includes('_room_server_lora_ota-full-') && !file.name.includes('_room_server_lora_ota-reduced-'))),
], qspiRoomControls);
for (const hardware of newQspiRoomHardware) {
  assert.strictEqual(retiredRoomOnly.profiles.filter(profile => profile.hardware === hardware).length, 4,
    'Keep current internal Room identities when the release has no replacement downloads');
}
assert(!retiredRoomOnly.profiles.some(profile => profile.hardware.startsWith('solarxiao_')),
  'The previously established SolarXiao retirement policy remains unconditional');
for (const hardware of newQspiRoomHardware) {
  const base = hardware + '_room_server_lora_ota';
  for (const fault of ['missing_full', 'missing_reduced', 'stale_source', 'mixed_source',
    'internal_storage', 'missing_controls']) {
    const changedControls = JSON.parse(JSON.stringify(qspiRoomControls));
    let files = qspiRoomAssets.filter(file => file.name.startsWith(hardware + '_room_server'));
    if (fault === 'missing_full' || fault === 'missing_reduced') {
      files = files.filter(file => !file.name.startsWith(base + '-' + fault.slice(8) + '-'));
    } else if (fault === 'stale_source') {
      changedControls.profiles[base + '-full'].sensorProfileSource = 'f'.repeat(40);
    } else if (fault === 'mixed_source') {
      changedControls.profiles[base + '-full'].sensorProfileSource = 'a'.repeat(40);
      files = files.map(file => file.name.startsWith(base + '-full-')
        ? asset(file.name.replace(/-[0-9a-f]{8}\.uf2$/, '-aaaaaaaa.uf2')) : file);
    } else if (fault === 'internal_storage') {
      changedControls.profiles[base + '-full'].updateRequirements.lora.storage = 'internal_flash';
    }
    const partial = picker.buildCatalog([
      release(qspiFixtureFamily, '2026-10-16T00:00:00Z', files),
    ], fault === 'missing_controls' ? undefined : changedControls);
    for (const policy of ['full', 'reduced']) {
      assert(partial.profiles.some(profile =>
        profile.target === hardware + '_room_server_lora_ota_no_external_sensors-' + policy),
        hardware + ': keep the existing Room download during incomplete QSPI rollout (' + fault + ')');
    }
  }
}
const liteRepeaterTargets = ['', '_lora_ota_no_external_sensors', '_lora_ota'].flatMap(suffix =>
  ['full', 'reduced'].map(policy => 'LilyGo_T-Echo-Lite_repeater' + suffix + '-' + policy));
const liteRepeaterAssets = liteRepeaterTargets.map(target =>
  asset(target + '-ota-' + qspiFixtureFamily + '.uf2'));
for (const target of liteRepeaterTargets) {
  const policy = target.endsWith('-full') ? 'full' : 'reduced';
  qspiRoomControls.profiles[target] = {
    platform: 'NRF52_PLATFORM', otaRole: 'lora-receiver', updateMethods: ['lora'],
    sensorProfile: policy, sensorProfileSource: qspiFixtureSource,
    updateRequirements: {lora: {storage: /_lora_ota-(?:full|reduced)$/.test(target)
      ? 'external_qspi' : 'internal_flash'}},
  };
}
const liteRepeaterCatalog = picker.buildCatalog([
  release(qspiFixtureFamily, '2026-10-16T00:00:00Z', liteRepeaterAssets),
], qspiRoomControls);
assert.deepStrictEqual(liteRepeaterCatalog.profiles.map(profile => profile.target).sort(),
  ['full', 'reduced'].map(policy => 'LilyGo_T-Echo-Lite_repeater_lora_ota-' + policy));
assert.deepStrictEqual(liteRepeaterCatalog.rows.map(row => row.target), liteRepeaterTargets);
const oldLiteRepeaterLink = picker.selectionFromUrl(
  'https://example.com/p/?s=1.hLilyGo_T-Echo-Lite.rrepeater.olora-receiver.ffull.vdefault',
  currentCatalog.profiles);
assert.deepStrictEqual(oldLiteRepeaterLink.unavailable, []);
assert.strictEqual(oldLiteRepeaterLink.filters.role, 'repeater');
assert.strictEqual(oldLiteRepeaterLink.filters.ota, 'lora-receiver');
assert.deepStrictEqual(currentCatalog.profiles.filter(profile =>
  picker.profileMatchesFacets(profile, oldLiteRepeaterLink.filters)).map(profile => profile.target),
  ['LilyGo_T-Echo-Lite_repeater_lora_ota_no_external_sensors-full']);
for (const fault of ['missing_full', 'missing_reduced', 'stale_source', 'missing_controls']) {
  const changedControls = JSON.parse(JSON.stringify(qspiRoomControls));
  let files = liteRepeaterAssets;
  const base = 'LilyGo_T-Echo-Lite_repeater_lora_ota';
  if (fault === 'missing_full' || fault === 'missing_reduced') {
    files = files.filter(file => !file.name.startsWith(base + '-' + fault.slice(8) + '-'));
  } else if (fault === 'stale_source') {
    changedControls.profiles[base + '-full'].sensorProfileSource = 'f'.repeat(40);
  }
  const partial = picker.buildCatalog([
    release(qspiFixtureFamily, '2026-10-16T00:00:00Z', files),
  ], fault === 'missing_controls' ? undefined : changedControls);
  for (const policy of ['full', 'reduced']) {
    assert(partial.profiles.some(profile =>
      profile.target === 'LilyGo_T-Echo-Lite_repeater_lora_ota_no_external_sensors-' + policy),
      'Keep existing Lite repeater functionality during incomplete QSPI rollout: ' + fault);
  }
}
for (const hardware of ['LilyGo_T-Echo_Card', 'muzi_base_uno', 'muzi_base_duo', 'Nano_G2_Ultra']) {
  const original = Object.keys(currentControls.profiles).filter(target =>
    target.startsWith(hardware + '_repeater_') || target.startsWith(hardware + '_room_server_'));
  assert(original.length > 0, 'The fixture must exercise each hardware-pending board');
  for (const target of original) {
    assert(currentCatalog.profiles.some(profile => profile.target === target),
      'Hardware-pending QSPI boards must retain their supported current firmware');
  }
}
for (const hardware of fixedQspiHardware) {
  const base = hardware + '_repeater';
  const visible = currentCatalog.profiles.filter(profile => profile.hardware === hardware && profile.role === 'repeater');
  assert.deepStrictEqual(visible.map(profile => profile.target).sort(),
    ['full', 'reduced'].map(policy => base + '-' + policy),
    'Qualified QSPI canonical pairs must replace duplicate repeater recommendations');
  for (const policy of ['full', 'reduced']) {
    assert(currentCatalog.rows.some(row => row.target === base + '_lora_ota_no_external_sensors-' + policy));
  }
  for (const fault of ['missing_full', 'missing_reduced', 'stale_source', 'mixed_source',
    'internal_storage', 'missing_controls']) {
    const changedControls = JSON.parse(JSON.stringify(currentControls));
    let files = currentAssets.filter(file => file.name.startsWith(base + '-full-') ||
      file.name.startsWith(base + '-reduced-') || file.name.startsWith(base + '_lora_ota_no_external_sensors-'));
    if (fault.startsWith('missing_') && fault !== 'missing_controls') {
      files = files.filter(file => !file.name.startsWith(base + '-' + fault.slice('missing_'.length) + '-'));
    } else if (fault === 'stale_source') {
      changedControls.profiles[base + '-full'].sensorProfileSource = 'f'.repeat(40);
    } else if (fault === 'mixed_source') {
      changedControls.profiles[base + '-full'].sensorProfileSource = 'a'.repeat(40);
      files = files.map(file => file.name.startsWith(base + '-full-')
        ? asset(file.name.replace(/-[0-9a-f]{8}\.uf2$/, '-aaaaaaaa.uf2')) : file);
    } else if (fault === 'internal_storage') {
      changedControls.profiles[base + '-full'].updateRequirements.lora.storage = 'internal_flash';
    }
    const partial = picker.buildCatalog([
      release(currentControls.familyTag, '2026-10-16T00:00:00Z', files),
    ], fault === 'missing_controls' ? undefined : changedControls);
    for (const policy of ['full', 'reduced']) {
      assert(partial.profiles.some(profile => profile.target === base + '_lora_ota_no_external_sensors-' + policy),
        hardware + ': retain exact aliases when canonical QSPI qualification is incomplete (' + fault + ')');
    }
  }
}
const xiaoBridgeBase = 'Xiao_nrf52_repeater_bridge_rs232';
const xiaoBridgeBases = [xiaoBridgeBase, xiaoBridgeBase + '_lora_ota_no_external_sensors'];
assert(['full', 'reduced'].every(policy => currentCatalog.profiles.some(profile =>
  profile.target === xiaoBridgeBase + '-' + policy)),
  'The old canonical image has no merged bridge proof and must retain both bridge downloads');
const mergedXiaoControls = JSON.parse(JSON.stringify(currentControls));
for (const policy of ['full', 'reduced']) {
  Object.assign(mergedXiaoControls.profiles['Xiao_nrf52_repeater-' + policy], {
    rs232: true, rs232Merged: true,
    rs232Source: currentControls.profiles['Xiao_nrf52_repeater-' + policy].sensorProfileSource,
  });
  mergedXiaoControls.profiles[xiaoBridgeBases[1] + '-' + policy] = {
    ...currentControls.profiles[xiaoBridgeBase + '-' + policy],
  };
}
const xiaoRepeaterAssets = currentAssets.filter(file =>
  file.name.startsWith('Xiao_nrf52_repeater-full-') ||
  file.name.startsWith('Xiao_nrf52_repeater-reduced-') || file.name.startsWith(xiaoBridgeBase + '-'))
  .concat(['full', 'reduced'].map(policy =>
    asset(xiaoBridgeBases[1] + '-' + policy + '-ota-' + currentControls.familyTag + '.uf2')));
const mergedXiaoCatalog = picker.buildCatalog([
  release(currentControls.familyTag, '2026-10-16T00:00:00Z', xiaoRepeaterAssets),
], mergedXiaoControls);
assert.deepStrictEqual(mergedXiaoCatalog.profiles.map(profile => profile.target).sort(),
  ['full', 'reduced'].map(policy => 'Xiao_nrf52_repeater-' + policy));
for (const profile of mergedXiaoCatalog.profiles) {
  assert.deepStrictEqual(picker.profileFieldValues(profile, 'mode'), ['standard', 'rs232']);
  assert(profile.files.every(file => file.target === profile.target));
}
assert(xiaoBridgeBases.every(base => ['full', 'reduced'].every(policy =>
  mergedXiaoCatalog.rows.some(row => row.target === base + '-' + policy))),
  'Retired bridge identities must remain exact searchable compatibility files');
for (const fault of ['missing_full', 'missing_reduced', 'unmerged', 'missing_source', 'stale_source', 'no_rs232']) {
  const changedControls = JSON.parse(JSON.stringify(mergedXiaoControls));
  let files = xiaoRepeaterAssets;
  const info = changedControls.profiles['Xiao_nrf52_repeater-full'];
  if (fault === 'missing_full' || fault === 'missing_reduced') {
    files = files.filter(file => !file.name.startsWith('Xiao_nrf52_repeater-' + fault.slice(8) + '-'));
  } else if (fault === 'unmerged') {
    delete info.rs232Merged;
  } else if (fault === 'missing_source') {
    delete info.rs232Source;
  } else if (fault === 'stale_source') {
    info.rs232Source = 'f'.repeat(40);
  } else {
    info.rs232 = false;
  }
  const partial = picker.buildCatalog([
    release(currentControls.familyTag, '2026-10-16T00:00:00Z', files),
  ], changedControls);
  assert(xiaoBridgeBases.every(base => ['full', 'reduced'].every(policy =>
    partial.profiles.some(profile => profile.target === base + '-' + policy))),
    'Keep bridge functionality until both canonical policies prove merged control: ' + fault);
}
console.log('onboard-QSPI room retirement and qualified repeater alias replacements passed');
for (const [hardware, bases] of [
  ['RAK_4631', ['RAK_4631_repeater_unified_lora_ota', 'RAK_4631_repeater_ethernet']],
  ['RAK_3401', ['RAK_3401_repeater_unified_lora_ota']],
]) {
  const context = {hardware, role: 'repeater'};
  const expected = bases.flatMap(base => ['full', 'reduced'].map(policy => base + '-' + policy));
  const visible = currentCatalog.profiles.filter(profile => picker.profileMatchesFacets(profile, context));
  assert.deepStrictEqual(visible.map(profile => profile.target).sort(), expected.sort(),
    hardware + ' must recommend only combined storage/UART2 images and genuine Ethernet variants');
  const choices = picker.firmwareProfileChoices(currentCatalog.profiles, context);
  assert.strictEqual(choices.length, expected.length, hardware + ' must have one choice per real image');
  assert.strictEqual(new Set(choices.map(choice => choice.label)).size, choices.length,
    hardware + ' must not show duplicate profile labels');
  for (const profile of visible.filter(item => item.target.includes('_unified_lora_ota-'))) {
    assert.deepStrictEqual(picker.profileFieldValues(profile, 'mode'),
      hardware === 'RAK_4631' ? ['standard', 'rs232'] : ['standard']);
    if (hardware === 'RAK_4631') {
      const bridge = picker.runtimeDirections(profile, {mode: 'rs232'})
        .find(section => section.title.startsWith('RS232 bridge'));
      assert(bridge && bridge.note.includes('set bridge.uart 2') && bridge.note.includes('reserve UART1'),
        'Both combined sensor policies must explain the powered-GPS UART1 restriction');
      assert(!bridge.note.includes('pauses UART GPS'));
    }
  }
}
for (const policy of ['full', 'reduced']) {
  const target = 'RAK_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors-' + policy;
  assert(!currentCatalog.profiles.some(profile => profile.target === target),
    'Normal recommendations must prefer UART2 over legacy Serial1');
  assert(currentCatalog.rows.some(row => row.target === target && row.name.startsWith(target + '-')),
    'Existing Serial1 installations must retain exact compatibility downloads');
  assert.strictEqual(currentControls.profiles[target].gps, false);
}
const rakBridgeBase = 'RAK_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors';
const rakPartialAssets = currentAssets.filter(file =>
  file.name.startsWith('RAK_4631_repeater_unified_lora_ota-full-') ||
  file.name.startsWith(rakBridgeBase + '-reduced-'));
const rakPartialCatalog = picker.buildCatalog([
  release(currentControls.familyTag, '2026-10-08T00:00:00Z', rakPartialAssets),
], currentControls);
assert(rakPartialCatalog.profiles.some(profile => profile.target === rakBridgeBase + '-reduced'),
  'A Full combined image must not hide the only available Reduced bridge image');
const rakInversePartialCatalog = picker.buildCatalog([
  release(currentControls.familyTag, '2026-10-08T00:00:00Z', currentAssets.filter(file =>
    file.name.startsWith('RAK_4631_repeater_unified_lora_ota-reduced-') ||
    file.name.startsWith(rakBridgeBase + '-full-'))),
], currentControls);
assert(rakInversePartialCatalog.profiles.some(profile => profile.target === rakBridgeBase + '-full'),
  'A Reduced combined image must not hide the only available Full bridge image');
const expandedEsp32 = currentCatalog.profiles.find(profile =>
  profile.target === 'Ebyte_EoRa-S3_Repeater-full-usb-wifi');
assert(expandedEsp32);
assert.strictEqual(expandedEsp32.ota, 'lora-receiver');
assert.deepStrictEqual(expandedEsp32.loggingModes, ['none', 'usb', 'wifi', 'both']);
assert(picker.installSteps(expandedEsp32, 'bin').some(step =>
  step.includes('exact board/role expansion image')));
assert(picker.installSteps(expandedEsp32, 'merged-bin').some(step =>
  step.includes('get storage.layout')));
assert.strictEqual(
  picker.migrationReleaseUrl(expandedEsp32, expandedEsp32.files[0]),
  'https://github.com/mikecarper/MeshCore/releases/tag/utility-' +
    currentControls.familyTag);
// Infrastructure now ships as the combined Full profile. A Companion remains
// a real, non-expanded negative case; do not invent a removed ordinary image.
const companionEsp32 = currentCatalog.profiles.find(profile =>
  profile.target === 'Ebyte_EoRa-S3_companion_radio_full');
assert(companionEsp32);
assert.strictEqual(
  picker.migrationReleaseUrl(companionEsp32, companionEsp32.files[0]), '');
const ikokaBase = 'ikoka_stick_nrf_30dbm_repeater';
const ikokaProfiles = ['full', 'reduced'].map(policy => {
  const profile = currentCatalog.profiles.find(item => item.target === ikokaBase + '-' + policy);
  assert(profile, 'The qualified current release must retain the ' + policy + ' nRF52 profile');
  assert.strictEqual(profile.sensorProfile, policy);
  assert.strictEqual(profile.feature, policy === 'full' ? 'full' : 'standard');
  assert.strictEqual(profile.ota, 'lora-receiver');
  assert.strictEqual(profile.logging, 'usb-runtime');
  assert.deepStrictEqual(profile.loggingModes, ['none', 'usb']);
  assert.deepStrictEqual(picker.runtimeDirections(profile, {logging: 'usb'})[0].actions[0].commands,
    ['set usb.logging on']);
  return profile;
});
assert(!currentCatalog.profiles.some(profile =>
  [ikokaBase, ikokaBase + '_lora_ota_no_external_sensors'].includes(profile.target)));
const ikokaUrl = 'https://example.com/firmware_picker/?chipFamily=nrf52&hardwareFamily=ikoka_stick_nrf_30dbm&hardware=ikoka_stick_nrf_30dbm&role=repeater&variant=default&install=zip&chipAuto=1';
const ikokaRelease = release(currentControls.familyTag, '2026-09-13T00:00:00Z',
  ikokaProfiles.flatMap(profile => {
    const source = currentControls.profiles[profile.target].loggingSource;
    const tag = currentControls.familyTag.replace(/-[0-9a-f]{8}$/, '-' + source.slice(0, 8));
    return ['zip', 'uf2'].map(extension => asset(profile.target + '-ota-' + tag + '.' + extension));
  }));
const ikokaCatalog = picker.buildCatalog([ikokaRelease], currentControls);
const ikokaSelection = picker.selectionFromUrl(ikokaUrl, ikokaCatalog.profiles);
assert.deepStrictEqual(ikokaSelection.unavailable, []);
assert.deepStrictEqual(ikokaCatalog.profiles.filter(profile =>
  picker.profileMatchesFacets(profile, ikokaSelection.filters)).map(profile => profile.target),
  ikokaProfiles.map(profile => profile.target));
for (const profile of ikokaProfiles) {
  const policyUrl = ikokaUrl + '&feature=' + profile.feature + '&ota=lora-receiver';
  const selection = picker.selectionFromUrl(policyUrl, ikokaCatalog.profiles);
  assert.deepStrictEqual(selection.unavailable, []);
  assert.deepStrictEqual(ikokaCatalog.profiles.filter(item =>
    picker.profileMatchesFacets(item, selection.filters)).map(item => item.target), [profile.target]);
  const current = ikokaCatalog.profiles.find(item => item.target === profile.target);
  assert.deepStrictEqual(current.installKinds, ['zip', 'uf2']);
  const choices = picker.firmwareProfileChoices(ikokaCatalog.profiles, {
    hardware: current.hardware, role: current.role, install: 'zip',
  });
  const choice = choices.find(item => item.value === picker.firmwareProfileValue(current));
  assert(choice, 'Both current Full/Reduced profiles must have distinct picker choices');
  assert.deepStrictEqual(ikokaCatalog.profiles.filter(item => picker.profileMatchesFacets(item,
    {...choice.filters, hardware: current.hardware, role: current.role, install: 'zip'}))
    .map(item => item.target), [current.target]);
  const mismatched = picker.buildCatalog([
    release(currentControls.familyTag, '2026-09-13T00:00:00Z', [
      asset(profile.target + '-ota-' +
        currentControls.familyTag.replace(/-[0-9a-f]{8}$/, '-306feebe') + '.zip'),
    ]),
  ], currentControls).profiles[0];
  assert.strictEqual(mismatched.logging, 'none', 'Logging metadata must match the published build source');
  assert.strictEqual(mismatched.sensorProfile, undefined, 'Sensor policy must match the published build source');
}
const capacityProfiles = currentCatalog.profiles.filter(profile => profile.controls.memoryNote);
assert(capacityProfiles.length > 0, 'Regeneration must preserve capacity directions');
for (const profile of capacityProfiles) {
  assert(picker.installSteps(profile, profile.installKinds[0]).includes(profile.controls.memoryNote), profile.target);
}
const currentObserver = currentCatalog.profiles.find(profile =>
  profile.controls && profile.controls.mqtt &&
  profile.controls.loggingModes && profile.controls.loggingModes.includes('both'));
assert(currentObserver);
assert.deepStrictEqual(picker.runtimeDirections(currentObserver, {logging: 'usb'})[0].actions[0].commands,
  ['set logging.output usb', 'get logging.output']);
const combinedControlData = JSON.parse(JSON.stringify(currentControls));
combinedControlData.profiles[currentObserver.target].espnowBridge = true;
const combinedCatalog = picker.buildCatalog([
  release(currentControls.familyTag, '2026-09-13T00:00:00Z', currentAssets),
], combinedControlData);
const combinedObserver = combinedCatalog.profiles.find(profile => profile.target === currentObserver.target);
assert.deepStrictEqual(picker.profileFieldValues(combinedObserver, 'mode'), ['standard', 'espnow']);
assert(picker.profileMatches(combinedObserver, {mode: 'espnow'}, ['mode']));
const combinedDirections = picker.runtimeDirections(combinedObserver, {logging: 'usb'});
assert(combinedDirections.some(section => section.title === 'MQTT broker connections'));
assert(combinedDirections.some(section => section.title === 'ESP-NOW bridge'));
assert.strictEqual(commands(combinedDirections).filter(command => command === 'set mqtt.enabled on').length, 1);
assert.strictEqual(commands(combinedDirections).filter(command => command === 'set espnow.enabled on').length, 1);
assert.strictEqual(commands(combinedDirections).filter(command => command === 'set bridge.enabled on').length, 0);
console.log('current release metadata and capacity directions tests passed');

// The normal Full repeater can carry both independent bridges. Neither its
// mode choices nor its ESP-NOW instructions may overwrite the UART transport.
const bridgeFamily = 'v1.17.1.9-halo-keymind-cascade-dev-5f10e7d6';
const bridgeTargets = ['MKE_s3_repeater-full-logging', 'heltec_v4_tft_repeater-full-logging',
  'Heltec_v2_repeater_bridge_espnow'];
const bridgeProfiles = {
  [bridgeTargets[0]]: {platform: 'ESP32_PLATFORM', rs232: true, espnowBridge: true,
    mqtt: false, updateMethods: ['wifi', 'lora']},
  [bridgeTargets[1]]: {platform: 'ESP32_PLATFORM', rs232: false, espnowBridge: true,
    mqtt: false, updateMethods: ['wifi', 'lora']},
  [bridgeTargets[2]]: {platform: 'ESP32_PLATFORM', rs232: false, espnowBridge: true,
    mqtt: false, updateMethods: []},
};
const bridgeRelease = release(bridgeFamily, '2026-10-05T00:00:00Z',
  bridgeTargets.map(target => asset(target + '-ota-' + bridgeFamily + '.bin')));
const bridgeCatalog = picker.buildCatalog([bridgeRelease], {
  familyTag: bridgeFamily, profiles: bridgeProfiles, partitionMigrations: {},
});
const findBridge = target => bridgeCatalog.profiles.find(profile => profile.target === target);
const mkeBridge = findBridge(bridgeTargets[0]);
assert.deepStrictEqual(picker.profileFieldValues(mkeBridge, 'mode'), ['standard', 'rs232', 'espnow']);
for (const mode of ['standard', 'rs232', 'espnow']) {
  assert(picker.profileMatches(mkeBridge, {mode}, ['mode']));
  const directions = picker.runtimeDirections(mkeBridge, {mode});
  const uart = directions.find(section => /^RS232 bridge/.test(section.title));
  const wireless = directions.find(section => section.title === 'ESP-NOW bridge');
  assert(uart && wireless);
  assert(commands([uart]).includes('set bridge.enabled on'));
  assert(!commands([uart]).some(command => command.includes('espnow.enabled')));
  assert.deepStrictEqual(wireless.actions.map(action => action.commands), [
    ['set espnow.enabled on'], ['set espnow.enabled off'], ['get espnow.running'],
  ]);
  assert(!commands([wireless]).some(command => command.includes('bridge.enabled')));
  assert(wireless.note.includes('Independent of RS-232'));
}
const plainBridge = findBridge(bridgeTargets[1]);
assert.deepStrictEqual(picker.profileFieldValues(plainBridge, 'mode'), ['standard', 'espnow']);
assert(picker.profileMatches(plainBridge, {mode: 'espnow'}, ['mode']));
const plainDirections = picker.runtimeDirections(plainBridge, {mode: 'espnow'});
assert(!plainDirections.some(section => /^RS232 bridge/.test(section.title)));
assert(commands(plainDirections.filter(section => section.title === 'ESP-NOW bridge'))
  .includes('set bridge.enabled on'));
// Historical dedicated images did not expose espnow.enabled. Keep their
// directions compatible without guessing support from the release version.
const legacyDirections = picker.runtimeDirections(findBridge(bridgeTargets[2]), {mode: 'espnow'});
assert.deepStrictEqual(legacyDirections.find(section => section.title === 'ESP-NOW bridge')
  .actions.map(action => action.commands), [
    ['set bridge.enabled on'], ['set bridge.enabled off'], ['get bridge.running'],
  ]);
const staleBridgeMetadata = picker.buildCatalog([bridgeRelease], {
  familyTag: 'v1.17.1.8', profiles: bridgeProfiles,
});
assert(staleBridgeMetadata.profiles.every(profile => !profile.controls));
assert(!picker.runtimeDirections(staleBridgeMetadata.profiles.find(profile =>
  profile.target === bridgeTargets[0]), {mode: 'espnow'}).some(section => section.title === 'ESP-NOW bridge'));
console.log('combined UART/ESP-NOW picker modes, independent commands and historical compatibility passed');

// MQTT, ESP-NOW and UART coexist in the same qualified Full artifact. UART
// instructions must never use MQTT's historical ESP-NOW bridge alias.
const tripleTargets = ['Heltec_v3_repeater', 'Heltec_WSL3_repeater',
  'RAK_3112_repeater']
  .map(target => target + '-full-usb-wifi');
const tripleCatalog = picker.buildCatalog([
  release(bridgeFamily, '2026-10-05T00:00:00Z', tripleTargets.map(target =>
    asset(target + '-ota-' + bridgeFamily + '.bin'))),
], {
  familyTag: bridgeFamily,
  profiles: Object.fromEntries(tripleTargets.map(target => [target, {
    platform: 'ESP32_PLATFORM', rs232: true, mqtt: true, espnowBridge: true,
    updateMethods: ['wifi', 'lora'],
  }])),
});
for (const profile of tripleCatalog.profiles) {
  assert.deepStrictEqual(picker.profileFieldValues(profile, 'mode'),
    ['standard', 'rs232', 'espnow']);
  const directions = picker.runtimeDirections(profile, {mode: 'rs232'});
  const uart = directions.find(section => /^RS232 bridge/.test(section.title));
  const wireless = directions.find(section => section.title === 'ESP-NOW bridge');
  const mqtt = directions.find(section => section.title === 'MQTT broker connections');
  assert(uart && wireless && mqtt);
  assert.deepStrictEqual(uart.actions.map(action => action.commands), [
    ['set rs232.enabled on', 'get rs232.running'], ['set rs232.enabled off'],
    ['set rs232.enabled off', 'set bridge.baud 115200', 'set rs232.enabled on'],
  ]);
  assert(commands([wireless]).includes('set espnow.enabled on'));
  assert(commands([mqtt]).includes('set mqtt.enabled on'));
  assert(!commands([uart, wireless, mqtt]).some(command => command.includes('bridge.enabled')));
}
assert.strictEqual(tripleCatalog.profiles.length, tripleTargets.length);
console.log('three-transport Full picker uses independent UART, MQTT and ESP-NOW controls');

// T-LoRa cannot fit all three transports in its runtime RAM budget. Both
// capacity-safe Full images remain selectable with their actual capabilities.
const tloraNormalTarget = 'LilyGo_TLora_V2_1_1_6_repeater-full-usb-wifi';
const tloraObserverTarget = 'LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_-full-usb-wifi';
const tloraCatalog = picker.buildCatalog([
  release(bridgeFamily, '2026-10-05T00:00:00Z', [tloraNormalTarget, tloraObserverTarget]
    .map(target => asset(target + '-ota-' + bridgeFamily + '.bin'))),
], {
  familyTag: bridgeFamily,
  profiles: {
    [tloraNormalTarget]: {
      platform: 'ESP32_PLATFORM', rs232: true, mqtt: false, espnowBridge: true,
      updateMethods: ['wifi', 'lora'],
      loggingModes: ['none', 'usb'], loggingControl: 'usb.logging',
    },
    [tloraObserverTarget]: {
      platform: 'ESP32_PLATFORM', rs232: false, mqtt: true, espnowBridge: true,
      updateMethods: ['wifi', 'lora'],
      loggingModes: ['none', 'usb', 'wifi', 'both'], loggingControl: 'logging.output',
    },
  },
});
assert.strictEqual(tloraCatalog.profiles.length, 2);
const tloraNormalProfile = tloraCatalog.profiles.find(profile => profile.target === tloraNormalTarget);
const tloraObserverProfile = tloraCatalog.profiles.find(profile => profile.target === tloraObserverTarget);
assert(tloraNormalProfile && tloraObserverProfile);
assert.deepStrictEqual(picker.profileFieldValues(tloraNormalProfile, 'mode'),
  ['standard', 'rs232', 'espnow']);
assert.deepStrictEqual(picker.profileFieldValues(tloraObserverProfile, 'mode'),
  ['standard', 'espnow']);
assert.deepStrictEqual(picker.profileFieldValues(tloraNormalProfile, 'logging'), ['none', 'usb']);
assert.deepStrictEqual(picker.profileFieldValues(tloraObserverProfile, 'logging'),
  ['none', 'usb', 'wifi', 'both']);
assert(!picker.profileMatches(tloraNormalProfile, {logging: 'wifi'}, ['logging']));
assert(picker.profileMatches(tloraObserverProfile, {logging: 'wifi'}, ['logging']));
const tloraNormalDirections = picker.runtimeDirections(tloraNormalProfile, {mode: 'rs232'});
const tloraObserverDirections = picker.runtimeDirections(tloraObserverProfile, {mode: 'espnow'});
assert(tloraNormalDirections.some(section => /^RS232 bridge/.test(section.title)));
assert(tloraNormalDirections.some(section => section.title === 'ESP-NOW bridge'));
assert(!tloraNormalDirections.some(section => section.title === 'MQTT broker connections'));
assert(tloraObserverDirections.some(section => section.title === 'MQTT broker connections'));
assert(tloraObserverDirections.some(section => section.title === 'ESP-NOW bridge'));
assert(!tloraObserverDirections.some(section => /^RS232 bridge/.test(section.title)));
assert(!commands(tloraObserverDirections).some(command => command.startsWith('set rs232.')));
console.log('T-LoRa RAM exception preserves separate UART and MQTT Full picker choices');

const tlora118Targets = ['LilyGo_TLora_V2_1_1_6_repeater-full-logging', tloraObserverTarget];
const tlora118Profiles = tlora118Targets.map(target => publishedCatalog.profiles.find(profile => profile.target === target));
assert(tlora118Profiles.every(Boolean), 'The current release must exercise both qualified T-LoRa images');
assert.deepStrictEqual(tlora118Profiles.map(profile => profile.variant), ['rs232-bridge', 'mqtt-observer']);
assert(picker.firmwareProfileLabel(tlora118Profiles[0]).includes('RS-232 bridge'));
assert(picker.firmwareProfileLabel(tlora118Profiles[1]).includes('Wi-Fi MQTT observer'));
for (const logging of ['none', 'usb']) {
  for (const mode of ['standard', 'espnow']) {
    const filters = {hardware: 'LilyGo_TLora_V2_1_1_6', role: 'repeater', logging, mode};
    const choices = picker.firmwareProfileChoices(publishedCatalog.profiles, filters);
    assert.strictEqual(choices.length, 2, 'Shared T-LoRa logging/transport choices must still select two real images');
    assert.strictEqual(new Set(choices.map(choice => choice.value)).size, 2);
    assert.strictEqual(new Set(choices.map(choice => choice.label)).size, 2);
    for (const profile of tlora118Profiles) {
      assert(picker.profileMatchesFacets(profile, filters));
      const selected = {...filters, ota: profile.ota, feature: profile.feature, variant: profile.variant, install: 'bin'};
      const url = picker.shortSelectionUrl('https://mikecarper.github.io/MeshCore/firmware_picker/', selected, true);
      const restored = picker.selectionFromUrl(url, publishedCatalog.profiles);
      assert.deepStrictEqual(restored.unavailable, []);
      assert.deepStrictEqual(publishedCatalog.profiles.filter(item =>
        picker.profileMatchesFacets(item, restored.filters)).map(item => item.target), [profile.target],
      'The new T-LoRa profile URL must identify exactly the chosen application');
    }
  }
}
for (const logging of ['wifi', 'both']) {
  assert.deepStrictEqual(tlora118Profiles.filter(profile =>
    picker.profileMatchesFacets(profile, {logging})).map(profile => profile.target), [tlora118Targets[1]],
  'Only the observer image supports direct Wi-Fi MQTT output');
}
assert.deepStrictEqual(tlora118Profiles.filter(profile =>
  picker.profileMatchesFacets(profile, {mode: 'rs232'})).map(profile => profile.target), [tlora118Targets[0]],
'Only the normal T-LoRa image supports the UART bridge');
for (const profile of tlora118Profiles) {
  const original = publishedAssets.find(file => file.name.startsWith(profile.target + '-'));
  assert(original && profile.files.some(file => file.name === original.name && file.url === original.browser_download_url));
  assert(publishedCatalog.rows.some(file => file.name === original.name && file.url === original.browser_download_url),
    'T-LoRa profile labels must preserve exact published filenames and URLs');
}
for (const target of tlora118Targets) {
  const normal = target === tlora118Targets[0];
  const faults = ['missing_logging_source', 'stale_logging_source', 'missing_logging_modes',
    'wrong_logging_control', 'missing_controls_source', 'wrong_hardware'];
  if (normal) faults.push('missing_uart_source', 'stale_uart_source', 'unmerged_uart');
  for (const fault of faults) {
    const info = JSON.parse(JSON.stringify(publishedControls.profiles[target]));
    let changedTarget = target;
    let source = publishedControls.source;
    if (fault === 'missing_logging_source') delete info.loggingSource;
    if (fault === 'stale_logging_source') info.loggingSource = 'b'.repeat(40);
    if (fault === 'missing_logging_modes') delete info.loggingModes;
    if (fault === 'wrong_logging_control') info.loggingControl = normal ? 'logging.output' : 'usb.logging';
    if (fault === 'missing_controls_source') source = undefined;
    if (fault === 'wrong_hardware') changedTarget = target.replace('V2_1_1_6', 'V2_0');
    if (fault === 'missing_uart_source') delete info.rs232Source;
    if (fault === 'stale_uart_source') info.rs232Source = 'b'.repeat(40);
    if (fault === 'unmerged_uart') info.rs232Merged = false;
    const partial = picker.buildCatalog([
      release(publishedControls.familyTag, '2026-10-24T00:00:00Z',
        [asset(changedTarget + '-' + publishedControls.familyTag + '.bin')]),
    ], {...publishedControls, source, profiles: {[changedTarget]: info}});
    assert.strictEqual(partial.profiles.length, 1);
    assert(!['rs232-bridge', 'mqtt-observer'].includes(partial.profiles[0].variant),
      'T-LoRa transport variants require exact source-qualified capability proof: ' + target + ': ' + fault);
  }
}

// Distinct images can share a profile tuple only when another exposed selector
// actually separates them, as with the Tracker V2's different connection modes.
function profilesOverlap(left, right, field) {
  const values = field === 'install' ? left.installKinds : picker.profileFieldValues(left, field);
  const other = field === 'install' ? right.installKinds : picker.profileFieldValues(right, field);
  return values.some(value => other.includes(value));
}
for (let leftIndex = 0; leftIndex < publishedCatalog.profiles.length; leftIndex += 1) {
  const left = publishedCatalog.profiles[leftIndex];
  for (const right of publishedCatalog.profiles.slice(leftIndex + 1)) {
    if (left.hardware !== right.hardware || left.role !== right.role ||
        !['ota', 'feature', 'mode', 'logging', 'install'].every(field => profilesOverlap(left, right, field))) continue;
    assert.notStrictEqual(picker.firmwareProfileValue(left), picker.firmwareProfileValue(right),
      'Overlapping selectors must not merge distinct firmware profile values: ' + left.target + ' / ' + right.target);
    assert.notStrictEqual(picker.firmwareProfileLabel(left), picker.firmwareProfileLabel(right),
      'Overlapping selectors must not show indistinguishable firmware labels: ' + left.target + ' / ' + right.target);
  }
}
console.log('current T-LoRa profiles remain distinct and every overlapping release choice has a unique value and label');

// L1 1W has two real storage layouts for both roles and both sensor policies.
// Their firmware and bootloader packages must not collapse into one button.
// This fixture is the exact eight L1 1W controls from the 1.18.0.1 release;
// its embedded bootloader assets have a different, recorded source hash.
const legacyL1Controls = require('./fixtures/firmware_picker_l1_1w_1_18_0_1_controls.json');
const legacyL1Assets = Object.entries(legacyL1Controls.profiles).map(([target, info]) =>
  asset(target + '-ota-' + legacyL1Controls.familyTag.replace(/-[0-9a-f]{8}$/,
    '-' + info.sensorProfileSource.slice(0, 8)) + '.uf2'));
const legacyL1Catalog = picker.buildCatalog([
  release(legacyL1Controls.familyTag, '2026-10-24T00:00:00Z', legacyL1Assets),
], legacyL1Controls);
assert.strictEqual(legacyL1Catalog.profiles.length, 8);
for (const role of ['repeater', 'room_server']) {
  for (const policy of ['full', 'reduced']) {
    for (const bootloader of ['', '-with-bootloader-2.4.12']) {
      const internalTarget = 'WioTrackerL1-1W_' + role + '_lora_ota_no_external_sensors' + bootloader + '-' + policy;
      const externalTarget = 'WioTrackerL1-1W_' + role + '_lora_ota' + bootloader + '-' + policy;
      const internal = publishedCatalog.profiles.find(profile => profile.target === internalTarget);
      const external = publishedCatalog.profiles.find(profile => profile.target === externalTarget);
      assert(internal && external, 'Both L1 1W storage choices must remain selectable');
      assert(picker.firmwareProfileLabel(external).includes('External QSPI'));
      assert(!picker.firmwareProfileLabel(internal).includes('External QSPI'));
      const legacyVariant = (policy === 'reduced' ? 'no-external-sensors' : '') +
        (bootloader ? (policy === 'reduced' ? '-' : '') + 'with-bootloader-2-4-12' : '');
      assert.strictEqual(internal.variant, legacyVariant || 'default',
        'The pre-existing variant must continue to select the internal image');
      const legacyProfile = legacyL1Catalog.profiles.find(profile => profile.target === internalTarget);
      assert(legacyProfile && legacyProfile.variant === (legacyVariant || 'default'));
      const oldLink = picker.shortSelectionUrl('https://mikecarper.github.io/MeshCore/firmware_picker/',
        {hardware: legacyProfile.hardware, role: legacyProfile.role, ota: legacyProfile.ota,
          feature: legacyProfile.feature, variant: legacyProfile.variant}, true);
      const restoredOldLink = picker.selectionFromUrl(oldLink, publishedCatalog.profiles);
      assert.deepStrictEqual(restoredOldLink.unavailable, [], 'Existing 1.18.0.1 links must remain valid');
      assert.deepStrictEqual(publishedCatalog.profiles.filter(item =>
        picker.profileMatchesFacets(item, restoredOldLink.filters)).map(item => item.target), [internalTarget],
      'Existing 1.18.0.1 links must not switch storage layout');
      assert.strictEqual(external.variant, 'external-qspi' + (bootloader ? '-with-bootloader-2-4-12' : ''));
      assert.notStrictEqual(picker.firmwareProfileValue(internal), picker.firmwareProfileValue(external));
      for (const profile of [internal, external]) {
        const selection = {hardware: profile.hardware, role: profile.role, ota: profile.ota,
          feature: profile.feature, variant: profile.variant};
        const url = picker.shortSelectionUrl('https://mikecarper.github.io/MeshCore/firmware_picker/', selection, true);
        const restored = picker.selectionFromUrl(url, publishedCatalog.profiles);
        assert.deepStrictEqual(restored.unavailable, []);
        assert.deepStrictEqual(publishedCatalog.profiles.filter(item =>
          picker.profileMatchesFacets(item, restored.filters)).map(item => item.target), [profile.target]);
      }
    }
  }
}
{
  const internal = 'WioTrackerL1-1W_repeater_lora_ota_no_external_sensors-full';
  const external = 'WioTrackerL1-1W_repeater_lora_ota-full';
  const targets = [internal, external];
  for (const target of targets) {
    for (const fault of ['missing-controls', 'missing-storage', 'wrong-storage', 'stale-source', 'wrong-policy']) {
      const metadata = structuredClone(publishedControls);
      const info = metadata.profiles[target];
      if (fault === 'missing-controls') delete metadata.profiles[target];
      if (fault === 'missing-storage') delete info.updateRequirements.lora.storage;
      if (fault === 'wrong-storage') info.updateRequirements.lora.storage = target === internal ? 'external_qspi' : 'internal_flash';
      if (fault === 'stale-source') info.sensorProfileSource = 'a'.repeat(40);
      if (fault === 'wrong-policy') info.sensorProfile = 'reduced';
      const catalog = picker.buildCatalog([
        release(publishedControls.familyTag, '2026-10-24T00:00:00Z',
          targets.map(name => asset(name + '-' + publishedAssetTag(name) + '.uf2'))),
      ], metadata);
      assert(!catalog.profiles.some(profile => profile.target === target),
        'Unsafe storage or sensor metadata must hide the affected choice: ' + target + ': ' + fault);
      assert.strictEqual(catalog.unavailableL1OneWattProfiles, 2,
        'Both storage choices must be withheld when their distinction is unverified');
      assert(!catalog.profiles.some(profile => targets.includes(profile.target)),
        'The sibling must not be recommended automatically: ' + target + ': ' + fault);
      assert(catalog.rows.some(row => row.target === target), 'Exact downloads remain in advanced search');
      const oldVariant = target === internal ? 'default' : 'external-qspi';
      const oldUrl = picker.shortSelectionUrl('https://mikecarper.github.io/MeshCore/firmware_picker/',
        {hardware: 'WioTrackerL1-1W', role: 'repeater', ota: 'lora-receiver', feature: 'full', variant: oldVariant}, true);
      const restored = picker.selectionFromUrl(oldUrl, catalog.profiles);
      assert(restored.unavailable.includes('variant=' + oldVariant),
        'A saved link must report its unverified target unavailable, not select the other storage layout');
    }
  }
}
{
  const internal = 'WioTrackerL1-1W_repeater_lora_ota_no_external_sensors-with-bootloader-2.4.12-full';
  const external = 'WioTrackerL1-1W_repeater_lora_ota-with-bootloader-2.4.12-full';
  for (const target of [internal, external]) {
    for (const fault of ['missing-bootloader', 'stale-bootloader-source', 'bad-bootloader-hash']) {
      const metadata = structuredClone(publishedControls);
      const info = metadata.profiles[target];
      if (fault === 'missing-bootloader') delete info.embeddedBootloader;
      if (fault === 'stale-bootloader-source') info.embeddedBootloaderSource = 'a'.repeat(40);
      if (fault === 'bad-bootloader-hash') info.embeddedBootloader.candidate_sha256 = 'invalid';
      const catalog = picker.buildCatalog([
        release(publishedControls.familyTag, '2026-10-24T00:00:00Z',
          [internal, external].map(name => asset(name + '-' + publishedAssetTag(name) + '.uf2'))),
      ], metadata);
      assert(!catalog.profiles.some(profile => profile.target === target),
        'Invalid bootloader metadata must hide its exact target: ' + target + ': ' + fault);
      assert.strictEqual(catalog.unavailableL1OneWattProfiles, 2);
      assert(!catalog.profiles.some(profile => profile.target === internal || profile.target === external));
    }
  }
}
console.log('L1 1W storage choices retain exact targets, labels, URLs and metadata gates');

// Standalone migration files must match the exact board, role, release, and URL.
const migrationFamily = currentControls.familyTag;
const utilityTag = 'utility-' + migrationFamily;
const utilityUrl = 'https://github.com/mikecarper/MeshCore/releases/tag/' + utilityTag;
function migrationFile(packageName, suffix, tag = migrationFamily) {
  const name = packageName + '-' + tag + '-' + suffix;
  return {...asset(name), browser_download_url:
    'https://github.com/mikecarper/MeshCore/releases/download/utility-' + tag + '/' + name};
}
function pair(packageName, combined = true) {
  return [migrationFile(packageName, combined ? 'expander.bin' : 'wifi-bridge.bin'),
    migrationFile(packageName, combined ? 'expander.mota' : 'lora-bridge.mota'),
    migrationFile(packageName, 'migration.json')];
}
const migrationAssets = Object.values(currentControls.partitionMigrations).flatMap(name => pair(name));
function migrationCatalog(assets = migrationAssets, metadata = currentControls, utilityOverrides = {}) {
  return picker.buildCatalog([
    release(migrationFamily, '2026-09-13T00:00:00Z', currentAssets.map(item => ({
      ...item, browser_download_url: 'https://github.com/mikecarper/MeshCore/releases/download/' +
        migrationFamily + '/' + item.name,
    }))),
    release(utilityTag, '2026-09-13T00:00:01Z', assets, utilityOverrides),
  ], metadata);
}
const withMigrations = migrationCatalog();
// Publishing an exact Full image for an older OTA target must not hide it
// behind a newer observer or display-consolidated profile.
const exactMigrationTargets = [
  'Station_G2_repeater-full-usb-wifi',
  'Station_G2_room_server-full-usb-wifi',
  'heltec_v4_expansionkit_repeater-full-usb-wifi',
  'heltec_rc32_without_display_repeater-full-usb-wifi',
  'heltec_rc32_without_display_room_server-full-usb-wifi',
  'heltec_rc32_without_display_sensor-full-logging',
  'Station_G3_ESP32_logging_repeater-full-usb-wifi',
  'Station_G2_logging_repeater-full-usb-wifi',
];
const exactControls = {...currentControls, profiles: {...currentControls.profiles}};
const exactFirmwareAssets = currentAssets.filter(item => !exactMigrationTargets.some(target =>
  item.name === target + '-' + migrationFamily + '.bin'));
for (const target of exactMigrationTargets) {
  exactControls.profiles[target] = exactControls.profiles[target] || {
    ...exactControls.profiles['Station_G3_ESP32_repeater-full-usb-wifi'],
  };
  const name = target + '-ota-' + migrationFamily + '.bin';
  if (!exactFirmwareAssets.some(item => item.name === name)) exactFirmwareAssets.push(asset(name));
}
const exactCatalog = picker.buildCatalog([
  release(migrationFamily, '2026-09-13T00:00:00Z', exactFirmwareAssets.map(item => ({
    ...item, browser_download_url: 'https://github.com/mikecarper/MeshCore/releases/download/' +
      migrationFamily + '/' + item.name,
  }))),
  release(utilityTag, '2026-09-13T00:00:01Z', migrationAssets),
], exactControls);
for (const target of exactMigrationTargets) {
  const profile = exactCatalog.profiles.find(item => item.target === target);
  assert(profile, 'Exact migration Full must remain selectable: ' + target);
  assert(profile.installKinds.includes('bin'), target + ' must expose its ordinary Full .bin');
  assert(profile.files.some(file => file.name === target + '-ota-' + migrationFamily + '.bin'),
    target + ' must expose the exact application, not a replacement');
  const key = target.replace(/-full-(?:logging|usb-wifi)$/, '');
  assert.deepStrictEqual(picker.migrationLinks(profile, profile.files[0]),
    directLinks(exactControls.partitionMigrations[key]), target);
}
const exactWithoutUtility = picker.buildCatalog([
  release(migrationFamily, '2026-09-13T00:00:00Z', exactFirmwareAssets.map(item => ({
    ...item, browser_download_url: 'https://github.com/mikecarper/MeshCore/releases/download/' +
      migrationFamily + '/' + item.name,
  }))),
], exactControls);
for (const target of exactMigrationTargets) {
  const profile = exactWithoutUtility.profiles.find(item => item.target === target);
  assert(profile, 'Keep exact Full available when migration files are absent: ' + target);
  assert.deepStrictEqual(picker.migrationLinks(profile, profile.files[0]), [], target);
}
for (const role of ['repeater', 'room_server']) {
  const plain = exactCatalog.profiles.find(item => item.target === 'Station_G2_' + role + '-full-usb-wifi');
  const observer = exactCatalog.profiles.find(item => item.target === 'Station_G2_' + role + '_observer_mqtt-full-usb-wifi');
  assert(observer, 'Published observer identity must remain visible: ' + role);
  assert.notStrictEqual(picker.firmwareProfileValue(plain), picker.firmwareProfileValue(observer));
  assert.notStrictEqual(picker.firmwareProfileLabel(plain), picker.firmwareProfileLabel(observer));
  assert.deepStrictEqual(picker.migrationLinks(observer, observer.files[0]), [],
    'Observer identity must never borrow a plain-target migration');
}
for (let i = 0; i < exactCatalog.profiles.length; i += 1) {
  const left = exactCatalog.profiles[i];
  for (const right of exactCatalog.profiles.slice(i + 1)) {
    if (!exactMigrationTargets.includes(left.target) && !exactMigrationTargets.includes(right.target)) continue;
    if (left.hardware !== right.hardware || left.role !== right.role ||
        !['ota', 'feature', 'mode', 'logging', 'install'].every(field => profilesOverlap(left, right, field))) continue;
    assert.notStrictEqual(picker.firmwareProfileValue(left), picker.firmwareProfileValue(right),
      'Exact-target profiles must remain independently selectable: ' + left.target + ' / ' + right.target);
  }
}
assert.strictEqual(withMigrations.rows.length, currentCatalog.rows.length,
  'Migration images must not become ordinary firmware choices');
function directLinks(packageName, combined = true) {
  const files = pair(packageName, combined);
  return [
    {url: files[0].browser_download_url, label: 'Download expansion for Wi-Fi (.bin)'},
    {url: files[1].browser_download_url, label: 'Download expansion for LoRa (.mota)'},
  ];
}
function linksFor(profile) { return picker.migrationLinks(profile, profile.files[0]); }
const expandedWithMigration = withMigrations.profiles.find(profile => profile.target === expandedEsp32.target);
assert.strictEqual(expandedWithMigration.migrationPackage, 'ebyte-eora-s3-repeater');
assert.deepStrictEqual(linksFor(expandedWithMigration), directLinks('ebyte-eora-s3-repeater'));
const alteredFull = {...expandedWithMigration, files: expandedWithMigration.files.map(file => ({
  ...file, name: file.name.replace(/\.bin$/, '-cafebeef.bin'),
}))};
assert.strictEqual(picker.migrationAssetsForProfile(alteredFull, []), null,
  'A corrected Full binary must not inherit migration assets bound to earlier release bytes');
const misplacedFull = {...expandedWithMigration, files: expandedWithMigration.files.map(file => ({
  ...file, url: file.url.replace('/mikecarper/', '/someone-else/'),
}))};
assert.strictEqual(picker.migrationAssetsForProfile(misplacedFull, []), null,
  'A Full binary from another release path must not receive this migration');
const directTarget = expandedEsp32.target;
const directPackage = 'ebyte-eora-s3-repeater';
function directMigrationLinks(catalog) {
  return linksFor(catalog.profiles.find(item => item.target === directTarget));
}
const g2PickerUrl = 'https://mikecarper.github.io/MeshCore/firmware_picker/' +
  '?chipFamily=esp32&hardwareFamily=Station_G2&hardware=Station_G2&role=repeater&mode=espnow&install=bin&chipAuto=1';
const g2Selection = picker.selectionFromUrl(g2PickerUrl, withMigrations.profiles);
assert.deepStrictEqual(g2Selection.unavailable, []);
const g2Selected = withMigrations.profiles.filter(profile =>
  picker.profileMatchesFacets(profile, g2Selection.filters));
assert.deepStrictEqual(g2Selected.map(profile => profile.target),
  ['Station_G2_repeater_observer_mqtt-full-usb-wifi']);
assert.deepStrictEqual(linksFor(g2Selected[0]), [],
  'An Observer Full image cannot borrow a non-Observer migration');

// Every target uses exact release-bound files; both fallback transport bridges
// and the two containers of a combined expander are individually downloadable.
for (const [target, packageName] of Object.entries(currentControls.partitionMigrations)) {
  for (const suffix of ['-full-logging', '-full-usb-wifi']) {
    const fullTarget = target + suffix;
    const fullName = fullTarget + '-' + migrationFamily + '.bin';
    const profile = Object.assign(picker.parseTargetProfile(fullTarget), {
      releaseFamily: migrationFamily, controls: {platform: 'ESP32_PLATFORM'},
      files: [{name: fullName, installKind: 'bin', url: 'https://github.com/mikecarper/MeshCore/releases/download/' + migrationFamily + '/' + fullName,
        releaseUrl: 'https://github.com/mikecarper/MeshCore/releases/tag/' + migrationFamily}],
    });
    profile.migrationPackage = picker.migrationPackageForProfile(profile, currentControls.partitionMigrations);
    const rows = migrationAssets.map(item => ({name: item.name, url: item.browser_download_url,
      releaseTag: utilityTag, releaseUrl: utilityUrl}));
    profile.migrationAssets = picker.migrationAssetsForProfile(profile, rows);
    assert.strictEqual(profile.migrationPackage, packageName, fullTarget);
    assert(profile.migrationAssets.combined, fullTarget);
    assert.deepStrictEqual(linksFor(profile), directLinks(packageName), fullTarget);
  }
}
assert.deepStrictEqual(linksFor(companionEsp32), []);
for (const profile of ikokaProfiles) assert.deepStrictEqual(linksFor(profile), []);
const unmappedVariant = withMigrations.profiles.find(profile =>
  profile.target === 'Station_G3_ESP32_r2_repeater_observer_mqtt-full-usb-wifi');
assert(unmappedVariant);
assert.deepStrictEqual(linksFor(unmappedVariant), [], 'Unlisted revisions cannot borrow another recipe');

const withoutDirectAssets = migrationAssets.filter(item => !item.name.startsWith(directPackage + '-' + migrationFamily));
assert.deepStrictEqual(directMigrationLinks(migrationCatalog(withoutDirectAssets)), [], 'Missing files remain unavailable');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...withoutDirectAssets,
  ...pair(directPackage).slice(0, 2)])), [], 'An image pair without its release manifest must not be offered');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...migrationAssets,
  migrationFile(directPackage, 'migration.json')])), [], 'Duplicate release manifests must not be offered');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...withoutDirectAssets, ...pair('ebyte-eora-s3-repeater', false)])),
  directLinks('ebyte-eora-s3-repeater', false), 'Separate transport bridges are available when needed');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...migrationAssets, ...pair('ebyte-eora-s3-repeater', false).slice(0, 2)])),
  directLinks('ebyte-eora-s3-repeater'), 'Prefer the combined expander');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...withoutDirectAssets,
  migrationFile('ebyte-eora-s3-repeater', 'expander.bin'), ...pair('ebyte-eora-s3-repeater', false)])),
  [directLinks('ebyte-eora-s3-repeater')[0]], 'Never mix an expander with a different fallback');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...withoutDirectAssets,
  ...pair('ebyte-eora-s3-repeater').map(item => ({...item, name: item.name.replace(migrationFamily, family)}))])), [],
  'A file for another release is not a match');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog(migrationAssets, currentControls,
  {tag_name: 'logging-' + migrationFamily})), [], 'Require the matching utility page');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...migrationAssets,
  migrationFile('ebyte-eora-s3-repeater', 'expander.bin')])), [directLinks('ebyte-eora-s3-repeater')[1]],
  'A duplicate match makes only that format unavailable');
for (const badUrl of ['javascript:alert(1)', 'https://example.com/expander.bin',
  migrationFile('ebyte-eora-s3-repeater', 'expander.bin').browser_download_url.replace('/mikecarper/', '/someone-else/'),
  migrationFile('station-g2-repeater', 'expander.bin').browser_download_url]) {
  assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...withoutDirectAssets,
    migrationFile('ebyte-eora-s3-repeater', 'migration.json'),
    {...migrationFile('ebyte-eora-s3-repeater', 'expander.bin'), browser_download_url: badUrl}])), [], badUrl);
}
assert.deepStrictEqual(directMigrationLinks(migrationCatalog(migrationAssets, currentControls,
  {html_url: utilityUrl.replace('/mikecarper/', '/someone-else/')})), []);
assert.deepStrictEqual(directMigrationLinks(migrationCatalog(migrationAssets,
  {...currentControls, partitionMigrations: undefined})), [], 'Missing lookup cannot guess links');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog(migrationAssets,
  {...currentControls, familyTag: family})), [], 'Stale controls cannot supply links');
const oldZip = migrationFile('ebyte-eora-s3-repeater', 'migration.zip');
assert.deepStrictEqual(directMigrationLinks(migrationCatalog([...withoutDirectAssets, oldZip])), [],
  'Older ZIP-only releases must not offer an archive as an expansion image');
console.log('exact standalone partition-expansion links passed for all lookup recipes');

assert.strictEqual(nrf.chipFamily, 'nrf52');
assert.strictEqual(mqttCompanion.chipFamily, 'esp32');
assert.deepStrictEqual(picker.facetValues(controlled.profiles, {chipFamily: 'nrf52'}, 'hardwareFamily'), ['RAK_4631']);
assert(stale.profiles.every(p => p.chipFamily === 'unknown'));

const chipReleases = [release(family, '2026-09-01T00:00:00Z', [
  asset('pico_repeater-' + family + '.uf2'),
  asset('pico_room_server-' + family + '.uf2'),
  asset('wio-e5-repeater-' + family + '.hex'),
  asset('unlisted_repeater-' + family + '.uf2'),
])];
const chipCatalog = picker.buildCatalog(chipReleases, {familyTag: family, profiles: {
  pico_repeater: {platform: 'RP2040_PLATFORM'},
  'wio-e5-repeater': {platform: 'STM32_PLATFORM'},
}});
assert.deepStrictEqual(picker.uniqueValues(chipCatalog.profiles, 'chipFamily').sort(), ['rp2040', 'stm32', 'unknown']);
const sibling = chipCatalog.profiles.find(p => p.target === 'pico_room_server');
assert.strictEqual(sibling.chipFamily, 'rp2040');
assert.strictEqual(sibling.controls, undefined, 'Chip inheritance must not invent runtime controls');
assert.strictEqual(chipCatalog.profiles.find(p => p.target === 'unlisted_repeater').chipFamily, 'unknown', 'UF2 does not identify a chip family');
console.log('chip-family filtering tests passed');

const shareBase = 'https://example.com/firmware_picker/?h=storage#installation-methods';
const shareFilters = {hardwareFamily: 'RAK_4631', hardware: 'RAK_4631',
  chipFamily: 'nrf52', role: 'companion', mode: 'full', feature: 'full',
  logging: 'usb', ota: 'lora-source', variant: 'default', install: 'uf2'};
const shareUrl = picker.selectionUrl(shareBase, shareFilters, true);
const restoredShare = picker.selectionFromUrl(shareUrl, controlled.profiles);
assert.deepStrictEqual(restoredShare.unavailable, []);
assert.strictEqual(restoredShare.automaticChipFamily, true);
for (const field of picker.FACET_FIELDS.filter(f => f !== 'chipFamily')) {
  assert.strictEqual(restoredShare.filters[field], shareFilters[field], field);
}
assert.strictEqual(new URL(shareUrl).searchParams.get('h'), 'storage');
assert.strictEqual(new URL(shareUrl).hash, '#installation-methods');
assert.strictEqual(picker.selectionUrl(shareUrl, {}, false), shareBase);
const anyChip = picker.selectionFromUrl(picker.selectionUrl(shareBase,
  {...shareFilters, chipFamily: ''}, false), controlled.profiles);
assert.strictEqual(anyChip.automaticChipFamily, false);
assert(!anyChip.filters.chipFamily);
const partialShare = picker.selectionFromUrl(shareBase + '&unused=value', controlled.profiles);
assert.deepStrictEqual(partialShare.filters, {});
const hardwareOnly = picker.selectionFromUrl('https://example.com/?hardware=RAK_4631', controlled.profiles);
assert.strictEqual(hardwareOnly.filters.hardwareFamily, 'RAK_4631');
assert.strictEqual(hardwareOnly.automaticChipFamily, true);
const staleShare = picker.selectionFromUrl('https://example.com/?hardware=RAK_4631&role=companion&variant=removed&install=bin', controlled.profiles);
assert.strictEqual(staleShare.filters.hardware, 'RAK_4631');
assert.strictEqual(staleShare.filters.role, 'companion');
assert.deepStrictEqual(staleShare.unavailable, ['variant=removed', 'install=bin']);
const escapedShare = picker.selectionFromUrl('https://example.com/?role=%3Cscript%3E', controlled.profiles);
assert.deepStrictEqual(escapedShare.filters, {});
assert.deepStrictEqual(escapedShare.unavailable, ['role=<script>']);
console.log('shareable picker URL tests passed');

// Compact links navigate to the picker and retain the same selection semantics.
// Parameter values stay readable rather than depending on catalog row numbers.
const shortShareBase = 'https://example.com/p/?h=storage#installation-methods';
const shortShareUrl = picker.shortSelectionUrl(shortShareBase, shareFilters, true);
const shortShareParsedUrl = new URL(shortShareUrl);
assert.strictEqual(shortShareParsedUrl.pathname, '/p/');
assert.strictEqual(shortShareParsedUrl.searchParams.get('h'), 'storage');
assert.strictEqual(shortShareParsedUrl.hash, '#installation-methods');
assert(shortShareUrl.length < shareUrl.length);
assert.strictEqual(shortShareParsedUrl.searchParams.get('s'),
  '1.hRAK_4631.rcompanion.lusb.olora-source.mfull.ffull.vdefault.iuf2');
assert(picker.FACET_FIELDS.every(field => !shortShareParsedUrl.searchParams.has(field)));
assert(!shortShareParsedUrl.searchParams.has('chipAuto'));
const restoredShortShare = picker.selectionFromUrl(shortShareUrl, controlled.profiles);
assert.deepStrictEqual(restoredShortShare, restoredShare);
assert.strictEqual(picker.shortSelectionUrl(shortShareUrl, {}, false), shortShareBase);
assert.strictEqual(picker.selectionUrl(shortShareUrl, {}, false), shortShareBase,
  'Legacy serialization must also remove the compact selection when clearing');

const manualShortShare = picker.shortSelectionUrl(shortShareBase, shareFilters, false);
const manualShortSelection = picker.selectionFromUrl(manualShortShare, controlled.profiles);
assert.strictEqual(manualShortSelection.automaticChipFamily, false);
for (const field of picker.FACET_FIELDS) {
  assert.strictEqual(manualShortSelection.filters[field], shareFilters[field], field);
}
assert(new URL(manualShortShare).searchParams.get('s').split('.').includes('a0'));
const anyChipShortSelection = picker.selectionFromUrl(picker.shortSelectionUrl(shortShareBase,
  {...shareFilters, chipFamily: ''}, false), controlled.profiles);
assert.strictEqual(anyChipShortSelection.automaticChipFamily, false);
assert(!anyChipShortSelection.filters.chipFamily);
assert.strictEqual(anyChipShortSelection.filters.hardware, 'RAK_4631');

const partialShortShare = picker.shortSelectionUrl(shortShareBase,
  {hardwareFamily: 'RAK_4631', hardware: 'RAK_4631', role: 'companion'}, true);
assert.strictEqual(new URL(partialShortShare).searchParams.get('s'), '1.hRAK_4631.rcompanion');
assert.deepStrictEqual(picker.selectionFromUrl(partialShortShare, controlled.profiles), {
  filters: {hardwareFamily: 'RAK_4631', hardware: 'RAK_4631', role: 'companion'},
  automaticChipFamily: true, unavailable: [],
});
const familyOnlyShortSelection = picker.selectionFromUrl(picker.shortSelectionUrl(shortShareBase,
  {hardwareFamily: 'RAK_4631'}, true), controlled.profiles);
assert.deepStrictEqual(familyOnlyShortSelection.filters, {hardwareFamily: 'RAK_4631'});
assert.strictEqual(familyOnlyShortSelection.automaticChipFamily, true);

// Opening, editing and clearing a compact link must not resurrect stale choices.
const changedShortSelection = {...restoredShortShare.filters, install: ''};
const editedShortShare = picker.shortSelectionUrl(shortShareUrl, changedShortSelection, true);
const editedShortSelection = picker.selectionFromUrl(editedShortShare, controlled.profiles);
assert.deepStrictEqual(editedShortSelection.unavailable, []);
assert.strictEqual(editedShortSelection.filters.install, undefined);
assert.strictEqual(new URL(editedShortShare).searchParams.getAll('s').length, 1);
const editedLegacyShare = picker.selectionUrl(shortShareUrl, changedShortSelection, true);
assert(!new URL(editedLegacyShare).searchParams.has('s'));
assert.strictEqual(picker.selectionFromUrl(editedLegacyShare, controlled.profiles).filters.install, undefined);
const compactWithLegacy = shortShareUrl.replace('#installation-methods', '') +
  '&hardware=RAK_3401&role=repeater&chipAuto=0';
assert.deepStrictEqual(picker.selectionFromUrl(compactWithLegacy, controlled.profiles), restoredShortShare,
  'A compact selection must not inherit stale legacy picker fields');
const normalizedCompact = new URL(picker.shortSelectionUrl(compactWithLegacy, shareFilters, true));
assert(!normalizedCompact.searchParams.has('hardware'));
assert(!normalizedCompact.searchParams.has('role'));
assert(!normalizedCompact.searchParams.has('chipAuto'));
assert.strictEqual(normalizedCompact.searchParams.get('h'), 'storage');

const staleShortSelection = picker.selectionFromUrl(
  'https://example.com/p/?s=1.hRAK_4631.rcompanion.vremoved.ibin', controlled.profiles);
assert.strictEqual(staleShortSelection.filters.hardware, 'RAK_4631');
assert.strictEqual(staleShortSelection.filters.role, 'companion');
assert.deepStrictEqual(staleShortSelection.unavailable, ['variant=removed', 'install=bin']);
const escapedShortSelection = picker.selectionFromUrl(
  'https://example.com/p/?s=1.r%253Cscript%253E', controlled.profiles);
assert.deepStrictEqual(escapedShortSelection.filters, {});
assert.deepStrictEqual(escapedShortSelection.unavailable, ['role=<script>']);
for (const malformedQuery of [
  's=', 's=2.hRAK_4631', 's=1.hRAK_4631.hRAK_3401', 's=1.xjunk',
  's=1.h%252', 's=1.a2', 's=1.a0.a0', 's=1.hRAK_4631&s=1.hRAK_3401',
  's=1.', 's=1.h',
]) {
  const invalid = picker.selectionFromUrl('https://example.com/p/?' + malformedQuery, controlled.profiles);
  assert.deepStrictEqual(invalid.filters, {}, malformedQuery);
  assert(invalid.unavailable.length > 0, malformedQuery + ' must explain the invalid selection');
}

// Field delimiters and URL punctuation are data inside a catalog identifier.
const punctuationHardware = 'Board.rev/2 +100%?x#';
const punctuationProfile = {chipFamily: 'esp32', hardwareFamily: 'Board_Family',
  hardware: punctuationHardware, role: 'repeater', logging: 'none', ota: 'none',
  mode: 'standard', feature: 'standard', variant: 'rev.2+hot/cold 50% \u00e9',
  installKinds: ['merged-bin']};
const punctuationFilters = Object.fromEntries(picker.FACET_FIELDS.map(field =>
  [field, field === 'install' ? 'merged-bin' : punctuationProfile[field]]));
const punctuationShortUrl = picker.shortSelectionUrl(shortShareBase, punctuationFilters, false);
const punctuationTokens = new URL(punctuationShortUrl).searchParams.get('s').split('.');
assert.strictEqual(decodeURIComponent(punctuationTokens.find(token => token.startsWith('h')).slice(1)),
  punctuationHardware);
assert(punctuationTokens.includes('gBoard_Family'), 'Different family and hardware IDs must both survive');
const punctuationSelection = picker.selectionFromUrl(punctuationShortUrl, [punctuationProfile]);
assert.deepStrictEqual(punctuationSelection.unavailable, []);
assert.deepStrictEqual(punctuationSelection.filters, punctuationFilters);
assert.strictEqual(punctuationSelection.automaticChipFamily, false);

for (const candidateCatalog of [catalog, controlled, currentCatalog, chipCatalog, withMigrations]) {
  for (const profile of candidateCatalog.profiles) {
    for (const install of profile.installKinds) {
      for (const logging of picker.profileFieldValues(profile, 'logging')) {
        for (const automatic of [false, true]) {
          const chosen = Object.fromEntries(picker.FACET_FIELDS.map(field =>
            [field, field === 'install' ? install : field === 'logging' ? logging :
              picker.profileFieldValues(profile, field)[0] || '']));
          const compactUrl = picker.shortSelectionUrl(shortShareBase, chosen, automatic);
          const compactSelection = picker.selectionFromUrl(compactUrl, candidateCatalog.profiles);
          const legacySelection = picker.selectionFromUrl(
            picker.selectionUrl(shortShareBase, chosen, automatic), candidateCatalog.profiles);
          const choiceDescription = profile.target + ' / ' + install + ' / logging=' + logging +
            ' / automatic=' + automatic;
          assert.deepStrictEqual(compactSelection.unavailable, [], choiceDescription);
          assert.deepStrictEqual(compactSelection, legacySelection, choiceDescription);
          assert(candidateCatalog.profiles.filter(item => picker.profileMatchesFacets(item, compactSelection.filters))
            .includes(profile), profile.target + ' must remain reachable');
        }
      }
    }
  }
}
console.log('compact picker URL compatibility, validation, escaping and catalog round trips passed');

// Exercise the actual short-route script, including its fallback navigation link.
const shortRouteHtml = fs.readFileSync(path.join(__dirname, '../docs/p/index.html'), 'utf8');
const shortRouteScript = shortRouteHtml.match(/<script>([\s\S]*?)<\/script>/);
assert(shortRouteScript, 'The short picker route must contain its navigation script');
for (const routeHref of [
  'https://example.com/MeshCore/p/?s=1.hRAK_4631.rcompanion#installation-methods',
  'https://example.com/MeshCore/p/?s=1.hRAK_4631&url=https%3A%2F%2Fother.test%2Fevil#installation-methods',
  'https://example.com/MeshCore/p/',
]) {
  const sourceUrl = new URL(routeHref);
  const expectedDestination = 'https://example.com/MeshCore/firmware_picker/' +
    sourceUrl.search + sourceUrl.hash;
  const fallbackLink = {href: '../firmware_picker/'};
  const redirectedUrls = [];
  vm.runInNewContext(shortRouteScript[1], {
    URL,
    window: {location: {href: routeHref, search: sourceUrl.search, hash: sourceUrl.hash,
      replace: href => redirectedUrls.push(href)}},
    document: {getElementById: id => {
      assert.strictEqual(id, 'picker-link');
      return fallbackLink;
    }},
  });
  assert.deepStrictEqual(redirectedUrls, [expectedDestination]);
  assert.strictEqual(fallbackLink.href, expectedDestination);
  assert.strictEqual(new URL(fallbackLink.href).origin, sourceUrl.origin);
}
console.log('short picker route preserves selections and redirects only to the same-origin picker');

// One choice carries OTA, feature set and sensor/storage tradeoffs together.
// Every existing profile remains reachable and resolves to its original files.
for (const candidateCatalog of [catalog, controlled, currentCatalog, chipCatalog, withMigrations]) {
  for (const profile of candidateCatalog.profiles) {
    const context = {
      hardwareFamily: profile.hardwareFamily, hardware: profile.hardware,
      role: profile.role, mode: profile.mode, install: profile.installKinds[0],
    };
    const choices = picker.firmwareProfileChoices(candidateCatalog.profiles, context);
    const value = picker.firmwareProfileValue(profile);
    const choice = choices.find(item => item.value === value);
    assert(choice, profile.target);
    assert.deepStrictEqual(choice.filters, {
      ota: profile.ota, feature: profile.feature, variant: profile.variant,
    });
    assert.deepStrictEqual(picker.firmwareProfileFilters(value), choice.filters);
    const chosen = Object.assign({}, context, choice.filters);
    const matches = candidateCatalog.profiles.filter(item => picker.profileMatchesFacets(item, chosen));
    assert(matches.includes(profile), profile.target);
    assert(picker.resolveProfileAssets(matches, context.install)
      .some(item => item.profile === profile), profile.target);
    const linked = picker.selectionFromUrl(picker.selectionUrl(shareBase, chosen, true), candidateCatalog.profiles);
    assert.deepStrictEqual(linked.unavailable, [], profile.target);
    assert.strictEqual(picker.firmwareProfileValue(linked.filters), value, profile.target);
    assert.strictEqual(new Set(choices.map(item => item.value)).size, choices.length);
  }
}

const compactChoice = picker.firmwareProfileChoices(catalog.profiles, {
  hardware: 'Station_G2', role: 'repeater',
}).find(item => item.filters.variant === 'no-external-sensors');
assert(compactChoice);
assert.strictEqual(compactChoice.label, 'Receives LoRa OTA - Reduced optional sensors');
assert.strictEqual(compactChoice.filters.ota, 'lora-receiver');
assert(!compactChoice.label.includes('No I2C'));
const fullChoice = picker.firmwareProfileChoices(catalog.profiles, {
  hardware: 'Station_G2', role: 'companion',
})[0];
assert.strictEqual(fullChoice.label, 'Full - LoRa OTA source only');
assert.strictEqual(fullChoice.filters.ota, 'lora-source');
assert.strictEqual(fullChoice.filters.feature, 'full');
assert.strictEqual(picker.firmwareProfileLabel({ota: 'lora-receiver', feature: 'full', variant: 'default'}),
  'Full - Receives LoRa OTA');
assert(picker.firmwareProfileLabel({ota: 'lora-receiver', feature: 'standard', variant: 'w25q16'})
  .includes('External storage board (W25Q16)'));

// New nRF52 releases keep both sensor policies, using verified release-bound
// controls rather than a publication suffix as evidence of compiled drivers.
const sensorSource = 'deadbeef' + '0'.repeat(32);
const sensorFamily = 'v1.17.1.7-halo-keymind-cascade-dev-deadbeef';
const sensorAssets = [];
const sensorControls = {familyTag: sensorFamily, profiles: {}};
for (const role of ['repeater', 'room_server', 'sensor']) {
  for (const storage of ['', '_w25q16']) {
    const logical = 'RAK_3401_' + role + '_lora_ota_no_external_sensors' + storage;
    for (const policy of ['full', 'reduced']) {
      const publication = logical + '-' + policy;
      for (const extension of ['zip', 'uf2']) {
        sensorAssets.push(asset(publication + '-ota-' + sensorFamily + '.' + extension));
      }
      sensorControls.profiles[publication] = {
        platform: 'NRF52_PLATFORM', otaRole: 'lora-receiver', updateMethods: ['lora'],
        sensorProfile: policy, sensorProfileSource: sensorSource,
      };
    }
  }
}
const sensorReleases = [release(sensorFamily, '2026-10-02T00:00:00Z', sensorAssets)];
const sensorCatalog = picker.buildCatalog(sensorReleases, sensorControls);
assert.strictEqual(sensorCatalog.profiles.length, 12);
const recommendations = picker.recommendedProfiles(sensorCatalog.profiles, {});
assert.strictEqual(recommendations.length, 6);
assert(recommendations.every(item => item.sensorProfile === (item.role === 'sensor' ? 'full' : 'reduced')));
for (const item of sensorCatalog.profiles) {
  const policy = item.target.endsWith('-full') ? 'full' : 'reduced';
  assert.strictEqual(item.sensorProfile, policy);
  assert.strictEqual(item.chipFamily, 'nrf52');
  assert.strictEqual(item.ota, 'lora-receiver');
  assert.strictEqual(item.feature, policy === 'full' ? 'full' : 'standard');
  assert(!item.variant.includes('-reduced'));
  if (policy === 'full') assert(!item.variant.includes('no-external-sensors'));
  const label = picker.firmwareProfileLabel(item);
  assert(label.startsWith(policy === 'full' ? 'Full supported sensors + LoRa OTA' : 'Reduced sensors + LoRa OTA'));
  if (item.target.includes('w25q16')) assert(label.includes('W25Q16'));
  const choices = picker.firmwareProfileChoices(sensorCatalog.profiles, {
    hardware: item.hardware, role: item.role, mode: item.mode, install: 'zip',
  });
  assert(choices[0].recommended);
  assert.strictEqual(choices[0].filters.feature, item.role === 'sensor' ? 'full' : 'standard');
  const choice = choices.find(entry => entry.value === picker.firmwareProfileValue(item));
  assert(choice, item.target);
  assert.strictEqual(choice.recommended, policy === (item.role === 'sensor' ? 'full' : 'reduced'));
  const selected = sensorCatalog.profiles.filter(profile => picker.profileMatchesFacets(profile,
    {...choice.filters, hardware: item.hardware, role: item.role, mode: item.mode}));
  assert.deepStrictEqual(selected.map(profile => profile.target), [item.target]);
  assert.deepStrictEqual(item.installKinds, ['zip', 'uf2']);
  const steps = picker.installSteps(item, 'zip');
  assert(steps.some(step => step.includes(policy === 'full' ? 'complete sensor drivers' : 'Omits selected optional')));
  if (policy === 'full') assert(!steps.some(step => step.includes('compact profile omits')));
}
for (const change of [{sensorProfileSource: 'bad'}, {sensorProfileSource: 'f'.repeat(40)},
                      {platform: 'ESP32_PLATFORM'}, {updateMethods: []}, {otaRole: 'none'}]) {
  const changedControls = structuredClone(sensorControls);
  Object.values(changedControls.profiles).forEach(info => Object.assign(info, change));
  assert(picker.buildCatalog(sensorReleases, changedControls).profiles.every(item => !item.sensorProfile));
}
assert(picker.buildCatalog(sensorReleases).profiles.every(item => !item.sensorProfile));
assert(picker.buildCatalog(sensorReleases, {...sensorControls, familyTag: 'v0.0.0'}).profiles
  .every(item => !item.sensorProfile));
for (const length of [7, 9, 40]) {
  const hash = sensorSource.slice(0, length);
  const tag = sensorFamily.replace(/-deadbeef$/, '-' + hash);
  const files = sensorAssets.map(file => asset(file.name.replace(/-deadbeef\.(zip|uf2)$/, '-' + hash + '.$1')));
  const metadata = {...sensorControls, familyTag: tag};
  const profiles = picker.buildCatalog([release(tag, '2026-10-02T00:00:00Z', files)], metadata).profiles;
  assert.strictEqual(profiles.length, 12, 'Git abbreviation length ' + length);
  assert(profiles.every(item => item.sensorProfile), 'Git abbreviation length ' + length);
  const wrong = hash.slice(0, -1) + (hash.endsWith('f') ? '1' : 'f');
  const badFiles = files.map(file => asset(file.name.replace('-' + hash + '.', '-' + wrong + '.')));
  const badProfiles = picker.buildCatalog([release(tag, '2026-10-02T00:00:00Z', badFiles)], metadata).profiles;
  assert.strictEqual(badProfiles.length, 12);
  assert(badProfiles.every(item => !item.sensorProfile), 'Mismatched source of length ' + length);
}
const mixedSourceFiles = sensorAssets.map(file => asset(file.name.endsWith('.uf2')
  ? file.name.replace('-deadbeef.uf2', '-deadbeef1.uf2') : file.name));
assert(picker.buildCatalog([release(sensorFamily, '2026-10-02T00:00:00Z', mixedSourceFiles)], sensorControls)
  .profiles.every(item => !item.sensorProfile), 'Every file must bind to the exact source');
console.log('nRF52 full and reduced sensor OTA profile pairs and qualification gating passed');

// A combined profile can be replaced in one click even when its former
// OTA/feature/variant facets have narrowed the catalog to a different image.
const replacementChoices = picker.firmwareProfileChoices(catalog.profiles, {
  hardware: 'Station_G2', role: 'repeater',
  ota: 'none', feature: 'standard', variant: 'default',
});
assert(replacementChoices.some(item => item.value === compactChoice.value));
assert.deepStrictEqual(picker.firmwareProfileFilters(''), {ota: '', feature: '', variant: ''});
assert.strictEqual(picker.firmwareProfileValue({}), '');
for (const invalid of ['invalid', '{}', '["none"]', '["none",false,"default"]']) {
  assert.strictEqual(picker.firmwareProfileFilters(invalid), null);
}

// Legacy partial links keep a visible selection without guessing a sensor
// recipe, Full layout or OTA capability that the link did not request.
for (const partial of [{ota: 'lora-receiver'}, {feature: 'standard'}, {variant: 'no-external-sensors'}]) {
  const context = Object.assign({hardware: 'Station_G2', role: 'repeater'}, partial);
  const value = picker.firmwareProfileValue(context);
  const selected = picker.firmwareProfileChoices(catalog.profiles, context).find(item => item.value === value);
  assert(selected);
  assert(selected.label.includes('other profile choices open'));
  for (const field of picker.PROFILE_FIELDS) assert.strictEqual(selected.filters[field], partial[field] || '');
}
assert(!picker.firmwareProfileChoices(catalog.profiles, {
  hardware: 'Station_G2', role: 'repeater', variant: 'missing',
}).some(item => item.filters.variant === 'missing'));
console.log('combined firmware profile choices and legacy links passed');

// Mobile progress counts builds, not the installation files for each build.
const feedbackFilters = {hardware: 'Heltec_v3', role: 'companion'};
const v3Feedback = controlled.profiles.find(p => p.target === 'Heltec_v3_companion_radio_full');
const feedbackCatalog = [Object.assign({}, v3Feedback, {
  installKinds: ['merged-bin', 'bin'],
})];
const feedbackSnapshot = JSON.stringify(feedbackCatalog);
assert.deepStrictEqual(picker.selectionProgress(feedbackCatalog, feedbackFilters), {
  count: 1, state: 'single', title: '1 firmware build left',
  note: 'Choose an install operation.',
});
for (const install of ['merged-bin', 'bin']) {
  const progress = picker.selectionProgress(feedbackCatalog, {...feedbackFilters, install});
  assert.strictEqual(progress.count, 1);
  assert(progress.note.includes('Confirm your board and install choice'));
}
assert.strictEqual(picker.selectionProgress(controlled.profiles, {}).state, 'multiple');
assert.strictEqual(picker.selectionProgress(controlled.profiles, {}).count, controlled.profiles.length);
assert.strictEqual(picker.selectionProgress(feedbackCatalog, {hardware: 'Missing'}).state, 'empty');
assert.strictEqual(picker.selectionProgress([], {}).count, 0);
assert.strictEqual(picker.selectionProgress([], {}).title, 'No matching firmware builds');
assert.strictEqual(picker.selectionProgress(feedbackCatalog).count, 1);

function feedbackOptions(values) {
  return [{value: ''}].concat(values.map(value => ({value})));
}
assert(picker.choicesUseSameFirmware(feedbackCatalog, feedbackFilters, 'logging',
  feedbackOptions(v3Feedback.loggingModes)));
assert(picker.choicesUseSameFirmware(feedbackCatalog, {...feedbackFilters, logging: 'usb'}, 'logging',
  feedbackOptions(v3Feedback.loggingModes)));
assert(picker.choicesUseSameFirmware(feedbackCatalog, feedbackFilters, 'mode',
  feedbackOptions(picker.profileFieldValues(v3Feedback, 'mode'))));
assert(picker.choicesUseSameFirmware(feedbackCatalog, feedbackFilters, 'firmwareProfile',
  picker.firmwareProfileChoices(feedbackCatalog, feedbackFilters)));
// A sole available option can be marked without disabling it or selecting it.
assert(picker.choicesUseSameFirmware(feedbackCatalog, feedbackFilters, 'role',
  feedbackOptions(['companion'])));
assert(!picker.choicesUseSameFirmware(feedbackCatalog, feedbackFilters, 'install',
  feedbackOptions(['merged-bin', 'bin'])));

// One currently selected build is not enough: alternatives may change builds.
const feedbackAlternatives = [
  {...feedbackCatalog[0], loggingModes: ['none', 'usb'], mode: 'usb', connectionModes: ['usb']},
  {...feedbackCatalog[0], target: 'second-build', loggingModes: ['wifi'],
    mode: 'wifi', connectionModes: ['wifi'], feature: 'standard', ota: 'none'},
];
const selectedFeedback = {...feedbackFilters, logging: 'usb'};
assert.strictEqual(picker.selectionProgress(feedbackAlternatives, selectedFeedback).count, 1);
assert(!picker.choicesUseSameFirmware(feedbackAlternatives, selectedFeedback, 'logging',
  feedbackOptions(['none', 'usb', 'wifi'])));
assert(!picker.choicesUseSameFirmware(feedbackAlternatives, {...feedbackFilters, mode: 'usb'}, 'mode',
  feedbackOptions(['usb', 'wifi'])));
const selectedProfileFeedback = {...feedbackFilters, feature: 'full', ota: 'lora-source', variant: 'default'};
assert(!picker.choicesUseSameFirmware(feedbackAlternatives, selectedProfileFeedback, 'firmwareProfile',
  picker.firmwareProfileChoices(feedbackAlternatives, selectedProfileFeedback)));
// Multiple builds can all share a runtime choice; report that accurately too.
assert(picker.choicesUseSameFirmware(feedbackAlternatives.map(p => ({...p, loggingModes: ['none', 'usb']})),
  feedbackFilters, 'logging', feedbackOptions(['none', 'usb'])));
for (const partial of [{feature: 'full'}, {ota: 'lora-source'}]) {
  const selection = {...feedbackFilters, ...partial};
  assert(picker.choicesUseSameFirmware(feedbackCatalog, selection, 'firmwareProfile',
    picker.firmwareProfileChoices(feedbackCatalog, selection)));
}
assert(!picker.choicesUseSameFirmware(feedbackCatalog, feedbackFilters, 'firmwareProfile',
  [{value: 'invalid'}]));
assert(!picker.choicesUseSameFirmware(feedbackCatalog, feedbackFilters, 'role', [{value: ''}]));
assert(!picker.choicesUseSameFirmware([], {}, 'role', feedbackOptions(['companion'])));
assert.strictEqual(JSON.stringify(feedbackCatalog), feedbackSnapshot);
assert.deepStrictEqual(feedbackFilters, {hardware: 'Heltec_v3', role: 'companion'});
console.log('build counts, non-refining choices, install safety and partial-link feedback passed');

// Exact board and role are deliberate intent. Runtime settings and a sole
// available install format must not keep an already identified download locked.
const simpleFilters = {...feedbackFilters, hardwareFamily: 'Heltec_v3'};
const simpleRequirements = picker.selectionRequirements(feedbackCatalog, simpleFilters);
assert.deepStrictEqual(simpleRequirements.hiddenFields, ['logging', 'firmwareProfile', 'mode']);
assert.deepStrictEqual(simpleRequirements.missingFields, ['install']);
for (const install of ['bin', 'merged-bin']) {
  const requirements = picker.selectionRequirements(feedbackCatalog, {...simpleFilters, install});
  assert.deepStrictEqual(requirements.missingFields, []);
  assert.strictEqual(requirements.installKind, install);
}
const soleInstallCatalog = [{...feedbackCatalog[0], installKinds: ['bin']}];
const soleInstall = picker.selectionRequirements(soleInstallCatalog, simpleFilters);
assert.deepStrictEqual(soleInstall.hiddenFields, ['logging', 'firmwareProfile', 'mode', 'install']);
assert.deepStrictEqual(soleInstall.missingFields, []);
assert.strictEqual(soleInstall.installKind, 'bin');
assert.deepStrictEqual(picker.resolveProfileAssets(soleInstallCatalog, soleInstall.installKind)
  .map(entry => entry.asset.name), [picker.canonicalAsset(soleInstallCatalog[0].files, 'bin').name]);
const soleUf2 = picker.selectionRequirements([{...nrf, installKinds: ['uf2']}], {
  hardwareFamily: nrf.hardwareFamily, hardware: nrf.hardware, role: nrf.role,
});
assert.strictEqual(soleUf2.installKind, 'uf2');
assert(soleUf2.hiddenFields.includes('install'));
assert(picker.installSteps(nrf, soleUf2.installKind).some(step => step.includes('UF2')));
for (const filters of [{}, {hardware: 'Heltec_v3'}, {role: 'companion'}]) {
  const requirements = picker.selectionRequirements(soleInstallCatalog, filters);
  assert.deepStrictEqual(requirements.hiddenFields, []);
  if (!filters.hardware) assert(requirements.missingFields.includes('hardware'));
  if (!filters.role) assert(requirements.missingFields.includes('role'));
}
assert(picker.selectionRequirements([], simpleFilters).missingFields.includes('install'));

// Unsupported choices in an old/manual URL must remain visible to clear.
// Inferring the sole BIN for an explicitly requested ZIP would conceal the
// invalid constraint while actual matching still returned no files.
const usbOnlyCatalog = [{...soleInstallCatalog[0],
  loggingModes: ['none', 'usb'], connectionModes: ['usb']}];
for (const [field, value] of [['install', 'zip'], ['logging', 'wifi'], ['mode', 'wifi'],
                             ['feature', 'missing'], ['ota', 'missing'], ['variant', 'missing']]) {
  const selection = {...simpleFilters, [field]: value};
  const before = JSON.stringify(selection);
  const requirements = picker.selectionRequirements(usbOnlyCatalog, selection);
  const control = picker.PROFILE_FIELDS.includes(field) ? 'firmwareProfile' : field;
  assert(!requirements.hiddenFields.includes(control), control + ' must stay clearable');
  assert.strictEqual(JSON.stringify(selection), before);
  assert.strictEqual(new URL(picker.selectionUrl('https://example.test/picker/', selection, false))
    .searchParams.get(field), value);
  if (field === 'install') assert.strictEqual(requirements.installKind, 'zip');
}

// A selected setting that currently narrows to one image must remain visible
// if another choice would select a different image.
const distinctRequirements = picker.selectionRequirements(feedbackAlternatives, {
  ...simpleFilters, logging: 'usb', mode: 'usb',
  feature: 'full', ota: 'lora-source', variant: 'default',
});
for (const field of ['logging', 'mode', 'firmwareProfile']) {
  assert(!distinctRequirements.hiddenFields.includes(field),
    field + ' must remain clearable even when other selected facets narrow to one image');
}
// Test each facet independently of other already narrowing choices.
assert(!picker.selectionRequirements(feedbackAlternatives, {...simpleFilters, logging: 'usb'})
  .hiddenFields.includes('logging'));
assert(!picker.selectionRequirements(feedbackAlternatives, {...simpleFilters, mode: 'usb'})
  .hiddenFields.includes('mode'));
assert(!picker.selectionRequirements(feedbackAlternatives, {...simpleFilters,
  feature: 'full', ota: 'lora-source', variant: 'default'})
  .hiddenFields.includes('firmwareProfile'));
assert.strictEqual(distinctRequirements.installKind, '');
const tloraRequirements = picker.selectionRequirements(tloraCatalog.profiles, {
  hardwareFamily: tloraNormalProfile.hardwareFamily,
  hardware: tloraNormalProfile.hardware, role: 'repeater',
});
assert(!tloraRequirements.hiddenFields.includes('logging'));
assert(!tloraRequirements.hiddenFields.includes('mode'));
// Both capacity-safe images share the Full/OTA tuple. Logging and transport
// still distinguish their different files; the identical tuple adds no choice.
assert(tloraRequirements.hiddenFields.includes('firmwareProfile'));
assert(tloraRequirements.missingFields.includes('logging'));
assert(tloraRequirements.missingFields.includes('mode'));
const selectedTlora = picker.selectionRequirements(tloraCatalog.profiles, {
  hardwareFamily: tloraNormalProfile.hardwareFamily,
  hardware: tloraNormalProfile.hardware, role: 'repeater',
  logging: 'wifi', mode: 'espnow', feature: 'full', ota: tloraObserverProfile.ota,
  variant: tloraObserverProfile.variant,
});
assert(!selectedTlora.hiddenFields.includes('logging'));
assert(!selectedTlora.hiddenFields.includes('mode'));
for (const item of sensorCatalog.profiles) {
  const requirements = picker.selectionRequirements(sensorCatalog.profiles, {
    hardwareFamily: item.hardwareFamily, hardware: item.hardware, role: item.role,
  });
  assert(!requirements.hiddenFields.includes('firmwareProfile'), item.target);
  assert(!requirements.hiddenFields.includes('install'), 'ZIP and UF2 stay distinct');
  const selected = picker.selectionRequirements(sensorCatalog.profiles, {
    hardwareFamily: item.hardwareFamily, hardware: item.hardware, role: item.role,
    logging: item.loggingModes[0], mode: item.mode, install: 'zip',
    ota: item.ota, feature: item.feature, variant: item.variant,
  });
  assert(!selected.hiddenFields.includes('firmwareProfile'),
    'Selected sensor profile must remain clearable: ' + item.target);
}
for (const partial of [{feature: 'full'}, {ota: 'lora-source'}]) {
  const selection = {...simpleFilters, ...partial};
  const before = JSON.stringify(selection);
  const requirements = picker.selectionRequirements(soleInstallCatalog, selection);
  assert.deepStrictEqual(requirements.missingFields, []);
  assert.strictEqual(JSON.stringify(selection), before);
  const link = picker.selectionUrl('https://example.test/picker/', selection, false);
  assert(!new URL(link).searchParams.has('install'));
  for (const field of picker.PROFILE_FIELDS) {
    if (!partial[field]) assert(!new URL(link).searchParams.has(field));
  }
}
assert.strictEqual(JSON.stringify(feedbackCatalog), feedbackSnapshot);
assert.deepStrictEqual(simpleFilters, {...feedbackFilters, hardwareFamily: 'Heltec_v3'});
console.log('same-image selectors skip redundant steps while distinct profiles and install routes stay explicit');

// Board-specific help belongs to exact qualified results, never to a broad
// family filter or an unrelated role which happens to share the board name.
const boardText = profile => picker.boardNotes(profile).join('\n');
const boardProfile = target => currentCatalog.profiles.find(profile => profile.target === target);
assert.deepStrictEqual(picker.boardNotes(null), []);
assert.deepStrictEqual(picker.boardNotes({}), []);
for (const board of ['RAK_3401', 'RAK_4631']) {
  for (const policy of ['full', 'reduced']) {
    const profile = boardProfile(board + '_repeater_unified_lora_ota-' + policy);
    assert(profile);
    const before = JSON.stringify(profile);
    const notes = boardText(profile);
    assert(notes.includes('storage automatically'));
    assert(notes.includes('sensor drivers, not a storage module'));
    assert(notes.includes('Internal flash accepts in-place deltas only'));
    assert(notes.includes('matching OTAFIX bootloader'));
    if (board === 'RAK_4631') {
      assert(notes.includes('UART2') && notes.includes('UART1') && notes.includes('W25'));
      assert(notes.includes('Legacy GPS-free Serial1') && notes.includes('Ethernet'));
    } else {
      assert(!notes.includes('UART') && !notes.includes('Ethernet'));
    }
    assert.strictEqual(JSON.stringify(profile), before, 'boardNotes must not mutate release metadata');
    for (const change of [
      {controls: undefined}, {ota: 'none'}, {sensorProfile: undefined},
      {hardware: 'RAK_4631_ethernet'}, {role: 'companion'},
      {controls: {...profile.controls, platform: 'ESP32_PLATFORM'}},
      {controls: {...profile.controls, updateRequirements: undefined}},
      {controls: {...profile.controls, updateRequirements: {lora: {storage: 'external_only'}}}},
    ]) {
      assert.deepStrictEqual(picker.boardNotes({...profile, ...change}), [],
        'Unqualified adaptive-storage metadata must not create a storage promise');
    }
  }
}
const boardRak = boardProfile('RAK_4631_repeater_unified_lora_ota-full');
assert(!boardText({...boardRak, controls: {...boardRak.controls, rs232: false}}).includes('UART2'));
assert(!boardText({...boardRak, controls: {...boardRak.controls, gps: false}}).includes('UART2'));
const boardLegacy = rakPartialCatalog.profiles.find(profile => profile.target === rakBridgeBase + '-reduced');
assert(boardText(boardLegacy).includes('legacy GPS-free Serial1'));
assert(!boardText(boardLegacy).includes('storage automatically'));
assert.deepStrictEqual(picker.boardNotes({...boardLegacy,
  controls: {...boardLegacy.controls, gps: true}}), []);
const boardEthernet = boardProfile('RAK_4631_repeater_ethernet-full');
assert(boardText(boardEthernet).includes('separate RAK4631 Ethernet hardware image'));
assert(!boardText(boardEthernet).includes('storage automatically'));
assert(!boardText(boardEthernet).includes('Use UART2'));
for (const [profile, selected] of [[tloraNormalProfile, 'UART/RS-232 choice'],
                                [tloraObserverProfile, 'MQTT observer choice']]) {
  assert(boardText(profile).includes('two RAM-safe Full images'));
  assert(boardText(profile).includes(selected));
  for (const change of [{controls: undefined}, {feature: 'standard'},
    {controls: {...profile.controls, espnowBridge: false}},
    {controls: {...profile.controls, rs232: true, mqtt: true}},
    {target: profile.target.replace('V2_1_1_6', 'V2_0'), hardware: 'LilyGo_TLora_V2_0'}]) {
    assert.deepStrictEqual(picker.boardNotes({...profile, ...change}), []);
  }
}
assert(boardText(boardProfile('LilyGo_TLora_V2_1_1_6_repeater-full-logging'))
  .includes('UART/RS-232 choice'), 'Current UART-only logging recipe must retain the RAM warning');
for (const profile of tripleCatalog.profiles) {
  assert(boardText(profile).includes('independent RS-232 and ESP-NOW'));
  assert.deepStrictEqual(picker.boardNotes({...profile,
    controls: {...profile.controls, rs232: false}}), []);
}
for (const profile of currentCatalog.profiles.filter(profile =>
  /^heltec_v4(?:_[a-z0-9]+)*_companion_radio_full/i.test(profile.target))) {
  assert(boardText(profile).includes('Full Companion is LoRa-primary'), profile.target);
  assert(!boardText(profile).includes('can bridge to ESP-NOW'));
  assert.deepStrictEqual(picker.boardNotes({...profile, controls: undefined}), []);
  assert.deepStrictEqual(picker.boardNotes({...profile,
    controls: {...profile.controls, primaryEspnow: true}}), []);
}
const boardV4Gateway = boardProfile('heltec_v4_repeater-full-usb-wifi');
assert(boardText(boardV4Gateway).includes('can bridge to ESP-NOW'));
assert.deepStrictEqual(picker.boardNotes({...boardV4Gateway,
  controls: {...boardV4Gateway.controls, espnowBridge: false}}), []);
assert.deepStrictEqual(picker.boardNotes({...boardV4Gateway, role: 'companion'}), []);
assert(boardText(wio).includes('flash-capacity exception'));
assert(boardText(picker.parseTargetProfile('wio-e5_repeater')).includes('separate ordinary repeater'));
for (const target of ['wio-e5_companion_radio_usb', 'wio-e5-mini_companion_radio_usb',
  'wio-e5-mini_repeater', 'wio-e5-dev_repeater', 'RAK_4631_companion_radio_full',
  'RAK_3401_sensor', 't1000e_companion_radio_full', 'heltec_v4_companion_radio_usb']) {
  assert.deepStrictEqual(picker.boardNotes(picker.parseTargetProfile(target)), [], target);
}
assert.deepStrictEqual(picker.boardNotes({...wio, controls: {platform: 'ESP32_PLATFORM'}}), []);
console.log('exact-board notes qualify adaptive storage, UART wiring, RAM splits and gateway roles');

// Logging choices remain available beneath the download. Linked choices
// preselect their exact commands; an unselected logging mode shows off steps.
for (const logging of ['none', 'usb', 'wifi', 'both']) {
  const sections = picker.runtimePanelDirections(observer, {logging}, ['logging', 'mode']);
  const section = sections.find(item => item.title === 'Logging / MQTT output');
  assert.deepStrictEqual(section.actions.map(action => action.selection.logging),
    ['none', 'usb', 'wifi', 'both']);
  assert.strictEqual(section.actions[section.selectedIndex].selection.logging, logging);
  assert.deepStrictEqual(section.actions[section.selectedIndex].commands,
    picker.runtimeDirections(observer, {logging})[0].actions[0].commands);
}
const defaultLogging = picker.runtimePanelDirections(observer, {}, ['logging'])[0];
assert.strictEqual(defaultLogging.actions[defaultLogging.selectedIndex].selection.logging, 'none');
const nrfLogging = picker.runtimePanelDirections(nrf, {logging: 'usb'}, ['logging'])[0];
assert.deepStrictEqual(nrfLogging.actions[nrfLogging.selectedIndex].commands, ['set usb.logging on reboot']);
assert.strictEqual(picker.runtimePanelDirections(observer, {logging: 'usb'}, [])[0].actions.length, 1);
for (const mode of ['', 'standard', 'rs232', 'espnow']) {
  const profile = tripleCatalog.profiles[0];
  const sections = picker.runtimePanelDirections(profile, {mode}, ['mode']);
  const uart = sections.find(section => /^RS232 bridge/.test(section.title));
  const wireless = sections.find(section => section.title === 'ESP-NOW bridge');
  assert.strictEqual(uart.actions[uart.selectedIndex].label, mode === 'rs232' ? 'On' : 'Off');
  assert.strictEqual(wireless.actions[wireless.selectedIndex].label, mode === 'espnow' ? 'On' : 'Off');
}

// Exercise the actual command renderer, including the preselected radio and
// later logging change, without sending anything to a device or the network.
class RuntimeElement {
  constructor(tag, text = '') {
    this.tagName = tag.toUpperCase();
    this.children = [];
    this.dataset = {};
    this.listeners = {};
    this.ownText = text;
  }
  appendChild(child) { this.children.push(child); return child; }
  replaceChildren(...children) { this.children = children; this.ownText = ''; }
  addEventListener(name, handler) { this.listeners[name] = handler; }
  get textContent() { return this.ownText + this.children.map(child => child.textContent).join(''); }
  set textContent(text) { this.ownText = text; this.children = []; }
}
function descendants(element, predicate) {
  return element.children.flatMap(child =>
    (predicate(child) ? [child] : []).concat(descendants(child, predicate)));
}
const previousDocument = global.document;
global.document = {
  createElement: tag => new RuntimeElement(tag),
  createTextNode: text => new RuntimeElement('#text', text),
};
try {
  const boardContainer = new RuntimeElement('section');
  picker.renderProfileCard(boardContainer, boardRak, boardRak.files[0], 'uf2', {}, {});
  const boardCard = boardContainer.children[0];
  const boardDetails = boardCard.children.find(node => node.className === 'firmware-picker-board-notes');
  assert(boardDetails && boardDetails.tagName === 'DETAILS');
  assert.strictEqual(!!boardDetails.open, false, 'Board notes start collapsed');
  assert.strictEqual(boardDetails.children[0].tagName, 'SUMMARY');
  assert.strictEqual(boardDetails.children[0].textContent, 'Board notes');
  assert(boardCard.children.indexOf(boardDetails) > boardCard.children.findIndex(node =>
    node.className === 'firmware-picker-actions'), 'Exact download actions stay ahead of board notes');
  assert(boardCard.children.indexOf(boardDetails) < boardCard.children.findIndex(node =>
    node.className === 'firmware-picker-steps'), 'Board notes precede installation steps');
  assert.strictEqual(boardDetails.children.filter(node => node.tagName === 'P').length,
    picker.boardNotes(boardRak).length);
  const noNotesContainer = new RuntimeElement('section');
  picker.renderProfileCard(noNotesContainer, companionEsp32, companionEsp32.files[0], 'bin', {}, {});
  assert(!noNotesContainer.children[0].children.some(node =>
    node.className === 'firmware-picker-board-notes'), 'Unaffected boards must not get an empty notes panel');
  const migrationContainer = new RuntimeElement('section');
  picker.renderProfileCard(migrationContainer, expandedWithMigration, expandedWithMigration.files[0], 'bin', {}, {});
  const migrationAnchors = descendants(migrationContainer, node => node.tagName === 'A');
  assert(migrationContainer.textContent.includes('Same expansion firmware in Wi-Fi and LoRa formats.'));
  for (const link of directLinks('ebyte-eora-s3-repeater')) {
    assert(migrationAnchors.some(node => node.href === link.url && node.textContent === link.label));
  }
  assert(!migrationAnchors.some(node => /migration\.zip/.test(node.href || '')),
    'Migration downloads must never point to ZIP archives');
  const missingContainer = new RuntimeElement('section');
  const missingProfile = migrationCatalog(withoutDirectAssets).profiles.find(profile => profile.target === directTarget);
  picker.renderProfileCard(missingContainer, missingProfile, missingProfile.files[0], 'bin', {}, {});
  assert(missingContainer.textContent.includes('Standalone expansion images are unavailable for this board and release.'));
  assert(!descendants(missingContainer, node => node.tagName === 'A').some(node => /migration\.zip/.test(node.href || '')));
  const card = new RuntimeElement('article');
  const changes = [];
  picker.renderRuntimeDirections(card, observer, {logging: 'wifi'}, {
    runtimeFields: ['logging'], onSelectionChange: selection => changes.push(selection),
  });
  const loggingDetails = descendants(card, node => node.tagName === 'DETAILS')
    .find(node => node.children[0].textContent === 'Logging / MQTT output');
  const inputs = descendants(loggingDetails, node => node.tagName === 'INPUT');
  assert.strictEqual(inputs.length, 4);
  assert.deepStrictEqual(inputs.map(input => !!input.checked), [false, false, true, false]);
  assert.strictEqual(descendants(loggingDetails, node => node.tagName === 'CODE')[0].textContent,
    'set logging.output wifi\nget logging.output');
  const choices = descendants(loggingDetails, node => node.className === 'firmware-picker-radio-options')[0];
  choices.listeners.change({target: inputs[1]});
  assert.deepStrictEqual(changes, [{logging: 'usb'}]);
  assert.strictEqual(descendants(loggingDetails, node => node.tagName === 'CODE')[0].textContent,
    'set powersaving off\nset logging.output usb\nget logging.output');
  const url = picker.selectionUrl('https://example.test/picker/', {...simpleFilters, ...changes[0]}, false);
  assert.strictEqual(new URL(url).searchParams.get('logging'), 'usb');
  const resolveLogging = logging => picker.resolveProfileAssets([observer].filter(profile =>
    picker.profileMatchesFacets(profile, {logging})), 'bin').map(entry => entry.asset.name);
  assert.deepStrictEqual(resolveLogging(changes[0].logging), resolveLogging('wifi'));
  assert.strictEqual(resolveLogging(changes[0].logging).length, 1);

  // When logging still distinguishes images, candidate command controls are
  // directions only. Their preview cannot silently change filters or URLs.
  const refiningCard = new RuntimeElement('article');
  const refiningChanges = [];
  picker.renderRuntimeDirections(refiningCard, observer, {}, {
    runtimeFields: [], onSelectionChange: selection => refiningChanges.push(selection),
  });
  const refiningDetails = descendants(refiningCard, node => node.tagName === 'DETAILS')
    .find(node => node.children[0].textContent === 'Restore the selected logging mode');
  const refiningInputs = descendants(refiningDetails, node => node.tagName === 'INPUT');
  const refiningChoices = descendants(refiningDetails,
    node => node.className === 'firmware-picker-radio-options')[0];
  refiningChoices.listeners.change({target: refiningInputs[2]});
  assert.strictEqual(descendants(refiningDetails, node => node.tagName === 'CODE')[0].textContent,
    'set logging.output wifi\nget logging.output');
  assert.deepStrictEqual(refiningChanges, []);
} finally {
  if (previousDocument === undefined) delete global.document;
  else global.document = previousDocument;
}
console.log('result logging and bridge controls preserve linked modes and show deliberate default commands');
