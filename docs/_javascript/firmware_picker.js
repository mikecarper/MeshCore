(function (global) {
  "use strict";

  const RELEASE_PAGE_PREFIXES = Object.freeze([
    "",
    "repeater-room-",
    "utility-",
    "logging-",
    "lora-ota-",
    "full-profiles-",
  ]);

  const FILTER_FIELDS = Object.freeze([
    "chipFamily",
    "hardwareFamily",
    "hardware",
    "role",
    "logging",
    "ota",
    "mode",
    "feature",
    "variant",
  ]);

  const FACET_FIELDS = Object.freeze(FILTER_FIELDS.concat(["install"]));
  // Versioned picker selections stay self-contained as release catalogs change.
  const SHORT_SELECTION_FIELDS = Object.freeze({
    c: "chipFamily", g: "hardwareFamily", h: "hardware", r: "role",
    l: "logging", o: "ota", m: "mode", f: "feature", v: "variant", i: "install",
  });
  const PROFILE_FIELDS = Object.freeze(["ota", "feature", "variant"]);
  const CHOICE_FIELDS = Object.freeze([
    "chipFamily", "hardwareFamily", "hardware", "role", "logging",
    "firmwareProfile", "mode", "install",
  ]);

  const CHIP_FAMILY_LABELS = Object.freeze({
    esp32: "ESP32",
    nrf52: "nRF52",
    rp2040: "RP2040",
    stm32: "STM32",
    unknown: "Other / unspecified",
  });

  const ROLE_LABELS = Object.freeze({
    companion: "Companion",
    repeater: "Repeater",
    room: "Room Server",
    sensor: "Sensor / telemetry",
    "partition-expander": "Partition Expander",
    terminal: "Terminal Chat",
    kiss: "KISS modem",
    other: "Other",
  });

  const LOGGING_LABELS = Object.freeze({
    none: "None / normal operation",
    usb: "USB logging / USB-connected MQTT",
    wifi: "Wi-Fi MQTT",
    both: "USB logging + Wi-Fi MQTT",
    runtime: "Runtime selectable: off / USB / Wi-Fi / both",
    "usb-runtime": "Runtime selectable: off / USB",
  });

  const OTA_LABELS = Object.freeze({
    none: "No LoRa OTA",
    "lora-receiver": "Receives LoRa OTA",
    "lora-source": "LoRa OTA source only (Full Companion)",
  });

  const MODE_LABELS = Object.freeze({
    standard: "Standard / no separate bridge",
    full: "Full Companion transports",
    combined: "USB + Bluetooth LE + Wi-Fi",
    ble: "Bluetooth LE",
    usb: "USB",
    "usb-ble": "USB + Bluetooth LE",
    wifi: "Wi-Fi",
    serial: "Serial / UART",
    ethernet: "Ethernet",
    espnow: "ESP-NOW bridge",
    rs232: "RS-232 bridge",
  });

  const FEATURE_LABELS = Object.freeze({
    standard: "Standard profile",
    full: "FULL / complete profile",
  });

  const INSTALL_LABELS = Object.freeze({
    "merged-bin": "Full install / layout migration (merged .bin)",
    bin: "Update existing install (.bin)",
    zip: "nRF52 update / Serial DFU (.zip)",
    uf2: "UF2 install / update (.uf2)",
    hex: "Erase / recovery flash (.hex)",
  });

  const INSTALL_ORDER = Object.freeze([
    "bin",
    "merged-bin",
    "zip",
    "uf2",
    "hex",
  ]);

  const CANDIDATE_RESULT_LIMIT = 5;
  const BOOTLOADER_REPO = "mikecarper/Adafruit_nRF52_Bootloader_OTAFIX";
  const BOOTLOADER_RELEASE_URL = "https://github.com/" + BOOTLOADER_REPO + "/releases/latest";

  function buildBootloaderCatalog(manifest, release) {
    if (!manifest || manifest.schemaVersion !== 1 || manifest.repository !== BOOTLOADER_REPO ||
        !Array.isArray(manifest.profiles)) throw new Error("Unsupported bootloader catalog");
    const tag = release ? release.tag_name : manifest.tag;
    if (!/^(?:v?[0-9]+\.[0-9]+\.[0-9]+-)?OTAFIX[0-9]+\.[0-9]+\.[0-9]+$/.test(tag) ||
        (release && (release.draft || release.prerelease))) {
      throw new Error("Expected a stable OTAFIX bootloader release");
    }
    const releaseUrl = "https://github.com/" + BOOTLOADER_REPO + "/releases/tag/" + tag;
    if ((release ? release.html_url : manifest.releaseUrl) !== releaseUrl) {
      throw new Error("Unexpected bootloader release URL");
    }
    const aliases = new Set();
    const ids = new Set();
    const kinds = ["uf2", "zip", "hex"];
    const bootloaderOnly = tag.endsWith("OTAFIX2.4.25") || tag.endsWith("OTAFIX2.4.26") || (release ?
      (release.assets || []).some(asset => /-bl\.zip$/.test(asset.name)) :
      manifest.profiles.some(profile => profile.files && profile.files.bootloaderZip));
    if (bootloaderOnly) kinds.push("bootloaderZip");
    const profiles = manifest.profiles.map(function (profile) {
      if (!/^[a-z0-9_]+$/.test(profile.id) || ids.has(profile.id) ||
          !Array.isArray(profile.meshcoreHardware)) throw new Error("Invalid bootloader profile");
      ids.add(profile.id);
      profile.meshcoreHardware.forEach(function (hardware) {
        if (!hardware || aliases.has(hardware)) throw new Error("Ambiguous bootloader hardware mapping");
        aliases.add(hardware);
      });
      const files = {};
      const prefix = profile.id + "_bootloader-" + tag;
      kinds.forEach(function (kind) {
        function matchesName(name) {
          if (typeof name !== "string") return false;
          if (kind === "uf2") return name === "update-" + prefix + "_mbr.uf2";
          if (kind === "bootloaderZip") return name === prefix + "-bl.zip";
          return name.startsWith(prefix + "_s140_") &&
            new RegExp("^[0-9]+\\.[0-9]+\\.[0-9]+\\." + kind + "$")
              .test(name.slice((prefix + "_s140_").length));
        }
        let file = profile.files && profile.files[kind];
        if (release) {
          const matches = (release.assets || []).filter(asset => matchesName(asset.name));
          if (matches.length !== 1) return;
          const asset = matches[0];
          file = { name: asset.name, url: asset.browser_download_url, size: asset.size,
            sha256: (asset.digest || "").replace(/^sha256:/, "") };
        }
        if (!file || !matchesName(file.name) || !Number.isSafeInteger(file.size) || file.size <= 0 ||
            !/^[0-9a-f]{64}$/.test(file.sha256) ||
            file.url !== "https://github.com/" + BOOTLOADER_REPO +
              "/releases/download/" + tag + "/" + file.name) return;
        files[kind] = file;
      });
      return Object.assign({}, profile, { files: files });
    }).filter(function (profile) { return Object.keys(profile.files).length === kinds.length; });
    const unavailableProfiles = (manifest.unavailableProfiles || []).map(function (profile) {
      if (!/^[a-z0-9_]+$/.test(profile.id) || ids.has(profile.id) ||
          !Array.isArray(profile.meshcoreHardware) || !profile.meshcoreHardware.length ||
          typeof profile.reason !== "string" || !profile.reason.trim()) {
        throw new Error("Invalid unavailable bootloader profile");
      }
      ids.add(profile.id);
      profile.meshcoreHardware.forEach(function (hardware) {
        if (!hardware || aliases.has(hardware)) throw new Error("Ambiguous bootloader hardware mapping");
        aliases.add(hardware);
      });
      return profile;
    });
    return { tag: tag, version: tag.split("OTAFIX")[1], releaseUrl: releaseUrl,
      profiles: profiles, unavailableProfiles: unavailableProfiles };
  }

  // Only the MCU, flash wiring and application layout are shared here.
  // Firmware/OTA hardware identities and PA drive limits stay distinct.
  const BOOTLOADER_HARDWARE = Object.freeze({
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
  });

  function bootloaderCoversHardware(profile, hardware) {
    if (hardware === "muzi_base") {
      return profile.id === "muzi_base" && profile.meshcoreHardware.includes("muzi_base_uno") &&
        profile.meshcoreHardware.includes("muzi_base_duo");
    }
    return profile.meshcoreHardware.includes(hardware);
  }

  function bootloaderForHardware(catalog, hardware, chipFamily) {
    if (!catalog || chipFamily !== "nrf52" || !hardware) return null;
    const bootHardware = BOOTLOADER_HARDWARE[hardware] || hardware;
    const matches = catalog.profiles.filter(function (profile) {
      return bootloaderCoversHardware(profile, bootHardware);
    });
    return matches.length === 1 ? matches[0] : null;
  }

  function unavailableBootloaderForHardware(catalog, hardware, chipFamily) {
    if (!catalog || chipFamily !== "nrf52" || !hardware) return null;
    return catalog.unavailableProfiles.find(function (profile) {
      return bootloaderCoversHardware(profile, hardware);
    }) || null;
  }

  const HARDWARE_ALIASES = Object.freeze({
    // Generated Full Companion artifact name. It uses the standard Heltec V4
    // board definition and auto-detects the V4.2 and V4.3 FEM hardware.
    "heltec_v4_2_v4_3": "heltec_v4",
    // These Station target prefixes select a firmware/radio profile on the
    // same physical hardware.
    "Station_G2_logging": "Station_G2",
    "Station_G3_ESP32_logging": "Station_G3_ESP32",
  });

  const HIDDEN_PROFILE_HARDWARE = Object.freeze([
    // These legacy Station environments select a runtime radio-gain default
    // or only change ADVERT_NAME. Their ordinary targets provide the same
    // behavior, while all legacy files stay available through exact search.
    "Station_G2_logging",
    "Station_G3_ESP32_logging",
  ]);

  const HIDDEN_PROFILE_TARGETS = Object.freeze([
    // SolarXiao repeaters already stage full-sensor LoRa OTA images in their
    // matched external QSPI flash. Older releases contain redundant lean
    // siblings; keep those files searchable without recommending them.
    "solarxiao_30S_repeater_lora_ota_no_external_sensors",
    "solarxiao_33S_repeater_lora_ota_no_external_sensors",
    // Exact aliases of the unsuffixed Heltec V4 USB/BLE recipes.
    "heltec_v4_companion_radio_usb_femon",
    "heltec_v4_companion_radio_ble_femon",
    "ikoka_handheld_nrf_e22_30dbm_096_rotated_companion_radio_full",
  ]);

  // Only this subset shipped in the 2.4.13 QSPI preview.
  const PREVIEW_QSPI_LOADERS = Object.freeze({
    "lilygo_t-echo_card": "LTECARD_DFU",
    "lilygo_t_impulse_plus": "LTIMP_DFU",
    "muzi_base": "MUZIB_DFU",
    "nano_g2_ultra": "NANOG2_DFU",
  });

  const QSPI_LOADER_NAMES = Object.freeze({
    ...PREVIEW_QSPI_LOADERS,
    "muzi_base_uno": "MUZIB_DFU",
    "muzi_base_duo": "MUZIB_DFU",
    "muzi_base_uno_superio": "MUZIB_DFU",
    "muzi_base_duo_superio": "MUZIB_DFU",
    "gat562_mesh_watch13": "GATW13_DFU",
    "meshtiny": "MT001_DFU",
  });
  const INTERNAL_LOADER_NAMES = Object.freeze({
    "wio_wm1110": "WM1110_OTA",
    "heltec_mesh_solar": "SOLARINT_DFU",
    "heltec_meshpocket_v2": "MESH_PKT_V2_OTA",
    "heltec_rc52": "RC52_DFU",
    "heltec_rc52_without_display": "RC52_DFU",
  });

  const QSPI_REPEATER_ALIAS_HARDWARE = Object.freeze([
    "lilygo_t-echo", "sensecap_solar", "thinknode_m1", "thinknode_m6", "wiotrackerl1",
  ]);

  const QSPI_ROOM_HARDWARE = Object.freeze([
    "xiao_nrf52", "ikoka_handheld_nrf_e22_30dbm",
    "ikoka_nano_nrf_22dbm", "ikoka_nano_nrf_30dbm", "ikoka_nano_nrf_33dbm",
    "ikoka_stick_nrf_22dbm", "ikoka_stick_nrf_30dbm", "ikoka_stick_nrf_33dbm",
    "solarxiao_30s", "solarxiao_33s", "solarxiao_400m33s", "lilygo_t-echo-lite",
    "xiao_nrf52_m33s", "xiao_nrf52_400m33s",
    "ikoka_handheld_nrf_e22_33dbm", "ikoka_handheld_nrf_e22_400m33s",
    "ikoka_nano_nrf_400m33s", "ikoka_stick_nrf_400m33s",
  ].concat(QSPI_REPEATER_ALIAS_HARDWARE));

  let pickerInstanceCount = 0;
  let runtimeGroupCount = 0;

  function isSafeGithubUrl(value) {
    try {
      const url = new URL(value);
      return url.protocol === "https:" &&
        (url.hostname === "github.com" ||
          url.hostname === "objects.githubusercontent.com");
    } catch (_) {
      return false;
    }
  }

  function escapeRegExp(value) {
    return String(value).replace(/[.*+?^$()|[\]\\{}]/g, "\\$&");
  }

  function releaseDate(release) {
    return release.published_at || release.created_at || "";
  }

  async function fetchAllReleases(endpoint, fetchPage) {
    // A firmware family may span several releases and be pushed past the
    // first page by unrelated previews. Never render a partial family.
    const releases = [];
    for (let page = 1; page <= 100; page++) {
      const response = await fetchPage(endpoint + "?per_page=100&page=" + page,
        { headers: { Accept: "application/vnd.github+json" } });
      if (!response.ok) throw new Error("GitHub returned HTTP " + response.status);
      const batch = await response.json();
      if (!Array.isArray(batch)) throw new Error("Invalid GitHub release response");
      releases.push(...batch);
      if (batch.length < 100) return releases;
    }
    throw new Error("GitHub release catalog exceeds the pagination limit");
  }

  // A compact, deploy-time snapshot avoids downloading every GitHub release
  // and its assets before the picker can render. Reject incomplete families;
  // the live release API remains the fallback if this snapshot is unavailable.
  function snapshotReleasesForFamily(snapshot, familyTag, source, repository, controls, inventory) {
    if (!snapshot || snapshot.schemaVersion !== 1 ||
        !Number.isFinite(Date.parse(snapshot.generatedAt)) ||
        !Array.isArray(snapshot.releases) || !snapshot.families ||
        typeof snapshot.families !== "object") return null;
    const family = snapshot.families[familyTag];
    if (!family || family.source !== source || !Array.isArray(family.releaseTags) ||
        !family.releaseTags.length || !family.releaseTags.includes(familyTag) ||
        new Set(family.releaseTags).size !== family.releaseTags.length ||
        !family.assetCounts || typeof family.assetCounts !== "object" ||
        Object.keys(family.assetCounts).length !== family.releaseTags.length) return null;
    const repo = repository || "mikecarper/MeshCore";
    if (!/^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(repo)) return null;
    const wanted = new Set(family.releaseTags), found = new Set();
    // The independent reviewed inventory prevents a truncated snapshot from
    // declaring its own missing release pages or assets to be complete.
    const baseline = inventory && inventory.schemaVersion === 1 && inventory.families &&
      inventory.families[familyTag];
    if (!baseline || baseline.source !== source || !Array.isArray(baseline.releaseTags) ||
        !baseline.releaseTags.length || !baseline.releaseTags.includes(familyTag) ||
        new Set(baseline.releaseTags).size !== baseline.releaseTags.length ||
        !baseline.assetCounts || typeof baseline.assetCounts !== "object" ||
        Object.keys(baseline.assetCounts).length !== baseline.releaseTags.length ||
        baseline.releaseTags.some(function (tag) {
          const minimum = baseline.assetCounts[tag];
          return !wanted.has(tag) || !Number.isSafeInteger(minimum) || minimum <= 0 ||
            !Number.isSafeInteger(family.assetCounts[tag]) || family.assetCounts[tag] < minimum;
        })) return null;
    // A newly qualified supplemental release must not be silently omitted
    // just because the main release and source commit have not changed.
    const supplements = controls && Array.isArray(controls.supplementalReleases)
      ? controls.supplementalReleases : [];
    if (supplements.some(function (entry) {
      return entry && t114PreviewControls(controls, entry.releaseTag) && !wanted.has(entry.releaseTag);
    })) return null;
    function exactUrl(value, expectedPath) {
      try {
        const url = new URL(value);
        return url.protocol === "https:" && url.hostname === "github.com" &&
          !url.port && !url.username && !url.password && !url.search && !url.hash &&
          decodeURIComponent(url.pathname) === expectedPath;
      } catch (_) { return false; }
    }
    for (const release of snapshot.releases) {
      if (!release || typeof release.tag_name !== "string") return null;
      if (!wanted.has(release.tag_name)) continue;
      const tag = release.tag_name;
      if (/[\/\\]/.test(tag) || found.has(tag) || release.draft ||
          !exactUrl(release.html_url, "/" + repo + "/releases/tag/" + tag) ||
          !Array.isArray(release.assets) ||
          !Number.isSafeInteger(family.assetCounts[tag]) ||
          family.assetCounts[tag] < 0 || family.assetCounts[tag] !== release.assets.length ||
          release.assets.some(function (asset) {
            return !asset || typeof asset.name !== "string" || !asset.name || /[\/\\]/.test(asset.name) ||
              !exactUrl(asset.browser_download_url, "/" + repo + "/releases/download/" + tag + "/" + asset.name) ||
              !Number.isSafeInteger(asset.size) || asset.size < 0;
          })) return null;
      if (new Set(release.assets.map(function (asset) { return asset.name; })).size !== release.assets.length) return null;
      found.add(tag);
    }
    return found.size === wanted.size ? snapshot.releases : null;
  }

  function isT114PreviewTag(tag) {
    return /^heltec-t114-v\d+(?:\.\d+){2,3}\.preview[1-9]\d*$/.test(tag || "");
  }

  function controlsForRelease(controlData, tag) {
    if (!controlData) return null;
    if ((controlData.releaseTag || controlData.familyTag) === tag) return controlData;
    return (Array.isArray(controlData.supplementalReleases) ? controlData.supplementalReleases : [])
      .find(function (entry) { return entry && entry.releaseTag === tag; }) || null;
  }

  function t114PreviewControls(controlData, tag) {
    const entry = controlsForRelease(controlData, tag);
    if (!isT114PreviewTag(tag) || !entry || !/^[0-9a-f]{40}$/.test(entry.source || "")) return null;
    const family = tag.slice("heltec-t114-".length);
    const hash = String(entry.familyTag || "").slice(family.length + 1);
    return entry.familyTag === family + "-" + hash && /^[0-9a-f]{8,40}$/.test(hash) &&
      entry.source.startsWith(hash) && entry.profiles ? entry : null;
  }

  function selectReleaseSet(releases, controlData, requestedFamilyTag) {
    const publicReleases = (Array.isArray(releases) ? releases : []).filter(
      function (release) {
        return release && !release.draft && typeof release.tag_name === "string";
      }
    );
    const mainReleases = publicReleases.filter(function (release) {
      return /^v\d/i.test(release.tag_name);
    }).sort(function (a, b) {
      return releaseDate(b).localeCompare(releaseDate(a));
    });
    const supplements = publicReleases.filter(function (release) {
      return Boolean(t114PreviewControls(controlData, release.tag_name));
    }).sort(function (a, b) { return releaseDate(b).localeCompare(releaseDate(a)); });
    const main = requestedFamilyTag
      ? mainReleases.find(function (release) { return release.tag_name === requestedFamilyTag; })
      : mainReleases[0] || supplements[0];
    if (!main) return null;

    const mainSupplement = t114PreviewControls(controlData, main.tag_name);
    const familyTag = mainSupplement ? mainSupplement.familyTag : main.tag_name;
    const acceptedTags = new Set(RELEASE_PAGE_PREFIXES.map(function (prefix) {
      return prefix + familyTag;
    }));
    const chunkGroups = ["companion"].concat(RELEASE_PAGE_PREFIXES.filter(Boolean).map(function (prefix) {
      return prefix.slice(0, -1);
    }));
    const chunkTag = new RegExp("^(?:" + chunkGroups.map(escapeRegExp).join("|") +
      ")-(?:[2-9]|[1-9][0-9]+)-" + escapeRegExp(familyTag) + "$");
    const familyReleases = publicReleases.filter(function (release) {
      return acceptedTags.has(release.tag_name) || chunkTag.test(release.tag_name) || supplements.includes(release);
    }).sort(function (a, b) {
      return releaseDate(b).localeCompare(releaseDate(a));
    });

    return {
      familyTag: familyTag,
      name: main.name || familyTag,
      url: isSafeGithubUrl(main.html_url) ? main.html_url : "",
      prerelease: Boolean(main.prerelease),
      releases: familyReleases,
      supplementalReleases: supplements.map(function (release) {
        const entry = t114PreviewControls(controlData, release.tag_name);
        return { releaseTag: release.tag_name, familyTag: entry.familyTag, source: entry.source };
      }),
    };
  }

  function flattenReleaseAssets(releaseSet) {
    const rows = [];
    if (!releaseSet) return rows;
    releaseSet.releases.forEach(function (release) {
      (Array.isArray(release.assets) ? release.assets : []).forEach(
        function (asset) {
          if (!asset || typeof asset.name !== "string") return;
          rows.push({
            name: asset.name,
            url: isSafeGithubUrl(asset.browser_download_url)
              ? asset.browser_download_url
              : "",
            size: Number(asset.size) || 0,
            releaseName: release.name || release.tag_name || "Release",
            releaseTag: release.tag_name || "",
            releaseUrl: isSafeGithubUrl(release.html_url)
              ? release.html_url
              : "",
            publishedAt: releaseDate(release),
            familyTag: ((releaseSet.supplementalReleases || []).find(function (entry) {
              return entry.releaseTag === release.tag_name;
            }) || {}).familyTag || releaseSet.familyTag,
            t114Preview: (releaseSet.supplementalReleases || []).some(function (entry) {
              return entry.releaseTag === release.tag_name;
            }),
          });
        }
      );
    });
    return rows;
  }

  function installKindForAsset(extension, merged) {
    if (extension === "bin") return merged ? "merged-bin" : "bin";
    if (extension === "zip") return "zip";
    if (extension === "uf2") return "uf2";
    if (extension === "hex") return "hex";
    return "";
  }

  function parseFirmwareAsset(row, familyTag) {
    if (!row || typeof row.name !== "string" || !familyTag) return null;
    const extensionMatch = row.name.match(/\.([^.]+)$/);
    if (!extensionMatch) return null;
    const extension = extensionMatch[1].toLowerCase();
    if (!["bin", "zip", "uf2", "hex"].includes(extension)) return null;

    let stem = row.name.slice(0, -extensionMatch[0].length);
    const merged = stem.endsWith("-merged");
    if (merged) stem = stem.slice(0, -"-merged".length);

    // Corrected assets can have a new source hash on the existing release
    // page. Keep the complete version/flavor boundary, allowing its commit
    // suffix to differ from the original tag's commit.
    const familyRoot = familyTag.replace(/-[0-9a-f]{7,40}$/i, "");
    const sourceSuffix = familyRoot === familyTag
      ? "(?:-[0-9a-f]{7,40})?" : "-[0-9a-f]{7,40}(?:-[0-9a-f]{7,40})?";
    const versionPattern = new RegExp(
      "^(.*?)-(ota-)?" + escapeRegExp(familyRoot) + sourceSuffix + "$",
      "i"
    );
    const versionMatch = stem.match(versionPattern);
    if (!versionMatch || /_repeater_sd06$/i.test(targetPublicationParts(versionMatch[1]).base)) return null;
    const kind = installKindForAsset(extension, merged);
    if (!kind) return null;

    return Object.assign({}, row, {
      target: versionMatch[1],
      otaPackaged: Boolean(versionMatch[2]),
      extension: extension,
      merged: merged,
      installKind: kind,
    });
  }

  function roleParts(target) {
    const definitions = [
      {
        role: "companion",
        pattern: /_(?:companion_radio_|companion_|comp_radio_)/i,
      },
      {
        role: "room",
        pattern: /_(?:room_server|room_svr)(?=$|[_-])/i,
      },
      {
        role: "repeater",
        pattern: /(?:_|-)(?:repeater|repeatr)(?=$|[_-])/i,
      },
      {
        role: "sensor",
        pattern: /_sensor(?=$|[_-])/i,
      },
      {
        role: "partition-expander",
        pattern: /_partition_expander(?=$|[_-])/i,
      },
      {
        role: "terminal",
        pattern: /_terminal_chat(?=$|[_-])/i,
      },
      {
        role: "kiss",
        pattern: /_kiss_modem(?=$|[_-])/i,
      },
    ];

    for (const definition of definitions) {
      const match = definition.pattern.exec(target);
      if (!match) continue;
      return {
        role: definition.role,
        hardware: target.slice(0, match.index),
        tail: target.slice(match.index + match[0].length),
      };
    }
    return { role: "other", hardware: target, tail: "" };
  }

  function modeForRole(role, tail) {
    const value = String(tail).toLowerCase().replace(/^[_-]+/, "");
    if (role === "companion") {
      if (/^full(?:$|[_-])/.test(value)) return "full";
      if (/^usb_ble(?:$|[_-])/.test(value)) return "usb-ble";
      if (/^ble(?:$|[_-])/.test(value)) return "ble";
      if (/^usb(?:$|[_-])/.test(value)) return "usb";
      if (/^wifi(?:$|[_-])/.test(value)) return "wifi";
      if (/^serial(?:$|[_-])/.test(value)) return "serial";
      if (/^ethernet(?:$|[_-])/.test(value)) return "ethernet";
      return "standard";
    }
    // MQTT is an output capability selected under Logging / MQTT. Keeping it
    // out of the connection facet avoids asking for the same choice twice.
    // ESP-NOW, RS-232, and Ethernet remain here because they select distinct
    // bridge firmware or hardware paths.
    if (value.includes("observer_mqtt")) return "standard";
    if (value.includes("bridge_espnow")) return "espnow";
    if (value.includes("bridge_rs232")) return "rs232";
    if (value.includes("ethernet")) return "ethernet";
    return "standard";
  }

  function variantForProfile(role, tail) {
    let value = String(tail);
    if (["repeater", "room", "sensor"].includes(role)) {
      // Publication suffixes distinguish downloads, not physical wiring.
      // Sensor support itself is read from qualified release controls below.
      value = value.replace(/-(?:full|reduced)-ota$/i, "")
        .replace(/-reduced$/i, "");
    }
    if (role === "companion") {
      value = value.replace(
        /^(?:full|wifi_mqtt|usb_ble|usb_wifi|ble|usb|wifi|serial|ethernet)(?=$|[_-])/i,
        " "
      );
      // Power saving and controllable FEM gain are persisted settings. Legacy
      // filenames retain these tokens for exact search, but they are not
      // distinct recommended firmware variants.
      value = value.replace(/(?:^|[_-])ps(?=$|[_-])/gi, " ");
      value = value.replace(/(?:^|[_-])fem(?:on|off)(?=$|[_-])/gi, " ");
    }
    value = value.replace(/-full-usb-wifi/gi, "");
    value = value.replace(/-logging/gi, "");
    value = value.replace(/(?:^|[_-])full(?=$|[_-])/gi, " ");
    value = value.replace(/observer_mqtt/gi, " ");
    value = value.replace(/bridge_espnow/gi, " ");
    value = value.replace(/bridge_rs232/gi, " ");
    value = value.replace(/lora_ota/gi, " ");
    value = value.replace(/(?:^|[_-])ethernet(?=$|[_-])/gi, " ");
    value = value.replace(/^[_\-\s]+|[_\-\s]+$/g, "");
    if (!value) return "default";
    return value.toLowerCase().replace(/[^a-z0-9]+/g, "-")
      .replace(/^-+|-+$/g, "") || "default";
  }

  function targetPublicationParts(target) {
    let base = String(target || "");
    const sensorSuffix = (base.match(/-(?:full|reduced)(?:-ota)?$/i) || [""])[0];
    if (sensorSuffix) base = base.slice(0, -sensorSuffix.length);
    const bootloaderSuffix = (base.match(/-with-bootloader-\d+(?:\.\d+){2}(?:-preview\.\d+)?$/i) || [""])[0];
    if (bootloaderSuffix) base = base.slice(0, -bootloaderSuffix.length);
    return { base: base, sensorSuffix: sensorSuffix, bootloaderSuffix: bootloaderSuffix };
  }

  function targetWithoutBootloader(target) {
    const publication = targetPublicationParts(target);
    return publication.base + publication.sensorSuffix;
  }

  function parseTargetProfile(target) {
    const publication = targetPublicationParts(target);
    const parentTarget = publication.base + publication.sensorSuffix;
    const parts = roleParts(parentTarget);
    const sourceHardware = parts.hardware || target;
    const lowerTarget = target.toLowerCase();
    const lowerTail = parts.tail.toLowerCase();
    const mode = modeForRole(parts.role, parts.tail);
    const unifiedLogging = lowerTarget.includes("-full-usb-wifi");
    const fullLoggingFallback = parts.role !== "companion" &&
      lowerTarget.includes("-full-logging");
    const logging = unifiedLogging
      ? "runtime"
      : fullLoggingFallback
        ? "usb-runtime"
        : lowerTarget.includes("observer_mqtt") ||
            (parts.role === "companion" &&
              /(?:^|[_-])wifi_mqtt(?=$|[_-])/.test(lowerTail))
          ? "wifi"
          : lowerTarget.includes("-logging")
            ? "usb"
            : "none";
    const loggingModes = unifiedLogging
      ? ["none", "usb", "wifi", "both"]
      : fullLoggingFallback
        ? ["none", "usb"]
        : [logging];
    const feature = lowerTail.includes("-full") ||
      (parts.role === "companion" && mode === "full")
      ? "full"
      : "standard";
    const explicitOta = parts.role === "partition-expander" ||
      lowerTarget.includes("lora_ota")
      ? "lora-receiver"
      : parts.role === "companion" && mode === "full"
        ? "lora-source"
        : "";
    let variant = variantForProfile(parts.role, parts.tail);
    if (/^RAK_(?:3401|4631)_repeater_unified_lora_ota(?:-(?:full|reduced)(?:-ota)?)?$/i.test(parentTarget)) {
      variant = "default";
    }
    if (/^RAK_4631_repeater_ethernet(?:-(?:full|reduced)(?:-ota)?)?$/i.test(parentTarget)) {
      // The RAK13800 Ethernet image is a real hardware choice, separate from
      // adaptive storage. Label it consistently for both sensor policies.
      variant = "ethernet";
    }
    if (sourceHardware === "Station_G2_logging") {
      variant = variant === "default"
        ? "rx-boosted"
        : variant + "-rx-boosted";
    }
    // Keep the historical internal target on the default facet. For the
    // other exact identity, avoid claiming a storage type from a filename.
    if (/^WioTrackerL1-1W_(?:repeater|room_server)_lora_ota_no_external_sensors-full$/i.test(parentTarget)) {
      variant = "default";
    }
    if (/^WioTrackerL1-1W_(?:repeater|room_server)_lora_ota-(?:full|reduced)$/i.test(parentTarget)) {
      variant = "storage-unverified";
    }
    if (publication.bootloaderSuffix) {
      variant = (variant === "default" ? "" : variant + "-") +
        publication.bootloaderSuffix.slice(1).replace(/\./g, "-").toLowerCase();
    }

    return {
      target: target,
      sourceHardware: sourceHardware,
      hardware: canonicalHardware(sourceHardware),
      role: parts.role,
      logging: logging,
      loggingModes: loggingModes,
      mode: mode,
      feature: feature,
      variant: variant,
      explicitOta: explicitOta,
    };
  }

  function canonicalHardware(hardware) {
    const value = String(hardware || "");
    return HARDWARE_ALIASES[value] || value;
  }

  function isHiddenLegacyProfile(profile) {
    const target = String(profile && profile.target || "");
    const lowerTarget = target.toLowerCase();
    // Exact migration targets must stay selectable even when their ordinary
    // firmware has a newer recommended hardware profile.
    if (profile.migrationPackage) return false;
    return HIDDEN_PROFILE_HARDWARE.includes(profile.sourceHardware) ||
      HIDDEN_PROFILE_TARGETS.includes(target) ||
      // SolarXiao room installations use their onboard external-QSPI recipe.
      // Retain internal-only downloads for exact compatibility searches,
      // including when a release has no matching QSPI image.
      /^solarxiao_(?:30|33)s_room_server(?:_lora_ota_no_external_sensors)?(?:-(?:full|reduced)(?:-ota)?)?$/
        .test(lowerTarget) ||
      (lowerTarget.includes("companion_radio_") &&
        /(?:^|[_-])(?:ps|femoff)(?=$|[_-])/.test(lowerTarget));
  }

  function isDualCdcFullCompanion(profile) {
    if (!profile || profile.role !== "companion" || profile.mode !== "full") {
      return false;
    }
    // WM1110's computer port is CH340C -> Serial1. Its DFU ZIP does not
    // imply native USB or a separate logging CDC, even without metadata.
    if (/^wio_wm1110_companion_radio_full$/i.test(profile.target || "")) return false;
    const installKinds = Array.isArray(profile.installKinds)
      ? profile.installKinds
      : [];
    // Native nRF52 releases normally publish both Serial DFU ZIP and UF2.
    // Treat a UF2-only Full profile as nRF52 too so an incomplete release page
    // does not mislabel it as an ESP32 single-TTY image. ESP32 Full profiles
    // always publish BIN assets.
    return installKinds.includes("zip") ||
      (installKinds.includes("uf2") &&
        !installKinds.includes("bin") &&
        !installKinds.includes("merged-bin"));
  }

  function isFullCompanion(profile) {
    return Boolean(profile && profile.role === "companion" &&
      profile.mode === "full");
  }

  function replacementKey(profile) {
    let hardware = String(profile && profile.hardware || "").toLowerCase();
    // The generated base V4 Full image auto-detects both V4.2 and V4.3 FEMs.
    // Older V4.3 transport artifacts therefore have the same physical
    // replacement even though their filename hardware prefix differs.
    if (hardware === "heltec_v4_3") hardware = "heltec_v4";
    return hardware + "\n" + String(profile && profile.variant || "default");
  }

  function matchingPublicationReplacement(profile, candidate) {
    if (!candidate) return false;
    const original = targetPublicationParts(profile.target);
    const successor = targetPublicationParts(candidate.target);
    if (original.sensorSuffix.toLowerCase() !== successor.sensorSuffix.toLowerCase() ||
        original.bootloaderSuffix.toLowerCase() !== successor.bootloaderSuffix.toLowerCase()) return false;
    if (!original.bootloaderSuffix) return true;

    // An ordinary image or a different bootloader cannot retire an embedded
    // download. Wait until both exact assets have release-bound controls and
    // prove the same bootloader image, hardware and sensor policy.
    const embedded = profile.embeddedBootloader;
    const replacement = candidate.embeddedBootloader;
    const controls = profile.controls;
    const replacementControls = candidate.controls;
    return Boolean(embedded && replacement && controls && replacementControls &&
      profile.hardware === candidate.hardware && profile.role === candidate.role &&
      profile.releaseFamily === candidate.releaseFamily &&
      profile.sensorProfile === candidate.sensorProfile &&
      /^[0-9a-f]{40}$/i.test(controls.sensorProfileSource || "") &&
      controls.sensorProfileSource === replacementControls.sensorProfileSource &&
      controls.embeddedBootloaderSource === controls.sensorProfileSource &&
      replacementControls.embeddedBootloaderSource === replacementControls.sensorProfileSource &&
      ["release", "profile", "candidate_sha256", "asset_sha256", "manifest_sha256"].every(function (key) {
        return typeof embedded[key] === "string" && embedded[key].length > 0 &&
          (!key.endsWith("_sha256") || /^[0-9a-f]{64}$/i.test(embedded[key])) &&
          embedded[key] === replacement[key];
      }));
  }

  function adaptiveRakStorageProfile(profile) {
    const controls = profile && profile.controls;
    const lora = controls && controls.updateRequirements && controls.updateRequirements.lora;
    return Boolean(controls && controls.platform === "NRF52_PLATFORM" && lora &&
      lora.storage === "adaptive_internal_or_external_qspi");
  }

  function omitTransportsReplacedByFull(profiles, embeddedOnly) {
    const fullKeys = new Set((profiles || []).filter(function (profile) {
      return isFullCompanion(profile);
    }).map(replacementKey));
    const combinedUsbBleKeys = new Set((profiles || []).filter(
      function (profile) {
        return profile.role === "companion" && profile.mode === "usb-ble";
      }
    ).map(replacementKey));
    const terminalReplacementKeys = new Set((profiles || []).filter(
      function (profile) {
        return profile.role === "companion" &&
          (profile.mode === "full" || profile.mode === "usb" ||
            profile.mode === "usb-ble");
      }
    ).map(replacementKey));
    const targets = new Map((profiles || []).map(function (profile) {
      return [String(profile.target || "").toLowerCase(), profile];
    }));
    const mergedRs232Targets = {
      heltec_t096_repeater_bridge_rs232: "heltec_t096_repeater",
      heltec_t096_repeater_bridge_rs232_lora_ota_no_external_sensors:
        "heltec_t096_repeater_lora_ota_no_external_sensors",
      rak_4631_repeater_bridge_rs232_serial1_lora_ota_no_external_sensors:
        ["rak_4631_repeater_unified_lora_ota", "rak_4631_repeater_lora_ota_no_external_sensors"],
      rak_4631_repeater_bridge_rs232_serial2_lora_ota_no_external_sensors:
        ["rak_4631_repeater_unified_lora_ota", "rak_4631_repeater_lora_ota_no_external_sensors"],
      rak_4631_repeater_bridge_rs232_serial1:
        ["rak_4631_repeater_unified_lora_ota", "rak_4631_repeater"],
      rak_4631_repeater_bridge_rs232_serial2:
        ["rak_4631_repeater_unified_lora_ota", "rak_4631_repeater"],
      promicro_repeater_bridge_rs232_serial1: "promicro_repeater",
      heltec_t114_without_display_repeater_bridge_rs232:
        "heltec_t114_without_display_repeater",
      heltec_t114_repeater_bridge_rs232: "heltec_t114_repeater",
      rak_3112_repeater_bridge_rs232: "rak_3112_repeater",
      rak_11310_repeater_bridge_rs232: "rak_11310_repeater",
      waveshare_rp2040_lora_repeater_bridge_rs232:
        "waveshare_rp2040_lora_repeater",
      solarxiao_30s_repeater_bridge_rs232: "solarxiao_30s_repeater",
      solarxiao_33s_repeater_bridge_rs232: "solarxiao_33s_repeater",
      heltec_v3_repeater_bridge_rs232: "heltec_v3_repeater",
      heltec_wsl3_repeater_bridge_rs232: "heltec_wsl3_repeater",
      lilygo_tlora_v2_1_1_6_repeater_bridge_rs232:
        "lilygo_tlora_v2_1_1_6_repeater",
    };

    return (profiles || []).filter(function (profile) {
      const target = String(profile.target || "").toLowerCase();
      const publication = targetPublicationParts(target);
      if (embeddedOnly && !publication.bootloaderSuffix) return true;
      const key = replacementKey(profile);
      const replacedAttachedTransport = profile.role === "companion" &&
        (profile.mode === "usb" || profile.mode === "ble" ||
          profile.mode === "wifi" || profile.mode === "serial" ||
          profile.mode === "ethernet" || profile.mode === "usb-ble");
      const replacedByUsbBle = profile.role === "companion" &&
        (profile.mode === "usb" || profile.mode === "ble") &&
        combinedUsbBleKeys.has(key);
      const replacedTerminal = profile.role === "terminal" &&
        terminalReplacementKeys.has(key);
      const suffix = publication.bootloaderSuffix + publication.sensorSuffix;
      const rs232Replacement = mergedRs232Targets[publication.base];
      // Recommendations prefer the combined UART2 image on RAK4631. Exact
      // Serial1 files remain in raw rows for existing GPS-free installations;
      // this preference does not migrate their wiring or OTA identity.
      // Preserve the exact sensor policy: a Full image does not replace a
      // missing Reduced image, or an older unsuffixed compatibility image.
      const replacedRs232 = Boolean(rs232Replacement &&
        [].concat(rs232Replacement).some(function (replacement) {
          const candidate = targets.get(replacement + suffix);
          if (!matchingPublicationReplacement(profile, candidate)) return false;
          return !publication.bootloaderSuffix ||
            /^rak_4631_repeater_/.test(target) && candidate.controls.rs232Merged === true &&
            candidate.controls.rs232Source === candidate.controls.sensorProfileSource &&
            releaseBoundControl(candidate, "rs232") && adaptiveRakStorageProfile(candidate);
        }));
      return !(replacedAttachedTransport && fullKeys.has(key)) &&
        !replacedByUsbBle && !replacedTerminal && !replacedRs232;
    });
  }

  function omitLegacyObserverCompatibilityProfiles(profiles) {
    const targets = new Map((profiles || []).map(function (profile) {
      return [String(profile && profile.target || "").toLowerCase(), profile];
    }));

    return (profiles || []).filter(function (profile) {
      const target = String(profile && profile.target || "");
      // TLora cannot fit UART, MQTT and ESP-NOW together. Its normal Full
      // UART image and Full MQTT observer are both intentional choices.
      if (/^LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_?-full-usb-wifi$/i.test(target)) {
        return true;
      }
      // Same-partition ESP32 migrations publish the ordinary target's Full
      // image with its established mOTA identity. The former observer-named
      // Full image remains in the release for deployed devices that still use
      // that identity, but it is not a second picker choice when the exact
      // successor is present. Keep an unmatched observer image visible: it
      // may still be the only compatible recipe for that hardware/role.
      const successor = target.replace(
        /_observer_mqtt_?(?=-full-usb-wifi$)/i, ""
      );
      const other = targets.get(successor.toLowerCase());
      if (successor !== target && other && (profile.migrationPackage || other.migrationPackage)) {
        // These OTA identities are different even if runtime capabilities
        // overlap; expose both so a deployed node gets its exact image.
        profile.variant = "observer-identity";
        return true;
      }
      return successor === target || !targets.has(successor.toLowerCase());
    });
  }

  function stationG3SharedSlotProfile(profile) {
    const controls = profile && profile.controls;
    return Boolean(controls && controls.platform === "ESP32_PLATFORM" &&
      controls.radioSlotAuto === true && controls.radioSlotFamily === "sx1262" &&
      /^[0-9a-f]{40}$/.test(controls.radioSlotSource || "") &&
      Array.isArray(profile.files) && profile.files.length > 0 &&
      profile.files.every(function (file) {
        const hash = String(file.name || "").match(/-([0-9a-f]{8,40})(?:-merged)?\.(?:bin|hex|uf2|zip)$/i);
        return hash && controls.radioSlotSource.startsWith(hash[1].toLowerCase());
      }));
  }

  function t114AutoDisplayProfile(profile) {
    const controls = profile && profile.controls;
    return Boolean(controls && controls.platform === "NRF52_PLATFORM" &&
      controls.display === true && controls.displayAuto === true && controls.displayController === "st7789" &&
      /^[0-9a-f]{40}$/.test(controls.displaySource || "") &&
      /^heltec_t114_/i.test(profile.target || "") &&
      Array.isArray(profile.files) && profile.files.length > 0 && profile.files.every(function (file) {
        const hash = String(file.name || "").match(/-([0-9a-f]{8,40})\.(?:hex|uf2|zip)$/i);
        return hash && controls.displaySource.startsWith(hash[1].toLowerCase());
      }));
  }

  function t114HeadlessModemProfile(profile) {
    return Boolean(profile && profile.role === "kiss" && profile.controls &&
      profile.controls.platform === "NRF52_PLATFORM" && profile.controls.display === false &&
      /^[0-9a-f]{40}$/.test(profile.controlsSource || "") && profile.files.length > 0 &&
      profile.files.every(function (file) {
        const hash = file.name.match(/-([0-9a-f]{8,40})\.(?:hex|uf2|zip)$/i);
        return hash && profile.controlsSource.startsWith(hash[1].toLowerCase());
      }));
  }

  function releaseBoundControl(profile, key) {
    const controls = profile && profile.controls;
    const source = controls && controls[key + "Source"];
    return Boolean(controls && controls[key] === true && /^[0-9a-f]{40}$/.test(source || "") &&
      Array.isArray(profile.files) && profile.files.length && profile.files.every(function (file) {
        const hash = file.name.match(/-([0-9a-f]{8,40})(?:-merged)?\.(?:bin|hex|uf2|zip)$/i);
        return hash && source.startsWith(hash[1].toLowerCase());
      }));
  }

  function combinedPicoCompanion(profile) {
    return Boolean(profile && profile.target === "PicoW_companion_radio" &&
      profile.controls && profile.controls.platform === "RP2040_PLATFORM" &&
      releaseBoundControl(profile, "combinedCompanion"));
  }

  function unifiedV4DisplayProfile(profile) {
    return Boolean(profile && profile.hardware === "heltec_v4" &&
      profile.controls && profile.controls.platform === "ESP32_PLATFORM" &&
      profile.controls.display === true && releaseBoundControl(profile, "unifiedV4Display"));
  }

  function unifiedWioL1DisplayProfile(profile) {
    return Boolean(profile && profile.hardware === "WioTrackerL1" && isFullCompanion(profile) &&
      profile.controls && profile.controls.platform === "NRF52_PLATFORM" &&
      optionalAutoDisplayProfile(profile) && releaseBoundControl(profile, "unifiedWioL1Display"));
  }

  const RADIO_DETECT_FAMILIES = [
    ["Tbeam", ["Tbeam_SX1262", "Tbeam_SX1276"]],
    ["LilyGo_T3S3", ["LilyGo_T3S3_sx1262", "LilyGo_T3S3_sx1276"]],
    ["Generic_E22", ["Generic_E22_sx1262", "Generic_E22_sx1268"]],
    ["Generic_E22_m33s", []],
    ["Meshadventurer", ["Meshadventurer_sx1262", "Meshadventurer_sx1268"]],
    ["Meshadventurer_m33s", []],
    ["Tenstar_C3", ["Tenstar_C3_sx1262", "Tenstar_C3_sx1268"]],
    ["muzi_base", ["muzi_base_uno", "muzi_base_duo", "muzi_base_uno_superIO", "muzi_base_duo_superIO"], "NRF52_PLATFORM"],
  ];

  function autoRadioProfile(profile) {
    return Boolean(profile && profile.controls &&
      RADIO_DETECT_FAMILIES.some(function (family) {
        return profile.hardware === family[0] && profile.controls.platform === (family[2] || "ESP32_PLATFORM");
      }) &&
      releaseBoundControl(profile, "autoLoRaRadio"));
  }

  function consolidationSuccessor(profile, candidate) {
    if (!profile || !candidate || profile.role !== candidate.role) return false;
    if (/^WioTrackerL1Eink_companion_radio_(?:ble|full)$/.test(profile.target) && profile.role === "companion") {
      return unifiedWioL1DisplayProfile(candidate);
    }
    if (profile.target === "heltec_v4_r8_tft_kiss_modem") {
      return candidate.target === "heltec_v4_r8_kiss_modem" && candidate.controls &&
        candidate.controls.platform === "ESP32_PLATFORM" && releaseBoundControl(candidate, "headlessR8Kiss");
    }
    if (profile.target === "WioTrackerL1Eink_kiss_modem") {
      return candidate.target === "WioTrackerL1_kiss_modem" && candidate.controls &&
        candidate.controls.platform === "NRF52_PLATFORM" && releaseBoundControl(candidate, "headlessWioL1Kiss");
    }
    const radioFamily = RADIO_DETECT_FAMILIES.find(function (family) {
      return family[1].includes(profile.hardware);
    });
    if (radioFamily && candidate.hardware === radioFamily[0] && autoRadioProfile(candidate)) {
      return candidate.feature === profile.feature && candidate.ota === profile.ota &&
        (!profile.sensorProfile || profile.sensorProfile === candidate.sensorProfile) &&
        (profile.role !== "companion" || isFullCompanion(candidate)) &&
        (!/^muzi_base_(?:uno|duo)_superIO$/i.test(profile.hardware) || optionalAutoDisplayProfile(candidate));
    }
    if (/^heltec_v4(?:_3)?(?:_expansionkit)?(?:_tft)?$/.test(profile.hardware) &&
        profile.hardware !== "heltec_v4" && unifiedV4DisplayProfile(candidate)) {
      return candidate.feature === profile.feature && candidate.ota === profile.ota &&
        (!profile.sensorProfile || profile.sensorProfile === candidate.sensorProfile) &&
        (profile.role !== "companion" || isFullCompanion(candidate));
    }
    if (/^PicoW_companion_radio_(usb|ble|wifi)$/.test(profile.target)) {
      return combinedPicoCompanion(candidate);
    }
    const muzi = /^muzi_base_(uno|duo)_superIO$/i.exec(profile.hardware);
    if (muzi) {
      return candidate.hardware.toLowerCase() === "muzi_base_" + muzi[1].toLowerCase() &&
        isFullCompanion(candidate) && optionalAutoDisplayProfile(candidate);
    }
    if (profile.hardware === "LilyGo_T-Echo-Lite_non_shell") {
      return candidate.hardware === "LilyGo_T-Echo-Lite" && isFullCompanion(candidate) && optionalAutoDisplayProfile(candidate);
    }
    if (profile.hardware === "heltec_rc32_without_display") {
      return candidate.hardware === "heltec_rc32" && optionalAutoDisplayProfile(candidate) &&
        (!profile.sensorProfile || profile.sensorProfile === candidate.sensorProfile);
    }
    if (profile.hardware === "heltec_v4_expansionkit" && ["repeater", "room"].includes(profile.role)) {
      return candidate.hardware === "heltec_v4" && candidate.feature === profile.feature &&
        candidate.controls && candidate.controls.platform === "ESP32_PLATFORM" &&
        releaseBoundControl(candidate, "oledExpansionCompatible");
    }
    if (["heltec_v4_expansionkit_tft", "heltec_v4_3_expansionkit_tft"].includes(profile.hardware) && profile.role === "companion") {
      return candidate.target === "heltec_v4_tft_companion_radio_full_femon" &&
        isFullCompanion(candidate) && candidate.controls && candidate.controls.platform === "ESP32_PLATFORM" &&
        releaseBoundControl(candidate, "tftExpansionCompatible");
    }
    if (profile.hardware === "heltec_v4_r8_tft_portrait" && ["repeater", "room"].includes(profile.role)) {
      return candidate.hardware === "heltec_v4_r8_tft" && candidate.feature === profile.feature &&
        candidate.controls && candidate.controls.platform === "ESP32_PLATFORM" &&
        releaseBoundControl(candidate, "displayRotation");
    }
    return false;
  }

  function omitConsolidatedProfiles(profiles) {
    return (profiles || []).filter(function (profile) {
      if (profile.migrationPackage) return true;
      return !profiles.some(function (candidate) { return consolidationSuccessor(profile, candidate); });
    });
  }

  function optionalAutoDisplayProfile(profile) {
    const controls = profile && profile.controls;
    const target = String(profile && profile.target || "").toLowerCase();
    const controller = /^heltec_rc32_(?!without_display_)/.test(target) ? "nv3001b"
      : /^heltec_(?:wireless_tracker|tracker_v1_1)_/.test(target) ? "st7735"
      : /^heltec_v4_r8_tft_/.test(target) ? "st7789"
      : /^muzi_base_(?:(?:uno|duo)_(?:superio_)?)?companion_radio_/.test(target) ? "sh1107"
      : /^lilygo_t-echo-lite_(?:non_shell_)?(?:companion_radio_|repeater|room_server)/.test(target) ? "ssd1681"
      : /^wiotrackerl1_companion_radio_(?:ble|full)$/.test(target) ? "sh1106_ssd1680" : "";
    const platform = ["sh1107", "ssd1681", "sh1106_ssd1680"].includes(controller) ? "NRF52_PLATFORM" : "ESP32_PLATFORM";
    return Boolean(controller && controls && controls.platform === platform &&
      controls.display === true && controls.displayAuto === true && controls.displayController === controller &&
      /^[0-9a-f]{40}$/.test(controls.displaySource || "") &&
      (!profile.controlsSource || controls.displaySource === profile.controlsSource) &&
      Array.isArray(profile.files) && profile.files.length > 0 && profile.files.every(function (file) {
        const hash = String(file.name || "").match(/-([0-9a-f]{8,40})(?:-merged)?\.(?:bin|hex|uf2|zip)$/i);
        return hash && controls.displaySource.startsWith(hash[1].toLowerCase());
      }));
  }

  function omitT114DisplayDuplicates(profiles) {
    const families = new Map();
    function role(profile) { return profile.role || parseTargetProfile(profile.target).role; }
    function family(profile) { return profile.releaseFamily || profile.files[0].familyTag || ""; }
    function qualified(profile) {
      return /^heltec_t114_/i.test(profile.target || "") && !/_without_display_/i.test(profile.target) &&
        (t114AutoDisplayProfile(profile) || t114HeadlessModemProfile(profile));
    }
    (profiles || []).forEach(function (profile) {
      if (!qualified(profile)) return;
      const key = role(profile);
      const previous = families.get(key);
      const date = String(profile.files[0].publishedAt || "");
      const previousDate = previous && String(previous.files[0].publishedAt || "");
      if (!previous || date > previousDate ||
          (date === previousDate && profile.t114Preview && !previous.t114Preview)) {
        families.set(key, profile);
      }
    });
    return (profiles || []).filter(function (profile) {
      if (!/^heltec_t114_/i.test(profile.target || "")) return true;
      const replacement = families.get(role(profile));
      // Recommend the newest qualified family for this role, including its
      // real sensor/OTA choices. Historical screen-assumed and headless
      // policies stay in raw rows, never renamed into a new OTA identity.
      return !replacement || qualified(profile) && family(profile) === family(replacement);
    });
  }

  function hardwareChoiceLabel(field, value, profiles, family) {
    const matches = (profiles || []).filter(function (profile) {
      return profile[field] === value;
    });
    if (value === "Station_G3_ESP32" && matches.length > 0 &&
        matches.every(function (profile) {
          return profile.hardware === "Station_G3_ESP32" && stationG3SharedSlotProfile(profile);
        })) {
      return "Station G3 ESP32 (automatic slot detection)";
    }
    if (String(value).toLowerCase() === "heltec_t114" && matches.length > 0 &&
        matches.every(t114AutoDisplayProfile)) return "Heltec T114 (automatic screen detection)";
    if (field === "hardware" && matches.length > 0 && matches.every(optionalAutoDisplayProfile)) {
      return (family ? humanizeHardwareVariant(value, family) : humanizeHardware(value)) + " (automatic screen detection)";
    }
    return field === "hardware" && family
      ? humanizeHardwareVariant(value, family) : humanizeHardware(value);
  }

  function omitStationG3SlotDuplicates(profiles) {
    const successors = new Set((profiles || []).filter(stationG3SharedSlotProfile)
      .map(function (profile) { return profile.target; }));
    return (profiles || []).filter(function (profile) {
      const target = String(profile.target || "");
      const match = /^Station_G3_ESP32_r2_(repeater(?:_observer_mqtt)?|room_server(?:_observer_mqtt)?|sensor)((?:-(?:full|reduced|usb|wifi|logging|ota))*)$/.exec(target);
      return !match || !successors.has("Station_G3_ESP32_" + match[1] + match[2]);
    });
  }

  function omitRakStorageProfilesWhenUnified(profiles, embeddedOnly) {
    const targets = new Map((profiles || []).map(function (profile) {
      return [String(profile && profile.target || "").toLowerCase(), profile];
    }));
    return (profiles || []).filter(function (profile) {
      const target = String(profile && profile.target || "").toLowerCase();
      const publication = targetPublicationParts(target);
      if (embeddedOnly && !publication.bootloaderSuffix) return true;
      const match = /^rak_(3401|4631)_repeater_(?:lora_ota_no_external_sensors|w25q16_lora_ota|rak15001_slot_c_lora_ota|rak13302_w25q16_lora_ota)$/.exec(publication.base);
      if (!match) return true;
      const candidate = targets.get("rak_" + match[1] + "_repeater_unified_lora_ota" +
        publication.bootloaderSuffix + publication.sensorSuffix);
      if (!matchingPublicationReplacement(profile, candidate)) return true;
      return Boolean(publication.bootloaderSuffix &&
        !adaptiveRakStorageProfile(candidate));
    });
  }

  function omitReplacedQspiProfiles(profiles) {
    const qspiPairs = new Map();
    (profiles || []).forEach(function (profile) {
      const controls = profile.controls;
      const target = String(profile.target || "").toLowerCase();
      if (!controls || controls.platform !== "NRF52_PLATFORM" ||
          profile.ota !== "lora-receiver" || !profile.sensorProfile ||
          !controls.updateRequirements || !controls.updateRequirements.lora ||
          controls.updateRequirements.lora.storage !== "external_qspi" ||
          !target.endsWith("-" + profile.sensorProfile)) return;
      const base = target.slice(0, -profile.sensorProfile.length - 1);
      if (!qspiPairs.has(base)) qspiPairs.set(base, new Map());
      qspiPairs.get(base).set(profile.sensorProfile, profile);
    });
    function qualifiedPair(base) {
      const pair = qspiPairs.get(base);
      if (!pair || !pair.has("full") || !pair.has("reduced")) return null;
      return pair.get("full").controls.sensorProfileSource.toLowerCase() ===
        pair.get("reduced").controls.sensorProfileSource.toLowerCase() ? pair : null;
    }
    return (profiles || []).filter(function (profile) {
      const hardware = String(profile.hardware || "").toLowerCase();
      const target = String(profile.target || "").toLowerCase();
      // Keep supported roles in older releases until their exact QSPI pair
      // is downloadable. A source-only recipe does not replace a download.
      if (Object.hasOwn(QSPI_LOADER_NAMES, hardware) ||
          hardware === "thinknode_m8") {
        const alias = /^_(repeater|room_server|sensor)_lora_ota(?:_no_external_sensors)?(?:-(?:full|reduced)(?:-ota)?)?$/
          .exec(target.slice(hardware.length));
        if (alias && target.startsWith(hardware + "_") && qualifiedPair(hardware + "_" + alias[1])) return false;
      }
      if (QSPI_ROOM_HARDWARE.includes(hardware) &&
          /^_room_server(?:_lora_ota_no_external_sensors)?(?:-(?:full|reduced)(?:-ota)?)?$/
            .test(target.slice(hardware.length)) &&
          qualifiedPair(hardware + "_room_server_lora_ota")) return false;
      if (hardware === "lilygo_t-echo-lite" &&
          /^_repeater(?:_lora_ota_no_external_sensors)?(?:-(?:full|reduced)(?:-ota)?)?$/
            .test(target.slice(hardware.length)) &&
          qualifiedPair(hardware + "_repeater_lora_ota")) return false;
      const pair = qualifiedPair(hardware + "_repeater");
      if (!pair) return true;
      if (QSPI_REPEATER_ALIAS_HARDWARE.includes(hardware) &&
          /^_repeater_lora_ota_no_external_sensors(?:-(?:full|reduced)(?:-ota)?)?$/
            .test(target.slice(hardware.length))) return false;
      if (hardware === "xiao_nrf52" &&
          /^xiao_nrf52_repeater_bridge_rs232(?:_lora_ota_no_external_sensors)?(?:-(?:full|reduced)(?:-ota)?)?$/.test(target)) {
        // A filename or static UART flag cannot prove the merged image's
        // runtime bridge control. Each qualified policy needs release-bound
        // packaged control evidence for the same source as its sensor proof.
        return !["full", "reduced"].every(function (policy) {
          const controls = pair.get(policy).controls;
          return controls.rs232 === true && controls.rs232Merged === true &&
            typeof controls.rs232Source === "string" &&
            /^[0-9a-f]{40}$/i.test(controls.rs232Source) &&
            controls.rs232Source.toLowerCase() === controls.sensorProfileSource.toLowerCase();
        });
      }
      return true;
    });
  }

  function applyFullCompanionCapabilities(profiles) {
    return (profiles || []).map(function (profile) {
      if (!isFullCompanion(profile)) return profile;

      // Every Full Companion has USB logging. Resolved build metadata expands
      // these modes to include WiFi/both only when the resolved build has MQTT.
      profile.logging = "usb-runtime";
      profile.loggingModes = ["none", "usb"];
      profile.dedicatedUsbLogging = false;
      if (isDualCdcFullCompanion(profile)) {
        profile.dedicatedUsbLogging = true;
      }
      return profile;
    });
  }

  function applyMergedRak4631RepeaterCapabilities(profiles) {
    return (profiles || []).map(function (profile) {
      const target = String(profile && profile.target || "").toLowerCase();
      if (!/^rak_4631_repeater(?:_lora_ota_no_external_sensors|_unified_lora_ota)?(?:-(?:full|reduced))?$/.test(target)) {
        return profile;
      }

      // The canonical RAK4631 repeater contains both the ordinary interface
      // and the runtime-selectable RS232 bridge. Legacy Serial1/Serial2 target
      // rows remain exact OTA compatibility assets; do not attach their files
      // to this profile merely to expose the merged image's second mode.
      profile.mode = "standard";
      profile.connectionModes = ["standard", "rs232"];
      return profile;
    });
  }

  function applyMergedStandardUsbLoggingCapabilities(profiles) {
    return (profiles || []).map(function (profile) {
      const safeRole = [
        "companion", "repeater", "room", "sensor", "terminal",
      ].includes(profile.role);
      const unsafeCompanionMode = profile.role === "companion" &&
        (profile.mode === "ble" || profile.mode === "full");
      if (profile.logging !== "none" || profile.ota !== "none" ||
          !safeRole || unsafeCompanionMode) {
        return profile;
      }

      profile.logging = "usb-runtime";
      profile.loggingModes = ["none", "usb"];
      return profile;
    });
  }

  function applyReleaseRuntimeCapabilities(profile, controls) {
    if (combinedPicoCompanion(profile)) {
      profile.mode = "combined";
      profile.variant = "default";
      profile.connectionModes = ["combined", "usb", "ble", "wifi", "standard"];
    }
    if (["none", "lora-receiver", "lora-source"].includes(controls.otaRole)) {
      profile.ota = controls.otaRole;
    }

    const modes = controls.loggingModes;
    const source = controls.loggingSource;
    const sourceMatches = !source || (typeof source === "string" &&
      /^[0-9a-f]{40}$/i.test(source) && profile.files.length > 0 &&
      profile.files.every(function (file) {
        return file.name.toLowerCase().replace(/\.(bin|hex|uf2|zip)$/i, "")
          .replace(/-merged$/, "")
          .endsWith("-" + source.slice(0, 8).toLowerCase());
      }));
    if (sourceMatches && Array.isArray(modes)) {
      const key = modes.join(",");
      if (key === "none") {
        profile.logging = "none";
        profile.loggingModes = ["none"];
      } else if (key === "none,usb" && controls.loggingControl === "usb.logging") {
        profile.logging = "usb-runtime";
        profile.loggingModes = modes.slice();
      } else if (key === "none,usb,wifi,both" &&
                 controls.loggingControl === "logging.output") {
        profile.logging = "runtime";
        profile.loggingModes = modes.slice();
      }
    }
    // T-LoRa has two distinct Full images because its UART bridge and MQTT
    // client cannot fit together. USB/off logging must not collapse them into
    // one firmware-profile button. Qualify the split against the exact files.
    if (source && sourceMatches && source === profile.controlsSource &&
        controls.platform === "ESP32_PLATFORM" && controls.espnowBridge === true) {
      const loggingKey = Array.isArray(modes) ? modes.join(",") : "";
      if (/^LilyGo_TLora_V2_1_1_6_repeater-full-(?:logging|usb-wifi)$/i.test(profile.target) &&
          controls.loggingControl === "usb.logging" && loggingKey === "none,usb" && controls.mqtt === false &&
          controls.rs232Merged === true && controls.rs232Source === source &&
          releaseBoundControl(profile, "rs232")) {
        profile.variant = "rs232-bridge";
      } else if (/^LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_?-full-usb-wifi$/i.test(profile.target) &&
                 controls.loggingControl === "logging.output" && loggingKey === "none,usb,wifi,both" &&
                 controls.mqtt === true && controls.rs232 === false) {
        profile.variant = "mqtt-observer";
      }
    }
    if (/^wio_wm1110_companion_radio_full$/i.test(profile.target || "")) {
      // Keep old/foreign controls from overriding this exact wired backend.
      // Qualified current controls also publish an explicit source-bound false.
      profile.dedicatedUsbLogging = false;
    } else if (typeof controls.dedicatedUsbLogging === "boolean") {
      profile.dedicatedUsbLogging = controls.dedicatedUsbLogging;
    }
    const sensorSource = controls.sensorProfileSource;
    const sensorSourceMatches = typeof sensorSource === "string" && /^[0-9a-f]{40}$/i.test(sensorSource) &&
      profile.files.length > 0 && profile.files.every(function (file) {
        const suffix = file.name.replace(/\.(bin|hex|uf2|zip)$/i, "").match(/-([0-9a-f]{7,40})$/i);
        return suffix && sensorSource.toLowerCase().startsWith(suffix[1].toLowerCase());
      });
    if (controls.platform === "NRF52_PLATFORM" && ["repeater", "room", "sensor"].includes(profile.role) &&
        controls.otaRole === "lora-receiver" && Array.isArray(controls.updateMethods) &&
        controls.updateMethods.includes("lora") && sensorSourceMatches &&
        ["full", "reduced"].includes(controls.sensorProfile)) {
      profile.sensorProfile = controls.sensorProfile;
      profile.feature = controls.sensorProfile === "full" ? "full" : "standard";
      if (controls.sensorProfile === "full") {
        // A full publication may retain an old reduced logical OTA identity.
        // That identity must not mislabel the actual qualified sensor policy.
        profile.variant = variantWithoutSensorMarker(profile.variant);
      }
    }
    // The L1 1W publishes both internal and external OTA images. Preserve the
    // legacy default selection for internal storage and identify QSPI only
    // from the exact source-bound target and packaged storage metadata.
    if (profile.sensorProfile && sensorSourceMatches &&
        /^WioTrackerL1-1W_(?:repeater|room_server)_lora_ota(?:-with-bootloader-\d+(?:\.\d+){2}(?:-preview\.\d+)?)?-(?:full|reduced)$/i.test(profile.target) &&
        controls.updateRequirements && controls.updateRequirements.lora &&
        controls.updateRequirements.lora.storage === "external_qspi") {
      const suffix = targetPublicationParts(profile.target).bootloaderSuffix;
      profile.variant = "external-qspi" + (suffix ? "-" + suffix.slice(1).replace(/\./g, "-").toLowerCase() : "");
    }
    const embedded = controls.embeddedBootloader;
    if (profile.sensorProfile && ["repeater", "room"].includes(profile.role) &&
        sensorSourceMatches && controls.embeddedBootloaderSource === sensorSource &&
        embedded && /^\d+(?:\.\d+){2}(?:-preview\.\d+)?$/.test(embedded.release || "") &&
        embedded.automatic_delay_seconds === 70 && embedded.image_bytes === 40960 &&
        embedded.activation === "ota bootloader update" &&
        /^[0-9a-f]{64}$/.test(embedded.candidate_sha256 || "") &&
        /^[0-9a-f]{64}$/.test(embedded.asset_sha256 || "") &&
        profile.target.endsWith("-with-bootloader-" + embedded.release + "-" + profile.sensorProfile)) {
      profile.embeddedBootloader = embedded;
    }
  }

  function variantWithoutSensorMarker(value) {
    return String(value || "default").replace(/(?:^|-)no-external-sensors(?=-|$)/g, "")
      .replace(/^-+|-+$/g, "").replace(/--+/g, "-") || "default";
  }

  function qualifiedL1OneWattStorage(profile) {
    const match = /^WioTrackerL1-1W_(?:repeater|room_server)_lora_ota(_no_external_sensors)?(-with-bootloader-\d+(?:\.\d+){2}(?:-preview\.\d+)?)?-(full|reduced)$/i.exec(profile.target || "");
    if (!match) return true;
    const controls = profile.controls;
    const lora = controls && controls.updateRequirements && controls.updateRequirements.lora;
    const expectedStorage = match[1] ? "internal_flash" : "external_qspi";
    // sensorProfile is assigned only after the filename's source-commit
    // prefix, platform, role and LoRa capability match the release data.
    return Boolean(lora && lora.storage === expectedStorage &&
      profile.sensorProfile === match[3].toLowerCase() &&
      (!match[2] || profile.embeddedBootloader));
  }

  function qualifyL1OneWattStoragePairs(profiles) {
    const pairs = new Map();
    (profiles || []).forEach(function (profile) {
      const match = /^WioTrackerL1-1W_(repeater|room_server)_lora_ota(_no_external_sensors)?(-with-bootloader-\d+(?:\.\d+){2}(?:-preview\.\d+)?)?-(full|reduced)$/i.exec(profile.target || "");
      if (!match) return;
      const key = [match[1], match[3] || "", match[4]].join("|").toLowerCase();
      if (!pairs.has(key)) pairs.set(key, []);
      pairs.get(key).push(profile);
    });
    const unavailable = new Set();
    pairs.forEach(function (pair) {
      if (pair.length > 1 && pair.some(function (profile) { return !qualifiedL1OneWattStorage(profile); })) {
        pair.forEach(function (profile) { unavailable.add(profile); });
      }
    });
    return (profiles || []).filter(function (profile) {
      return !unavailable.has(profile) && qualifiedL1OneWattStorage(profile);
    });
  }

  function hardwareFamilyFor(hardware, hardwareNames) {
    const value = String(hardware || "");
    const lowerValue = value.toLowerCase();
    const parents = (hardwareNames || []).filter(function (candidate) {
      const parent = String(candidate || "");
      if (!parent || parent === value) return false;
      const lowerParent = parent.toLowerCase();
      return lowerValue.startsWith(lowerParent + "_") ||
        lowerValue.startsWith(lowerParent + "-");
    }).sort(function (a, b) {
      return a.length - b.length || a.localeCompare(b);
    });
    return parents[0] || value;
  }

  function humanizeHardwareVariant(hardware, family) {
    const value = String(hardware || "");
    const parent = String(family || "");
    if (!parent || value === parent) {
      if (value === "heltec_v4") {
        return "Base / standard (V4.2 / V4.3 auto-detect)";
      }
      return "Base / standard";
    }

    const knownLabels = {
      "heltec_v4_3": "V4.3",
      "heltec_v4_3_expansionkit_tft": "V4.3 + expansion kit + TFT",
      "heltec_v4_3_tft": "V4.3 + TFT",
      "heltec_v4_expansionkit": "Expansion kit",
      "heltec_v4_expansionkit_tft": "Expansion kit + TFT",
      "heltec_v4_r8": "R8",
      "heltec_v4_r8_tft": "R8 + TFT",
      "heltec_v4_tft": "TFT",
      "wio-e5-mini": "Mini",
    };
    if (knownLabels[value]) return knownLabels[value];

    let suffix = value.slice(parent.length).replace(/^[_-]+/, "");
    const suffixLabels = {
      logging: "Logging hardware profile",
      without_display: "Without display",
      sdcard: "SD card",
      "096": "0.96-inch display",
      "096_rotated": "0.96-inch rotated display",
      Lite_non_shell: "Lite (no shell)",
    };
    if (suffixLabels[suffix]) return suffixLabels[suffix];
    suffix = humanizeHardware(suffix).replace(/\bTft\b/gi, "TFT")
      .replace(/\bWio\b/gi, "WIO");
    return suffix || humanizeHardware(value);
  }

  function canonicalAsset(files, installKind) {
    return (Array.isArray(files) ? files : []).filter(function (file) {
      return file.installKind === installKind;
    }).sort(function (a, b) {
      const byLength = a.name.length - b.name.length;
      return byLength || a.name.localeCompare(b.name);
    })[0] || null;
  }

  function resolveProfileAssets(profiles, installKind) {
    const resolved = [];
    (Array.isArray(profiles) ? profiles : []).forEach(function (profile) {
      const installKinds = installKind
        ? [installKind]
        : profile.installKinds || [];
      installKinds.forEach(function (kind) {
        const asset = canonicalAsset(profile.files, kind);
        if (asset) {
          resolved.push({
            profile: profile,
            asset: asset,
            installKind: kind,
          });
        }
      });
    });
    return resolved;
  }

  function shouldShowCandidateResults(profiles) {
    return Array.isArray(profiles) && profiles.length > 0 &&
      profiles.length <= CANDIDATE_RESULT_LIMIT;
  }

  function buildCatalog(releases, controlData, requestedFamilyTag) {
    const releaseSet = selectReleaseSet(releases, controlData, requestedFamilyTag);
    if (!releaseSet) {
      return { releaseSet: null, rows: [], profiles: [] };
    }
    const rows = flattenReleaseAssets(releaseSet);
    const firmwareRows = rows.map(function (row) {
      return parseFirmwareAsset(row, row.familyTag);
    }).filter(Boolean);
    const grouped = new Map();

    firmwareRows.forEach(function (file) {
      const key = file.familyTag + ":" + file.target;
      let profile = grouped.get(key);
      if (!profile) {
        profile = Object.assign(parseTargetProfile(file.target), {
          files: [],
          otaPackaged: false,
          releaseFamily: file.familyTag,
          t114Preview: file.t114Preview,
        });
        grouped.set(key, profile);
      }
      profile.files.push(file);
      profile.otaPackaged = profile.otaPackaged || file.otaPackaged;
    });

    const visibleProfiles = Array.from(grouped.values()).map(function (profile) {
      profile.ota = profile.explicitOta ||
        (profile.otaPackaged ? "lora-receiver" : "none");
      profile.installKinds = INSTALL_ORDER.filter(function (kind) {
        return Boolean(canonicalAsset(profile.files, kind));
      });
      profile.files.sort(function (a, b) {
        return a.name.localeCompare(b.name);
      });
      const exactMetadata = controlData && controlData.familyTag === profile.releaseFamily &&
        controlData.profiles && controlData.profiles[profile.target];
      if (exactMetadata) {
        profile.migrationPackage = migrationPackageForProfile(
          Object.assign({}, profile, { controls: exactMetadata }), controlData.partitionMigrations
        );
        if (profile.migrationPackage && profile.sourceHardware === "Station_G3_ESP32_logging") {
          profile.variant = "logging-identity";
        }
      }
      if (profile.t114Preview) {
        const metadata = controlsForRelease(controlData, profile.files[0].releaseTag);
        profile.controls = metadata && metadata.profiles[profile.target];
        profile.controlsSource = metadata && metadata.source;
        if (profile.controls) applyReleaseRuntimeCapabilities(profile, profile.controls);
      }
      return profile;
    }).filter(function (profile) {
      if (profile.t114Preview) {
        const metadata = controlsForRelease(controlData, profile.files[0].releaseTag);
        const hashesMatch = metadata && profile.files.every(function (file) {
          const hash = file.name.match(/-([0-9a-f]{8,40})\.(?:hex|uf2|zip)$/i);
          return hash && metadata.source.startsWith(hash[1].toLowerCase());
        });
        if (!hashesMatch || String(profile.hardware).toLowerCase() !== "heltec_t114" ||
            !profile.controls || profile.controls.platform !== "NRF52_PLATFORM" ||
            !(t114AutoDisplayProfile(profile) && profile.controls.displaySource === metadata.source ||
              profile.role === "kiss" && profile.controls.display === false)) return false;
      }
      return !isHiddenLegacyProfile(profile);
    });
    const profiles = omitLegacyObserverCompatibilityProfiles(
      applyMergedStandardUsbLoggingCapabilities(
        applyMergedRak4631RepeaterCapabilities(
          omitRakStorageProfilesWhenUnified(
            omitTransportsReplacedByFull(
              applyFullCompanionCapabilities(visibleProfiles)
            )
          )
        )
      )
    ).sort(function (a, b) {
      return a.target.localeCompare(b.target, undefined, {
        numeric: true,
        sensitivity: "base",
      });
    });

    const hardwareNames = Array.from(new Set(profiles.map(function (profile) {
      return profile.hardware;
    })));
    profiles.forEach(function (profile) {
      const metadata = profile.t114Preview ? controlsForRelease(controlData, profile.files[0].releaseTag) : controlData;
      if (metadata && metadata.familyTag === profile.releaseFamily &&
          metadata.profiles && metadata.profiles[profile.target]) {
        profile.controls = metadata.profiles[profile.target];
        profile.controlsSource = metadata.source;
        applyReleaseRuntimeCapabilities(profile, profile.controls);
        profile.migrationPackage = migrationPackageForProfile(
          profile, metadata.partitionMigrations
        );
        profile.migrationAssets = migrationAssetsForProfile(profile, rows);
        if (isFullCompanion(profile) && profile.controls.mqtt &&
            !Array.isArray(profile.controls.loggingModes)) {
          profile.loggingModes = ["none", "usb", "wifi", "both"];
        }
        if (profile.controls.rs232 && profile.role === "repeater" && profile.mode === "standard") {
          profile.connectionModes = ["standard", "rs232"];
        }
        if (profile.controls.espnowBridge &&
            ["repeater", "room"].includes(profile.role) && profile.mode === "standard") {
          profile.connectionModes = (profile.connectionModes || ["standard"]).concat("espnow");
        }
      }
      profile.hardwareFamily = hardwareFamilyFor(
        profile.hardware,
        hardwareNames
      );
    });

    // Use release-bound platform metadata, never a filename extension (UF2
    // is used by both nRF52 and RP2040). Legacy images may inherit the chip
    // family, but no runtime capabilities, from the same exact hardware.
    profiles.forEach(function (profile) {
      const platform = profile.controls && profile.controls.platform;
      profile.chipFamily = platform
        ? platform.replace(/_PLATFORM$/, "").toLowerCase() : "";
    });
    const knownChips = new Map();
    profiles.forEach(function (profile) {
      if (!profile.chipFamily) return;
      if (!knownChips.has(profile.hardware)) knownChips.set(profile.hardware, new Set());
      knownChips.get(profile.hardware).add(profile.chipFamily);
    });
    profiles.forEach(function (profile) {
      const chips = knownChips.get(profile.hardware);
      if (!profile.chipFamily) {
        profile.chipFamily = chips && chips.size === 1 ? Array.from(chips)[0] : "unknown";
      }
    });

    // Embedded compatibility images can be consolidated only after their
    // metadata proves the exact replacement; raw rows retain every download.
    const storageCandidates = omitRakStorageProfilesWhenUnified(
      omitTransportsReplacedByFull(profiles, true), true
    );
    const qualifiedProfiles = qualifyL1OneWattStoragePairs(storageCandidates);
    return {
      releaseSet: releaseSet,
      unavailableL1OneWattProfiles: storageCandidates.length - qualifiedProfiles.length,
      rows: firmwareRows.filter(function (file) {
        return !file.t114Preview || profiles.some(function (profile) {
          return profile.t114Preview && profile.files.includes(file);
        });
      }),
      // Recommendation filters retain original files and target identities in
      // the raw catalog, including when a qualified successor replaces them.
      profiles: omitConsolidatedProfiles(omitT114DisplayDuplicates(omitReplacedQspiProfiles(omitStationG3SlotDuplicates(qualifiedProfiles)))),
    };
  }

  function profileMatches(profile, filters, fields) {
    const wantedFields = fields || FILTER_FIELDS;
    return wantedFields.every(function (field) {
      const value = filters && filters[field];
      return !value || profileFieldValues(profile, field).includes(value);
    });
  }

  function profileFieldValues(profile, field) {
    if (field === "mode" && Array.isArray(profile.connectionModes)) {
      return profile.connectionModes;
    }
    if (field === "logging" && Array.isArray(profile.loggingModes)) {
      return profile.loggingModes;
    }
    return profile[field] ? [profile[field]] : [];
  }

  function profileMatchesFacets(profile, filters, ignoredField) {
    const ignoredFields = new Set(
      Array.isArray(ignoredField) ? ignoredField : [ignoredField]
    );
    return FACET_FIELDS.every(function (field) {
      if (ignoredFields.has(field)) return true;
      const value = filters && filters[field];
      if (!value) return true;
      if (field === "install") {
        return profile.installKinds.includes(value);
      }
      return profileFieldValues(profile, field).includes(value);
    });
  }

  function facetValues(profiles, filters, field, additionallyIgnoredFields) {
    const ignoredFields = [field].concat(additionallyIgnoredFields || []);
    const compatible = (profiles || []).filter(function (profile) {
      return profileMatchesFacets(profile, filters, ignoredFields);
    });
    const values = field === "install"
      ? compatible.flatMap(function (profile) {
        return profile.installKinds;
      })
      : compatible.flatMap(function (profile) {
        return profileFieldValues(profile, field);
      });
    return Array.from(new Set(values.filter(Boolean)));
  }

  function uniqueValues(profiles, field) {
    return Array.from(new Set((profiles || []).flatMap(function (profile) {
      return profileFieldValues(profile, field);
    }).filter(Boolean)));
  }

  function preferredSensorPolicy(role) {
    return role === "repeater" || role === "room" ? "reduced" : "full";
  }

  // sensorProfile is assigned only after verifying the LoRa OTA receiver
  // and release source. Ordinary Standard builds are not Reduced images.
  function preferredProfile(profile) {
    return profile.sensorProfile
      ? profile.sensorProfile === preferredSensorPolicy(profile.role)
      : profile.feature === "full";
  }

  function profileOrder(profile) {
    // Keep application-only downloads first, then use the same role
    // preference inside the separate bootloader packages.
    return (profile.embeddedBootloader ? 2 : 0) + (preferredProfile(profile) ? 0 : 1);
  }

  function explicitSensorAlternative(profiles, filters) {
    return Boolean(filters && (filters.feature ||
      /(?:^|-)no-external-sensors(?:-|$)/.test(filters.variant || "")) &&
      (profiles || []).some(function (profile) {
        return profile.sensorProfile && !preferredProfile(profile) && profileMatchesFacets(profile, filters);
      }));
  }

  function optionalRoomEthernet(profile) {
    return profile.hardware === "RAK_4631" && profile.role === "room" &&
      /^RAK_4631_room_server_lora_ota_no_external_sensors-(full|reduced)$/.test(
        targetWithoutBootloader(profile.target)) &&
      profile.sensorProfile && releaseBoundControl(profile, "roomEthernet") &&
      profile.controls.roomEthernetSource === profile.controlsSource;
  }

  // Limit the normal RAK menu to a proven application pair. Keep every
  // published target in the catalog for exact links, search and OTA updates.
  function rakSensorSelection(profiles, filters) {
    const board = filters.hardware || filters.hardwareFamily;
    const role = filters.role;
    if (!["RAK_3401", "RAK_4631"].includes(board) ||
        !["repeater", "room", "sensor"].includes(role)) return null;
    const base = board + (role === "repeater" ? "_repeater_unified_lora_ota"
      : role === "room" ? "_room_server_lora_ota_no_external_sensors"
      : "_sensor_lora_ota_no_external_sensors");
    const scoped = profiles.filter(profile => profile.hardware === board && profile.role === role);
    const preferred = preferredSensorPolicy(role);
    const policies = preferred === "reduced" ? ["reduced", "full"] : ["full", "reduced"];
    const primary = policies.map(policy => scoped.find(profile =>
      profile.target === base + "-" + policy && profile.sensorProfile === policy &&
      !profile.embeddedBootloader && profile.controls &&
      /^[0-9a-f]{40}$/i.test(profile.controlsSource || "") &&
      profile.controls.sensorProfileSource === profile.controlsSource &&
      (role !== "repeater" || adaptiveRakStorageProfile(profile))));
    if (!primary.every(Boolean) || primary[0].releaseFamily !== primary[1].releaseFamily ||
        primary[0].controlsSource !== primary[1].controlsSource) return null;
    // Never reinterpret a link to a different package as a Unified update.
    const matches = profile => profileMatchesFacets(profile, filters);
    return {
      // A partial saved filter (e.g. just LoRa OTA) is not a third image.
      choices: primary.filter(profile => profileMatchesFacets(profile, filters, PROFILE_FIELDS))
        .map(profile => ({
          value: firmwareProfileValue(profile),
          label: profile.sensorProfile === "full" ? "Full" : "Reduced",
          recommended: profile.sensorProfile === preferred,
        })),
      profiles: profiles.filter(profile => profile.hardware !== board || profile.role !== role ||
        primary.includes(profile)),
      hasAlternatives: scoped.length > primary.length,
      roomEthernet: primary.every(optionalRoomEthernet),
      explicitAlternative: !primary.some(matches) && scoped.some(matches),
    };
  }

  function recommendedProfiles(profiles, filters, showBoth) {
    if (showBoth || explicitSensorAlternative(profiles, filters)) return profiles || [];
    const preferred = new Map((profiles || []).filter(function (profile) {
      return profile.sensorProfile && preferredProfile(profile) && profile.controls &&
        /^[0-9a-f]{40}$/.test(profile.controls.sensorProfileSource || "");
    }).map(function (profile) { return [profile.releaseFamily + ":" + profile.target, profile]; }));
    return (profiles || []).filter(function (profile) {
      if (!profile.sensorProfile || preferredProfile(profile)) return true;
      const target = profile.target.replace(/-(full|reduced)$/, "-" + preferredSensorPolicy(profile.role));
      const alternative = preferred.get(profile.releaseFamily + ":" + target);
      // Never hide a lone build or a different install route.
      return !alternative || alternative.controls.sensorProfileSource !== profile.controls.sensorProfileSource ||
        !profile.installKinds.every(kind => alternative.installKinds.includes(kind));
    });
  }

  // Keep the original URL facets, but select the correlated firmware
  // capabilities together so OTA and its sensor/storage tradeoff take one click.
  function firmwareProfileValue(filters) {
    if (!PROFILE_FIELDS.some(function (field) { return filters[field]; })) return "";
    return JSON.stringify(PROFILE_FIELDS.map(function (field) {
      return filters[field] || "";
    }));
  }

  function firmwareProfileFilters(value) {
    let values;
    try {
      values = value ? JSON.parse(value) : ["", "", ""];
    } catch (error) {
      return null;
    }
    if (!Array.isArray(values) || values.length !== PROFILE_FIELDS.length ||
        !values.every(function (entry) { return typeof entry === "string"; })) return null;
    const filters = {};
    PROFILE_FIELDS.forEach(function (field, index) { filters[field] = values[index]; });
    return filters;
  }

  function firmwareProfileLabel(profile) {
    if (profile.sensorProfile) {
      const label = (profile.sensorProfile === "full" ? "Full supported sensors" : "Reduced sensors") + " + LoRa OTA";
      let variant = variantWithoutSensorMarker(profile.variant);
      const embedded = profile.embeddedBootloader;
      if (embedded) {
        variant = variant.replace(new RegExp("(?:^|-)with-bootloader-" +
          escapeRegExp(embedded.release.replace(/\./g, "-")) + "(?=-|$)"), "")
          .replace(/^-+|-+$/g, "") || "default";
      }
      return label + (variant !== "default" ? " - " + humanizeVariant(variant, profile.hardware) : "") +
        (embedded ? " + OTAFIX " + embedded.release + " bootloader included" +
          (embedded.hardware_tested === false ? " (not hardware tested)" : "") : "");
    }
    const parts = [];
    if (profile.feature === "full") parts.push("Full");
    else if (profile.feature === "standard" && profile.ota !== "lora-receiver") {
      parts.push("Standard");
    }
    if (profile.ota) parts.push(profile.ota === "lora-source"
      ? "LoRa OTA source only" : labelFor("ota", profile.ota));
    if (profile.variant && profile.variant !== "default") {
      parts.push(humanizeVariant(profile.variant).replace(
        "Reduced optional environmental/ranging drivers", "Reduced optional sensors"
      ));
    }
    if (!PROFILE_FIELDS.every(function (field) { return profile[field]; })) {
      parts.push("other profile choices open");
    }
    return parts.join(" - ");
  }

  function firmwareProfileChoices(profiles, filters) {
    const compatible = (profiles || []).filter(function (profile) {
      return profileMatchesFacets(profile, filters, PROFILE_FIELDS);
    });
    const choices = new Map();
    compatible.forEach(function (profile) {
      const value = firmwareProfileValue(profile);
      const order = filters.role ? profileOrder(profile) : Number(profile.feature !== "full");
      if (!choices.has(value)) choices.set(value, {
        value: value,
        label: firmwareProfileLabel(profile),
        filters: firmwareProfileFilters(value),
        order: order,
        recommended: Boolean(filters.role && order === 0),
      });
    });
    // Older share links can specify just OTA, feature or variant. Reflect
    // that constraint visibly until the operator chooses a complete profile.
    const selected = firmwareProfileValue(filters);
    if (selected && !choices.has(selected) && compatible.some(function (profile) {
      return profileMatches(profile, filters, PROFILE_FIELDS);
    })) choices.set(selected, {
      value: selected,
      label: firmwareProfileLabel(filters),
      filters: firmwareProfileFilters(selected),
      order: 4,
    });
    return Array.from(choices.values()).sort(function (a, b) {
      return a.order - b.order || a.label.localeCompare(b.label, undefined, { numeric: true });
    });
  }

  // Count compiled builds, not files: merged and app-only downloads can belong
  // to the same build, but still require different installation instructions.
  function selectionProgress(profiles, filters) {
    const count = (profiles || []).filter(function (profile) {
      return profileMatchesFacets(profile, filters);
    }).length;
    return {
      count: count,
      state: count === 1 ? "single" : count ? "multiple" : "empty",
      title: count === 1 ? "1 firmware build left" : count ? count + " firmware builds remain"
        : "No matching firmware builds",
      note: count === 1
        ? filters && filters.install ? "Confirm your board and install choice."
          : "Choose an install operation."
        : count ? "Choose options to narrow the results."
          : "Change or clear choices to see available builds.",
    };
  }

  function choicesUseSameFirmware(profiles, filters, field, options) {
    // Never equate install operations, even when they belong to one build.
    if (!["hardware", "role", "logging", "mode", "firmwareProfile"].includes(field)) {
      return false;
    }
    const ignored = field === "firmwareProfile" ? PROFILE_FIELDS : field;
    const compatible = (profiles || []).filter(function (profile) {
      return profileMatchesFacets(profile, filters, ignored);
    });
    const choices = (options || []).filter(function (option) { return option.value; });
    if (!compatible.length || !choices.length) return false;
    // Ignore the current choice before comparing alternatives. Having one
    // result now does not imply that another button would keep the same build.
    return choices.every(function (option) {
      const choice = field === "firmwareProfile" ? firmwareProfileFilters(option.value)
        : { [field]: option.value };
      if (!choice) return false;
      const selection = Object.assign({}, filters, choice);
      return compatible.every(function (profile) {
        return profileMatchesFacets(profile, selection);
      });
    });
  }

  function selectionRequirements(profiles, filters) {
    const chosen = filters || {};
    const hiddenFields = [];
    let installKind = chosen.install || "";
    // Board and role are deliberate choices. Once known, do not ask for
    // settings that leave every compatible build unchanged.
    if (chosen.hardware && chosen.role) {
      const context = Object.assign({}, chosen);
      // Classify against board/role, not mutually narrowing settings. A real
      // alternative must stay visible so a selected filter can be cleared.
      ["logging", "mode"].concat(PROFILE_FIELDS).forEach(function (field) {
        delete context[field];
      });
      const boardContext = Object.assign({}, context);
      delete boardContext.install;
      const boardProfiles = (profiles || []).filter(function (profile) {
        return profileMatchesFacets(profile, boardContext);
      });
      function supportsSelection(field) {
        const selection = field === "firmwareProfile"
          ? PROFILE_FIELDS.reduce(function (parts, part) {
            if (chosen[part]) parts[part] = chosen[part];
            return parts;
          }, {}) : chosen[field] ? { [field]: chosen[field] } : {};
        return boardProfiles.some(function (profile) {
          return profileMatchesFacets(profile, selection);
        });
      }
      // Invalid old links need a visible Any control. Do not conceal their
      // requested value or replace it with another install format.
      if (!supportsSelection("install")) delete context.install;
      ["logging", "firmwareProfile", "mode"].forEach(function (field) {
        const options = field === "firmwareProfile"
          ? firmwareProfileChoices(profiles, context)
          : facetValues(profiles, context, field).map(function (value) {
            return { value: value };
          });
        if (supportsSelection(field) &&
            choicesUseSameFirmware(profiles, context, field, options)) {
          hiddenFields.push(field);
        }
      });
      const installs = facetValues(profiles, context, "install");
      if (installs.length === 1 && supportsSelection("install")) {
        hiddenFields.push("install");
        installKind = installs[0];
      }
    }
    return {
      hiddenFields: hiddenFields,
      installKind: installKind,
      missingFields: CHOICE_FIELDS.filter(function (field) {
        if (field === "chipFamily" || hiddenFields.includes(field)) return false;
        if (field === "firmwareProfile") return !PROFILE_FIELDS.every(function (part) {
          return chosen[part];
        });
        return !chosen[field];
      }),
    };
  }

  function selectionUrl(url, filters, automaticChipFamily) {
    const result = new URL(url);
    result.searchParams.delete("s");
    FACET_FIELDS.forEach(function (field) {
      result.searchParams.delete(field);
      if (filters[field]) result.searchParams.set(field, filters[field]);
    });
    result.searchParams.delete("chipAuto");
    if (filters.hardwareFamily || filters.hardware) {
      result.searchParams.set("chipAuto", automaticChipFamily ? "1" : "0");
    }
    return result.href;
  }

  function shortSelectionUrl(url, filters, automaticChipFamily) {
    const result = new URL(url);
    FACET_FIELDS.concat(["chipAuto", "s"]).forEach(function (field) {
      result.searchParams.delete(field);
    });
    const parts = ["1"];
    Object.keys(SHORT_SELECTION_FIELDS).forEach(function (key) {
      const field = SHORT_SELECTION_FIELDS[key];
      const value = filters[field];
      if (!value || (field === "chipFamily" && automaticChipFamily) ||
          (field === "hardwareFamily" && value === filters.hardware)) return;
      // Dots delimit fields; escape them even though encodeURIComponent does not.
      parts.push(key + encodeURIComponent(value).replace(/\./g, "%2E"));
    });
    if ((filters.hardwareFamily || filters.hardware) && !automaticChipFamily) {
      parts.push("a0");
    }
    if (parts.length > 1) result.searchParams.set("s", parts.join("."));
    return result.href;
  }

  function shortSelectionParams(params) {
    const parts = params.get("s").split(".");
    const result = new URLSearchParams();
    if (params.getAll("s").length !== 1 || parts.shift() !== "1" || !parts.length) {
      throw new Error("unsupported or incomplete short picker link");
    }
    const seen = new Set();
    parts.forEach(function (part) {
      const key = part.charAt(0);
      if (seen.has(key) || (key !== "a" &&
          !Object.prototype.hasOwnProperty.call(SHORT_SELECTION_FIELDS, key))) {
        throw new Error("duplicate or unknown short picker field");
      }
      seen.add(key);
      const value = decodeURIComponent(part.slice(1));
      if (!value || (key === "a" && value !== "0" && value !== "1")) {
        throw new Error("invalid short picker field");
      }
      result.set(key === "a" ? "chipAuto" : SHORT_SELECTION_FIELDS[key], value);
    });
    return result;
  }

  function selectionFromUrl(url, profiles) {
    let params = new URL(url).searchParams;
    if (params.has("s")) {
      try {
        // The versioned selection is authoritative over any legacy fields.
        params = shortSelectionParams(params);
      } catch (error) {
        return { filters: {}, automaticChipFamily: false,
          unavailable: ["short link: " + error.message] };
      }
    }
    const requested = {};
    const filters = {};
    const unavailable = [];
    FACET_FIELDS.forEach(function (field) {
      requested[field] = params.get(field) || "";
    });
    [
      ...RADIO_DETECT_FAMILIES.flatMap(function (family) {
        return family[1].map(function (hardware) {
          return [hardware, family[0], function (profile) {
            return autoRadioProfile(profile) &&
              (!/_superIO$/i.test(hardware) || isFullCompanion(profile) && optionalAutoDisplayProfile(profile));
          }];
        });
      }),
      ...["heltec_v4_3", "heltec_v4_tft", "heltec_v4_3_tft", "heltec_v4_expansionkit",
        "heltec_v4_expansionkit_tft", "heltec_v4_3_expansionkit_tft"].map(function (hardware) {
        return [hardware, "heltec_v4", unifiedV4DisplayProfile];
      }),
      ["heltec_rc32_without_display", "heltec_rc32", function (profile) { return optionalAutoDisplayProfile(profile); }],
      ["heltec_v4_expansionkit", "heltec_v4", function (profile) { return ["repeater", "room"].includes(profile.role) && releaseBoundControl(profile, "oledExpansionCompatible"); }],
      ["heltec_v4_r8_tft_portrait", "heltec_v4_r8_tft", function (profile) { return ["repeater", "room"].includes(profile.role) && releaseBoundControl(profile, "displayRotation"); }],
      ["heltec_v4_expansionkit_tft", "heltec_v4_tft", function (profile) { return profile.target === "heltec_v4_tft_companion_radio_full_femon" && releaseBoundControl(profile, "tftExpansionCompatible"); }],
      ["heltec_v4_3_expansionkit_tft", "heltec_v4_tft", function (profile) { return profile.target === "heltec_v4_tft_companion_radio_full_femon" && releaseBoundControl(profile, "tftExpansionCompatible"); }],
      ["muzi_base_uno_superIO", "muzi_base_uno", function (profile) { return isFullCompanion(profile) && optionalAutoDisplayProfile(profile); }],
      ["muzi_base_duo_superIO", "muzi_base_duo", function (profile) { return isFullCompanion(profile) && optionalAutoDisplayProfile(profile); }],
      ["LilyGo_T-Echo-Lite_non_shell", "LilyGo_T-Echo-Lite", function (profile) { return isFullCompanion(profile) && optionalAutoDisplayProfile(profile); }],
      ["WioTrackerL1Eink", "WioTrackerL1", function (profile) { return unifiedWioL1DisplayProfile(profile) ||
        profile.target === "WioTrackerL1_kiss_modem" && releaseBoundControl(profile, "headlessWioL1Kiss"); }],
      ["heltec_v4_r8_tft", "heltec_v4_r8", function (profile) { return profile.target === "heltec_v4_r8_kiss_modem" &&
        releaseBoundControl(profile, "headlessR8Kiss"); }],
    ].forEach(function (alias) {
      if (!profiles.some(function (profile) { return profile.hardware === alias[0] && (!requested.role || profile.role === requested.role); }) &&
          profiles.some(function (profile) { return profile.hardware === alias[1] && alias[2](profile) && (!requested.role || profile.role === requested.role); })) {
        ["hardware", "hardwareFamily"].forEach(function (field) {
          if (requested[field] === alias[0]) requested[field] = alias[1];
        });
      }
    });
    if (requested.hardware === "PicoW" && requested.variant === "radio" && profiles.some(combinedPicoCompanion)) {
      requested.variant = "default";
    }
    // Preserve links to the same embedded image after correcting its label.
    // A former generic Ethernet link is unambiguous only with Ethernet mode.
    if (/^RAK_(?:3401|4631)$/.test(requested.hardware || "") && requested.role === "repeater") {
      const variant = /^unified-with-bootloader-\d+-\d+-\d+$/.test(requested.variant || "")
        ? requested.variant.replace(/^unified-/, "")
        : requested.hardware === "RAK_4631" && requested.mode === "ethernet" &&
          /^with-bootloader-\d+-\d+-\d+$/.test(requested.variant || "")
          ? "ethernet-" + requested.variant : "";
      if (variant && profiles.some(function (profile) {
        return profile.embeddedBootloader &&
          profileMatchesFacets(profile, Object.assign({}, requested, { variant: variant }));
      })) requested.variant = variant;
    }
    if (!profiles.some(function (profile) {
      return String(profile.hardware).toLowerCase() === "heltec_t114_without_display" &&
        (!requested.role || profile.role === requested.role);
    }) && profiles.some(function (profile) {
      return String(profile.hardware).toLowerCase() === "heltec_t114" && t114AutoDisplayProfile(profile) &&
        (!requested.role || profile.role === requested.role);
    })) {
      ["hardware", "hardwareFamily"].forEach(function (field) {
        if (String(requested[field]).toLowerCase() === "heltec_t114_without_display") requested[field] = "Heltec_t114";
      });
    }
    if (!profiles.some(function (profile) {
          return profile.hardware === "Station_G3_ESP32_r2" &&
            (!requested.role || profile.role === requested.role);
        }) &&
        profiles.some(function (profile) {
          return profile.hardware === "Station_G3_ESP32" && stationG3SharedSlotProfile(profile) &&
            (!requested.role || profile.role === requested.role);
        })) {
      ["hardware", "hardwareFamily"].forEach(function (field) {
        if (requested[field] === "Station_G3_ESP32_r2") requested[field] = "Station_G3_ESP32";
      });
    }
    // Handwritten links may specify just the exact hardware variant.
    if (requested.hardware && !requested.hardwareFamily) {
      const profile = profiles.find(function (item) {
        return item.hardware === requested.hardware;
      });
      if (profile) requested.hardwareFamily = profile.hardwareFamily;
    }
    const automaticChipFamily = params.get("chipAuto") === "1" ||
      (params.get("chipAuto") !== "0" && !requested.chipFamily &&
        Boolean(requested.hardwareFamily || requested.hardware));
    if (automaticChipFamily) requested.chipFamily = "";
    // Validate in picker order so a stale variant cannot discard valid hardware.
    FACET_FIELDS.forEach(function (field) {
      const value = requested[field];
      if (!value) return;
      if ((field !== "hardware" || filters.hardwareFamily) &&
          facetValues(profiles, filters, field).includes(value)) {
        filters[field] = value;
      } else {
        unavailable.push(field + "=" + value);
      }
    });
    return { filters: filters, automaticChipFamily: automaticChipFamily, unavailable: unavailable };
  }

  function humanizeHardware(value) {
    return String(value || "").replace(/_/g, " ").replace(/\s+/g, " ").trim();
  }

  function humanizeVariant(value, hardware) {
    if (!value || value === "default") return "Default";
    if (value === "external-qspi") return "External QSPI";
    if (value === "storage-unverified") return "Storage unverified";
    if (value === "rs232-bridge") return "RS-232 bridge";
    if (value === "mqtt-observer") return "Wi-Fi MQTT observer";
    if (value === "observer-identity") return "Observer OTA identity";
    if (value === "logging-identity") return "Logging OTA identity";
    const tokenLabels = {
      ps: "Power save",
      rx: "RX",
      femon: "FEM on",
      femoff: "FEM off",
      serial1: "Serial 1",
      serial2: "Serial 2",
      gps: "GPS",
      sim: "SIM",
      rak15001: "RAK15001",
      rak13302: value.includes("w25q16") ? "RAK13302 +" : "RAK13302",
      w25q16: "External storage board (W25Q16)",
      qspi: "QSPI",
      lora: "LoRa",
      ota: "OTA",
    };
    const tokens = value.split("-");
    const labels = [];
    for (let index = 0; index < tokens.length; index += 1) {
      if (
        tokens[index] === "no" &&
        tokens[index + 1] === "external" &&
        tokens[index + 2] === "sensors"
      ) {
        // The legacy target token is an OTA identity, not a literal statement
        // that the I2C bus and every external peripheral have been removed.
        labels.push(/^RAK_(3401|4631)$/i.test(hardware || "")
          ? "Internal storage (no external storage board)"
          : "Reduced optional environmental/ranging drivers");
        index += 2;
        continue;
      }
      const token = tokens[index];
      labels.push(
        tokenLabels[token] ||
        token.charAt(0).toUpperCase() + token.slice(1)
      );
    }
    return labels.join(" ");
  }

  function labelFor(field, value, hardware) {
    if (field === "chipFamily") return CHIP_FAMILY_LABELS[value] || value;
    if (field === "hardwareFamily") return humanizeHardware(value);
    if (field === "hardware") return humanizeHardware(value);
    if (field === "role") return ROLE_LABELS[value] || value;
    if (field === "logging") return LOGGING_LABELS[value] || value;
    if (field === "ota") return OTA_LABELS[value] || value;
    if (field === "mode") return MODE_LABELS[value] || value;
    if (field === "feature") return FEATURE_LABELS[value] || value;
    if (field === "variant") return humanizeVariant(value, hardware);
    if (field === "install") return INSTALL_LABELS[value] || value;
    return value;
  }

  function formatBytes(value) {
    const size = Number(value) || 0;
    if (size >= 1024 * 1024) {
      return (size / (1024 * 1024)).toFixed(2) + " MiB";
    }
    if (size >= 1024) return (size / 1024).toFixed(1) + " KiB";
    return size + " bytes";
  }

  function createElement(tag, text) {
    const element = document.createElement(tag);
    if (text != null) element.textContent = text;
    return element;
  }

  function renderRadioChoices(container, options, selected, name, field) {
    container.replaceChildren();
    const singleRecommendation = options.filter(option => option.recommended).length === 1;
    options.forEach(function (option) {
      const label = createElement("label");
      label.className = "firmware-picker-radio-option";
      const input = createElement("input");
      input.type = "radio";
      input.name = name;
      input.value = option.value;
      if (field) input.dataset.choiceField = field;
      input.checked = selected === option.value;
      label.appendChild(input);
      label.appendChild(createElement("span", option.label +
        (singleRecommendation && option.recommended ? " (recommended)" : "")));
      container.appendChild(label);
    });
  }

  function optionSort(field, a, b) {
    const roleOrder = ["companion", "repeater", "room", "sensor",
      "partition-expander", "terminal", "kiss", "other"];
    const loggingOrder = ["none", "usb", "wifi", "both"];
    const otaOrder = ["none", "lora-receiver", "lora-source"];
    const featureOrder = ["standard", "full"];
    const modeOrder = ["standard", "full", "ble", "usb", "wifi", "serial", "ethernet", "espnow", "rs232"];
    const orders = {
      role: roleOrder,
      logging: loggingOrder,
      ota: otaOrder,
      feature: featureOrder,
      mode: modeOrder,
      install: INSTALL_ORDER,
    };
    const order = orders[field];
    if (order) {
      const left = order.indexOf(a);
      const right = order.indexOf(b);
      if (left !== right) return left - right;
    }
    return labelFor(field, a).localeCompare(labelFor(field, b), undefined, {
      numeric: true,
      sensitivity: "base",
    });
  }

  function needsUsbLoggingSleepWorkaround(profile) {
    return profile.chipFamily === "esp32" &&
      profile.releaseFamily === "v1.17.1.5-halo-keymind-cascade-dev-26303793";
  }

  function supportsRadioProfileCommands(profile) {
    if (!profile.controls || profile.controls.primaryEspnow) return false;
    const version = String(profile.releaseFamily || "").match(
      /^v(\d+)\.(\d+)\.(\d+)\.(\d+)-halo-keymind-cascade-dev-/);
    if (!version) return false;
    const firstSupported = [1, 17, 1, 6];
    return version.slice(1).reduce(function (comparison, part, index) {
      return comparison || Number(part) - firstSupported[index];
    }, 0) >= 0;
  }

  function isExpandedEsp32Infrastructure(profile) {
    return profile && profile.controls &&
      profile.controls.platform === "ESP32_PLATFORM" &&
      ["repeater", "room", "sensor"].includes(profile.role) &&
      /-full-(?:logging|usb-wifi)$/i.test(profile.target);
  }

  function migrationReleaseUrl(profile, asset) {
    if (!isExpandedEsp32Infrastructure(profile) ||
        !profile.releaseFamily || !asset || !asset.releaseUrl) return "";
    const url = asset.releaseUrl.replace(
      /\/releases\/tag\/[^/]+$/,
      "/releases/tag/utility-" + encodeURIComponent(profile.releaseFamily)
    );
    return url !== asset.releaseUrl && isSafeGithubUrl(url) ? url : "";
  }

  function migrationPackageForProfile(profile, lookup) {
    if (!isExpandedEsp32Infrastructure(profile) || !lookup) return "";
    const target = profile.target.replace(/-full-(?:logging|usb-wifi)$/i, "");
    // A bridge is bound to the exact Full target and bytes. In particular, an
    // observer-named image must not borrow its non-observer counterpart.
    const packageName = Object.prototype.hasOwnProperty.call(lookup, target)
      ? lookup[target] : "";
    return typeof packageName === "string" && /^[a-z0-9]+(?:-[a-z0-9]+)*$/.test(packageName)
      ? packageName : "";
  }

  function migrationAssetsForProfile(profile, rows) {
    if (!profile.migrationPackage) return null;
    const full = canonicalAsset(profile.files, "bin");
    const expectedFull = profile.target + "-" +
      (full && full.otaPackaged ? "ota-" : "") + profile.releaseFamily + ".bin";
    // Migration metadata is bound to the Full image built for this exact
    // release. A corrected image with a different source suffix needs its own
    // migration release; matching only the visible board name is not enough.
    if (!full || full.name !== expectedFull || !full.releaseUrl ||
        full.url !== full.releaseUrl.replace("/releases/tag/", "/releases/download/") +
          "/" + encodeURIComponent(full.name)) return null;
    const releaseUrl = migrationReleaseUrl(profile, full);
    if (!releaseUrl) return null;
    const prefix = profile.migrationPackage + "-" + profile.releaseFamily + "-";
    const releaseTag = "utility-" + profile.releaseFamily;
    function named(name) {
      return rows.filter(function (row) {
        return row.name === name && row.releaseTag === releaseTag;
      });
    }
    function exact(suffix) {
      const name = prefix + suffix;
      const url = releaseUrl.replace("/releases/tag/", "/releases/download/") +
        "/" + encodeURIComponent(name);
      const matches = named(name);
      return matches.length === 1 && matches[0].releaseUrl === releaseUrl &&
        matches[0].url === url ? matches[0] : null;
    }
    // The release manifest is published with the image pair. Its absence or
    // an ambiguous location means this release upload is incomplete.
    if (!exact("migration.json")) return null;
    // If an expander was published, never mix it with an older separate
    // bridge. Duplicate, misdirected and missing assets remain unavailable.
    const combined = named(prefix + "expander.bin").length > 0 ||
      named(prefix + "expander.mota").length > 0;
    return {
      combined: combined,
      wifi: exact(combined ? "expander.bin" : "wifi-bridge.bin"),
      lora: exact(combined ? "expander.mota" : "lora-bridge.mota"),
    };
  }

  function migrationLinks(profile, asset) {
    if (!migrationReleaseUrl(profile, asset)) return [];
    const images = profile.migrationAssets;
    if (!images) return [];
    return [
      images.wifi && { url: images.wifi.url, label: "Download expansion for Wi-Fi (.bin)" },
      images.lora && { url: images.lora.url, label: "Download expansion for LoRa (.mota)" },
    ].filter(Boolean);
  }

  function boardNotes(profile) {
    if (!profile || typeof profile.target !== "string") return [];
    const identity = parseTargetProfile(profile.target);
    // Match the exact result, not its broad hardware-family filter. A TFT,
    // legacy UART or different role must not inherit another image's claims.
    if (identity.hardware !== profile.hardware || identity.role !== profile.role) return [];
    const target = targetWithoutBootloader(profile.target);
    const info = profile.controls || {};
    const notes = [];
    const moduleHardware = String(profile && profile.hardware || "").toLowerCase();
    if (/(?:m33s|_33dbm|solarxiao_33s)/.test(moduleHardware)) {
      const drive = /^ikoka_(?:nano|stick)_nrf_33dbm$/.test(moduleHardware) ? "9" : "8";
      notes.push("M33S amplifier profile: " + drive + " dBm maximum chip drive, not RF output. Match the fitted module; ordinary 22 dBm or M30S firmware is unsuitable.");
    }
    if (moduleHardware.includes("400m33s")) {
      notes.push("E22-400M33S / SX1268: starts at 433 MHz. The USA 900 MHz preset is incompatible; keep the matching low-band module and application identity.");
    }
    if (autoRadioProfile(profile)) {
      notes.push("This image detects the fitted radio at startup. Choose the board and role; a separate radio-chip image is unnecessary.");
      notes.push(profile.hardware === "muzi_base"
        ? "The detected radio selects the correct IRQ, oscillator voltage and RF switching. RX power saving is available with either fitted radio."
        : "LoRa RX power saving is available when an SX1262 is fitted; the running firmware checks the detected chip.");
      notes.push("Older chip-specific LoRa OTA identities remain distinct. Use their exact update target, or install this shared image locally over USB.");
    }
    if (combinedPicoCompanion(profile)) {
      notes.push("This Companion image includes USB, Bluetooth LE and WiFi together. Separate transport firmware is unnecessary; this image does not add a wireless firmware updater.");
    }
    if (unifiedV4DisplayProfile(profile)) {
      notes.push("One ordinary Heltec V4 image supports V4.2/V4.3 with OLED, the stock touch TFT kit, or no screen. The saved display.type setting selects auto, oled, tft or off; board reports the detected revision and active display. R8 uses its separate hardware image.");
      notes.push("When changing from a legacy TFT or expansion-kit target, use a local USB installation or a supported WiFi application update. Their LoRa OTA target IDs remain distinct; never force a different target's LoRa OTA package.");
    }
    if (unifiedWioL1DisplayProfile(profile)) {
      notes.push("One Wio L1 Full Companion supports the OLED, e-paper and headless models, including Lite and Pro. The screen is detected at startup; the 1W model uses separate firmware.");
      notes.push("E-paper keeps its screen visible for 15 minutes by default. Saved display timeout settings take precedence. Older e-paper LoRa OTA identities remain distinct; use USB to change to this combined target.");
    }
    if (releaseBoundControl(profile, "headlessR8Kiss") || releaseBoundControl(profile, "headlessWioL1Kiss")) {
      notes.push("This KISS modem supports either display version of this board and leaves the display off. Historical display-specific OTA identities remain separate.");
    }
    if (releaseBoundControl(profile, "oledExpansionCompatible")) {
      notes.push("The same OLED firmware supports the base Heltec V4 and its OLED expansion kit. Existing expansion-kit OTA identities still require their exact historical update or a local USB migration.");
    }
    if (releaseBoundControl(profile, "tftExpansionCompatible")) {
      notes.push("This Full Companion supports the matching Heltec V4 TFT base and TFT expansion kit. Keep your saved settings; changing an older expansion-kit target to this canonical target requires local USB installation.");
    }
    if (releaseBoundControl(profile, "displayRotation")) {
      notes.push("Portrait and landscape use the same firmware. Choose display.rotation at runtime; the stock expansion kit has no orientation sensor.");
    }
    if (t114AutoDisplayProfile(profile)) {
      notes.push("One T114 image detects the supported ST7789 screen at startup and also runs without a screen.");
      notes.push("Switching from an older without_display image requires a local USB update; do not use a different target's LoRa OTA package. Keep your existing identity and settings; no erase is required.");
    }
    if (optionalAutoDisplayProfile(profile)) {
      notes.push("This image detects the manufacturer's optional screen at startup and also runs without that screen. Power the board off before attaching or removing the display.");
    }
    if (identity.hardware === "Station_G3_ESP32" && stationG3SharedSlotProfile(profile)) {
      notes.push("Automatically selects physical radio slot 1 or 2. Use this same image for either slot.");
    }
    if (optionalRoomEthernet(profile)) {
      notes.push("The RAK13800 Ethernet module is optional and starts off on a fresh installation. Keep the exact Ethernet Room package for LoRa updates of nodes already running that target.");
    }
    const rak = /^RAK_(3401|4631)_repeater_unified_lora_ota(?:-(?:full|reduced)(?:-ota)?)?$/i.exec(target);
    const lora = info.updateRequirements && info.updateRequirements.lora;
    if (info.platform === "NRF52_PLATFORM" && profile.ota === "lora-receiver" &&
        lora && lora.storage === "external_qspi") {
      if (moduleHardware === "thinknode_m8") {
        notes.push("Use USB to install the M8 application. LoRa installation needs a valid TNM8_DFU bootloader, which is currently unavailable.");
      } else if (Object.hasOwn(QSPI_LOADER_NAMES, moduleHardware)) {
        notes.push("LoRa updates use onboard flash and require the " + QSPI_LOADER_NAMES[moduleHardware] +
          " bootloader. Back up onboard flash before changing roles. Hardware testing is pending.");
      }
    }
    if (moduleHardware === "wio_wm1110" && profile.ota === "lora-receiver") {
      notes.push("First install on the Wio-WM1110 Dev Kit uses SWD. Choose one combined HEX for the role and sensor size. The USB connector provides a serial console.");
    }
    if (moduleHardware === "heltec_tower_v2" && lora?.storage === "adaptive_internal_or_external_sd") {
      notes.push("A usable microSD card takes priority. Internal fallback accepts application deltas. Bootloader updates require a card.");
    }
    if (moduleHardware === "thinknode_m4" && profile.ota === "lora-receiver" &&
        lora?.s140_recovery === "MOTARL01") {
      notes.push("M4 internal LoRa OTA, S140 compression and removal are for development testing only. The TNM4_DFU loader is compile-only. No verified factory upgrade is available.");
    } else if (info.platform === "NRF52_PLATFORM" && profile.ota === "lora-receiver" &&
        lora && lora.storage === "internal_flash_and_retained_ram" &&
        Object.hasOwn(INTERNAL_LOADER_NAMES, moduleHardware)) {
      notes.push("S140 compression and removal require the role-aware " + INTERNAL_LOADER_NAMES[moduleHardware] +
        " bootloader and a matching application. Save the board-specific S140 return file before removal.");
      notes.push("Back up Companion data before switching to this internal OTA layout.");
    } else if (lora?.s140_recovery === "MOTARL01" && info.platform === "NRF52_PLATFORM" &&
               profile.ota === "lora-receiver") {
      notes.push("S140 compression and removal require internal staging and the matching role-aware OTAFIX 2.4.26 bootloader (MOTARL01). OTAFIX 2.4.25 cannot enable these features on a standard image. Save the board-specific S140 return file before removal.");
    }
    if (rak && info.platform === "NRF52_PLATFORM" && profile.ota === "lora-receiver" &&
        ["full", "reduced"].includes(profile.sensorProfile) && lora &&
        lora.storage === "adaptive_internal_or_external_qspi") {
      notes.push("This unified repeater chooses supported internal or external OTA storage automatically. Full and Reduced select optional sensor drivers, not a storage module. Exact external-flash wiring and the matching OTAFIX bootloader are still required.");
      notes.push("Internal flash accepts in-place deltas only; supported external QSPI storage accepts full images and in-place deltas. The update package must match the installed target and storage layout.");
      if (rak[1] === "4631" && info.rs232 === true && info.gps === true) {
        notes.push("For GPS power control, check get peripherals.mode. If supported, use set peripherals.mode shared when other modules need continuous power or set peripherals.mode gps-only to allow GPS sleep to switch off 3V3_S. Reboot to apply. Detected external NOR keeps the rail powered.");
        notes.push("Use UART2 for new RS-232 installations. UART1 remains reserved for potentially powered GPS hardware, and header-connected W25 flash also occupies its pins. Legacy GPS-free Serial1 images remain exact-filename compatibility downloads for existing wiring; selecting the unified image does not migrate wiring or OTA identity.");
        notes.push("RAK4631 Ethernet requires its separate exact hardware image; it is not a storage choice in this unified repeater.");
      }
    }
    if (/^RAK_4631_repeater_bridge_rs232_serial1(?:_lora_ota_no_external_sensors)?(?:-(?:full|reduced))?$/i.test(target) &&
        info.platform === "NRF52_PLATFORM" && info.rs232 === true && info.gps === false) {
      notes.push("This legacy GPS-free Serial1 bridge uses UART1. Do not connect powered UART GPS or header-connected W25 flash to the same pins. Prefer the unified UART2 image for new wiring, but changing images does not migrate an existing installation's wiring or OTA identity.");
    }
    if (/^RAK_4631_repeater_ethernet(?:-(?:full|reduced)(?:-ota)?)?$/i.test(target) &&
        info.platform === "NRF52_PLATFORM" && profile.mode === "ethernet") {
      notes.push("This is the separate RAK4631 Ethernet hardware image, not the unified internal/external-storage repeater. Use its exact Ethernet hardware and update target.");
    }
    if (/^LilyGo_TLora_V2_1_1_6_repeater(?:_observer_mqtt_?)?-full-(?:usb-wifi|logging)$/i.test(target) &&
        info.platform === "ESP32_PLATFORM" && profile.feature === "full" && info.espnowBridge === true) {
      const observer = /_observer_mqtt/i.test(target);
      if (!observer && info.rs232 === true && info.mqtt === false) {
        notes.push("T-LoRa V2.1 retains two RAM-safe Full images: UART plus ESP-NOW, or MQTT plus ESP-NOW. This image is the UART/RS-232 choice; it does not include direct Wi-Fi MQTT. Select the separate MQTT observer image if that is needed.");
      } else if (observer && info.mqtt === true && info.rs232 === false) {
        notes.push("T-LoRa V2.1 retains two RAM-safe Full images: UART plus ESP-NOW, or MQTT plus ESP-NOW. This image is the MQTT observer choice; it does not include the UART/RS-232 bridge. Select the separate UART image if that is needed.");
      }
    }
    if (/^(?:Heltec_v3|Heltec_WSL3|RAK_3112)_repeater(?:_observer_mqtt_?)?-full-usb-wifi$/i.test(target) &&
        info.platform === "ESP32_PLATFORM" && profile.feature === "full" &&
        info.rs232 === true && info.mqtt === true && info.espnowBridge === true) {
      notes.push("This Full MQTT repeater also retains independent RS-232 and ESP-NOW bridges. Use the separate restore-settings controls for each transport; the UART is not MQTT's historical bridge.enabled alias.");
    }
    const v4 = /^heltec_v4(?:_3)?(?:_expansionkit)?(?:_r8)?(?:_tft)?$/i.test(profile.hardware);
    if (v4 && info.platform === "ESP32_PLATFORM" && info.primaryEspnow === false) {
      if (isFullCompanion(profile) && /^heltec_v4(?:_[a-z0-9]+)*_companion_radio_full(?:_fem(?:on|off))?$/i.test(target)) {
        notes.push("This Full Companion is LoRa-primary, not the LoRa/ESP-NOW repeater gateway role. For a gateway, choose this exact board's Full repeater when its ESP-NOW bridge is offered.");
      } else if (profile.role === "repeater" && profile.feature === "full" && info.espnowBridge === true &&
          /^heltec_v4(?:_[a-z0-9]+)*_repeater(?:_observer_mqtt_?)?-full-(?:usb-wifi|logging)$/i.test(target)) {
        notes.push("This Full repeater keeps LoRa as its primary mesh radio and can bridge to ESP-NOW when that runtime bridge is enabled. Use the matching restore-settings controls below; the Full Companion is a different role, not the repeater gateway.");
      }
    }
    if (profile.hardware === "wio-e5" && profile.role === "repeater" &&
        (!info.platform || info.platform === "STM32_PLATFORM") &&
        /^wio-e5(?:_|-)repeater(?:_bridge_rs232)?$/i.test(target)) {
      // These exact historical recipes are intentionally separate; do not
      // infer the RS-232 capability for an ordinary or Mini Companion image.
      notes.push("Wio-E5 is a flash-capacity exception with separate ordinary repeater and RS-232 bridge images. For RS-232 wiring, choose the exact bridge image rather than assuming the ordinary repeater includes that bridge.");
    }
    return notes;
  }

  function installSteps(profile, kind) {
    const common = [
      "Verify that the hardware name and every displayed variant match the physical board.",
      "Back up configuration, keys, and radio settings before changing roles or profiles.",
    ];
    if (isExpandedEsp32Infrastructure(profile)) {
      common.push(
        "If supported by the installed firmware, run get storage.layout to record the live flash size and OTA slots. Firmware version alone does not prove which partition table is installed."
      );
    }
    if (profile.role === "partition-expander") {
      return common.concat(
        ["Install this temporary bridge only through the existing OTA route documented for this exact board and source layout; do not flash it as permanent node firmware."],
        ["Keep power stable while the partition table changes. Confirm that private identity restoration succeeded before transferring the exact Full application over LoRa or Wi-Fi.",
          "The Partition Expander is a temporary update receiver, not a repeater, client, or sensor firmware."]
      );
    }
    const memory = profile.controls;
    const selectedAsset = canonicalAsset(profile.files, kind);
    if (memory && memory.memoryNote && memory.memorySource &&
        selectedAsset &&
        selectedAsset.name.includes("-" + memory.memorySource.slice(0, 8))) {
      common.push(memory.memoryNote);
    }
    const byKind = {
      "merged-bin": [
        "Flash the merged image over a data-capable USB connection.",
        "Use for first installation or recovery. A merged image can overwrite settings and Bluetooth pairings even without a separate erase.",
        "For a partition change, check the migration guide for a settings-preserving expansion image.",
      ],
      bin: [
        "Use this app-only image for the exact board and role, with compatible installed application slots large enough for the image.",
        "This normally keeps saved settings and pairings when the Bluetooth stack and storage layout stay the same.",
        "Do not use an app-only image to migrate partition layouts.",
      ],
      zip: [
        "Use the ZIP as the native nRF52 Serial DFU package; it is not an extra archive.",
        "For LoRa OTA reception, install the exact-board OTAFIX bootloader first.",
      ],
      uf2: [
        "Place the device in its UF2 bootloader mode and copy the UF2 to the mounted drive.",
        "Confirm the role and radio settings after reboot.",
      ],
      hex: [
        "Flash the HEX with the board's supported wired programmer or recovery method.",
        "Confirm the bootloader and application versions after reboot.",
      ],
    };
    const extra = [];
    if (profile.embeddedBootloader) {
      const embedded = profile.embeddedBootloader;
      extra.push("This application includes the exact-board OTAFIX " + embedded.release +
        " bootloader. Leave it running for at least " + embedded.automatic_delay_seconds +
        " seconds after startup. It checks once when radio and OTA activity are idle, updates a recognized compatible older bootloader, and skips a matching current or newer version. Recovery and unrecognized bootloaders require the documented local migration route. After any reboot, check get bootloader.ver.");
    }
    if (isExpandedEsp32Infrastructure(profile) && kind === "bin") {
      extra.push(
        "If the node still has a smaller layout, first flash the matching merged image over USB or use an exact board/role expansion image, when available. Check the migration guide and installed OTA target and source layout before starting. Never send this app-only image across a partition change."
      );
    }
    if (profile.variant.includes("w25q16")) {
      extra.push(
        "Requires the external W25Q16 storage board, its exact documented wiring, and the matching storage-aware OTAFIX bootloader."
      );
    }
    if (profile.sensorProfile === "full") {
      extra.push("Includes the complete sensor drivers supported by this board's full recipe, with LoRa OTA retained. Attached sensor hardware and compatible wiring are still required.");
    } else if (profile.sensorProfile === "reduced") {
      extra.push("Omits selected optional environmental/ranging sensor drivers to reduce flash use, with LoRa OTA retained. Generic I2C and supported board peripherals remain available.");
    }
    if (!profile.sensorProfile && profile.variant.includes("no-external-sensors")) {
      if (/^RAK_(3401|4631)$/i.test(profile.hardware)) {
        extra.push("This profile uses internal storage for LoRa OTA; no external storage board is required.");
      }
      extra.push(
        "This compact profile omits selected optional environmental/ranging sensor drivers. Generic I2C and supported board peripherals remain available; see the hardware and variant notes for retained sensors."
      );
    }
    if (profile.ota === "lora-receiver") {
      extra.push(
        "This image can receive LoRa OTA updates. The later update package must still match the exact target and partition signature."
      );
    } else if (profile.ota === "lora-source") {
      extra.push(
        "Full Companion can serve a host-supplied update to another node; it does not self-install that LoRa update."
      );
    }
    if (profile.logging === "runtime") {
      extra.push(
        "Use get logging.output and set logging.output off|usb|wifi|both to choose the saved output mode. Avoid both when two consumers publish the same packets to one broker."
      );
      extra.push(
        "The setup hotspot starts off by default. Open Wi-Fi Setup from the device menu or run start webconfig ap over USB. With no saved SSID, setup closes after 30 minutes. Save set webui on to start WebConfig at boot."
      );
    } else if (profile.logging === "usb-runtime") {
      if (!isFullCompanion(profile)) {
        extra.push(
          "This ordinary image includes USB logging. Use get usb.logging and set usb.logging off|on to select and save normal or logging operation."
        );
      } else if (profile.dedicatedUsbLogging) {
        extra.push(
          "Full Companion starts with USB logging off and only interface 00. Use get usb.logging, or set usb.logging on reboot to add interface 02; set usb.logging off reboot removes it again."
        );
        extra.push(
          "Interface 00 always carries Companion/terminal/mOTA traffic. After logging is enabled and the node reboots, interface 02 carries plaintext logs. Match services by USB interface number instead of assuming tty or COM numbering."
        );
      } else {
        extra.push(
          "Full Companion starts in its ASCII terminal with USB logging off. Use set usb.logging on for plaintext logs; set usb.logging off stops those logs but stays in normal ASCII mode. Then send +++MESHCORE-TERM-STOP or let a Companion app send a valid framed probe to switch the TTY to Binary Companion."
        );
      }
    }
    if (needsUsbLoggingSleepWorkaround(profile) &&
        (profile.logging === "runtime" || profile.logging === "usb-runtime")) {
      extra.push("1.17.1.5 ESP32 USB logging: run set powersaving off before enabling USB logs. This saved workaround also applies to USB + WiFi logging; WiFi-only logging does not need the USB step.");
    }
    return common.concat(byKind[kind] || [], extra);
  }

  // These are instructions only: changing a picker choice never changes a node.
  function runtimeDirections(profile, selection) {
    const chosen = selection || {};
    const info = profile.controls;
    const full = isFullCompanion(profile);
    const companion = profile.role === "companion";
    const infrastructure = ["repeater", "room", "sensor"].includes(profile.role);
    const sections = [];
    function section(title, actions, note) {
      sections.push({ title: title, actions: actions, note: note || "" });
    }
    function toggle(title, command, read, note) {
      section(title, [
        { label: "On", commands: [command + " on"] },
        { label: "Off", commands: [command + " off"] },
        { label: "Check", commands: [read] },
      ], note);
    }
    if (profile.logging === "runtime" || profile.logging === "usb-runtime") {
      const modes = chosen.logging ? [chosen.logging] : profile.loggingModes;
      const actions = modes.filter(function (mode) {
        return profile.loggingModes.includes(mode);
      }).map(function (mode) {
        const enabled = mode === "usb" || mode === "both";
        const commands = profile.logging === "runtime" || (info && info.mqtt)
          ? ["set logging.output " + (mode === "none" ? "off" : mode), "get logging.output"]
          : ["set usb.logging " + (enabled ? "on" : "off") +
              (profile.dedicatedUsbLogging ? " reboot" : "")];
        if (enabled && needsUsbLoggingSleepWorkaround(profile)) {
          commands.unshift("set powersaving off");
        }
        return {
          label: LOGGING_LABELS[mode], commands: commands,
          selection: { logging: mode },
          text: full && info && info.mqtt
            ? (mode === "wifi" || mode === "both"
              ? "In WebConfig, enable the desired MQTT broker presets/settings and save."
              : "MQTT is disabled while the saved broker settings are kept.")
            : "",
        };
      });
      let loggingNote = full ? (profile.dedicatedUsbLogging
          ? "Reboot adds/removes the second logging port. Keep Companion/MOTA on primary interface 00."
          : "USB logs and binary Companion share one port. Turn logging off, send +++MESHCORE-TERM-STOP, and close the console before connecting the app or MOTA host.")
          : "Saved settings survive updates. These commands restore your selected output mode; downloading alone does not change it.";
      if (needsUsbLoggingSleepWorkaround(profile)) {
        loggingNote += " For 1.17.1.5 USB logging, set powersaving off prevents the released USB sleep problem. Turning logging off does not restore power saving.";
        if (infrastructure && profile.logging === "runtime") {
          loggingNote += " WiFi-only MQTT already blocks sleep while the bridge is running; check get mqtt.running.";
        }
      }
      section("Restore the selected logging mode", actions, loggingNote);
    }
    if (optionalRoomEthernet(profile)) {
      section("RAK13800 Ethernet", [
        { label: "Check", commands: ["get eth", "eth.status"] },
        { label: "On", commands: ["set eth on"] },
        { label: "Off", commands: ["set eth off"] },
      ], "Use the USB CLI for initial setup. Ethernet and the RAK15002 share a slot. Remove the SD card before enabling Ethernet. Wait for Ethernet to stop before using SD. The setting survives reboot.");
    }
    if (companion && ["full", "usb", "usb-ble"].includes(profile.mode)) {
      const picocom = "picocom -b 115200 --imap spchex --initstring $'\\r+++MESHCORE-TERM-START\\r' /dev/ttyACM0";
      const terminalActions = [
        { label: "Force ASCII / older firmware", commands: [picocom],
          text: "Run this in Bash on the Linux computer connected to the radio. Updated 1.17.1.6 USB Companions default to ASCII at boot and after an observable USB session reset; a valid app frame selects Binary Companion. The init string also opens the ASCII CLI on older firmware or a port left in Binary mode; the leading carriage return clears an unfinished input line. spchex displays binary control bytes safely during the transition." },
        { label: "Recover scrambled terminal", commands: ["reset", picocom],
          text: "First exit picocom with Ctrl+A, then Ctrl+X. Run these commands in your Linux shell: reset repairs the terminal display, then picocom reconnects with safe input mapping." },
      ];
      if (/^v1\.17\.1\.6(?:-|$)/.test(profile.releaseFamily || "")) {
        terminalActions.unshift({ label: "Connect (ASCII default)",
          commands: ["picocom -b 115200 --imap spchex /dev/ttyACM0"],
          text: "Updated 1.17.1.6 USB Companions start in ASCII, so a fresh session needs no mode token. Run version or help at the prompt. If this port is still owned by a previous binary client, use Force ASCII / older firmware instead." });
      }
      section("Companion USB terminal (Linux / Bash)", terminalActions,
        "Replace /dev/ttyACM0 with your radio's port, such as /dev/ttyACM1 or /dev/ttyUSB0. Use the primary USB data interface (00 when multiple interfaces appear), and close other apps using that port. At the radio prompt, run version and board to identify the node. Exit picocom with Ctrl+A, then Ctrl+X.");
    }
    if (!info) return sections;
    if (companion && supportsRadioProfileCommands(profile)) {
      section("Companion tempradio2: transmit on both", [
        { label: "Transmit on both", commands: ["set radio2.cross on"],
          text: "After setting tempradio2 to rxtx, run this to send new messages on both radio and tempradio2. rxtx enables transmission on the second profile; cross on enables copying between the two profiles." },
        { label: "Default isolation", commands: ["set radio2.cross off"],
          text: "Keep ordinary local messages on radio and local LoRa OTA traffic on tempradio2. Off disables copying between profiles, including two permanent profiles." },
        { label: "Check", commands: ["get tempradio2", "get radio2.cross", "get radio2.status"],
          text: "Confirm tempradio2 is active in rxtx mode. TX=a,b reports primary and secondary transmit counts." },
      ], "radio2.cross is saved and stays set after tempradio2 expires or the node reboots. Turning it on also allows OTA traffic to cross profiles. RX-only mode still prevents transmission on the second profile. Use Default isolation to restore off when needed.");
    }
    if (full || infrastructure) {
      toggle("Device power saving", "set powersaving", "get powersaving",
        "Separate from LoRa RXPS and WiFi modem sleep. USB activity and active logging can keep the device awake.");
      if (info.rxps && !info.primaryEspnow) toggle("LoRa RX power saving", "set radio.rxps", "get radio.rxps");
      if (info.rxgain && !info.primaryEspnow) toggle("Radio RX boost", "set radio.rxgain", "get radio.rxgain");
      if (info.femRx) toggle("External FEM receive gain", "set radio.fem.rxgain", "get radio.fem.rxgain", "Requires the controllable FEM on the installed board revision; check the reply for hardware support.");
      if (info.femTx) toggle("External FEM transmit gain", "set radio.fem.txgain", "get radio.fem.txgain", "Requires the controllable PA on the installed board revision.");
    }
    if (info.gps && (companion || infrastructure)) {
      toggle("GPS", "set gps", "get gps", "Requires supported GPS hardware. Sharing location is a separate setting.");
    }
    if (info.webconfig) {
      toggle("WiFi settings website (WebConfig)", "set webui", "get webui");
      toggle("WebConfig command terminal", "set wifi.cli", "get wifi.cli", "Enabled by default when connected to your WiFi network. The USB web console is independent and needs no WiFi.");
    }
    if (info.platform === "ESP32_PLATFORM" && (info.webconfig || info.mqtt)) {
      section("WiFi modem power saving", [
        { label: "On (minimum sleep)", commands: ["set wifi.powersave min"] },
        { label: "Off", commands: ["set wifi.powersave none"] },
        { label: "Check", commands: ["get wifi.powersave"] },
      ], "Separate from device sleep and LoRa RXPS. Bluetooth coexistence can constrain the effective mode.");
    }
    if (info.mqtt) {
      toggle("MQTT broker connections", "set mqtt.enabled", "get mqtt.enabled",
        info.espnowBridge
          ? "Independent of the ESP-NOW bridge below. Configure WiFi and broker slots first. Use MQTT alone, ESP-NOW alone, or enable both; get mqtt.running checks the MQTT runtime."
          : "Configure WiFi and broker slots first, using WebConfig or set mqtt1.preset/settings. Off keeps those settings. get mqtt.running checks the runtime; get mqtt.status shows connections.");
      ["status", "packets", "raw", "rx"].forEach(function (name) {
        toggle("MQTT " + (name === "rx" ? "receive capture" : name + " publication"), "set mqtt." + name, "get mqtt." + name,
          name === "status" ? "Only controls status publishing; connections remain enabled. The check command reports connection status." : "");
      });
      section("MQTT transmit capture", ["off", "advert", "on"].map(function (mode) {
        return { label: mode, commands: ["set mqtt.tx " + mode] };
      }));
    }
    if (info.snmp && infrastructure) section("SNMP", [
      { label: "On", commands: ["set snmp on", "reboot"] },
      { label: "Off", commands: ["set snmp off", "reboot"] },
      { label: "Check", commands: ["get snmp"] },
    ]);
    if (profile.role === "repeater") toggle("Repeat mesh traffic", "set repeat", "get repeat");
    if (info.rs232 && infrastructure) {
      const mode = chosen.mode;
      const parentTarget = targetWithoutBootloader(profile.target);
      const uartNote = /^RAK_4631_repeater_unified_lora_ota-(?:full|reduced)$/i.test(parentTarget) && profile.sensorProfile
        ? "Unified RAK4631 uses UART2 for the RS-232 bridge; select it with set bridge.uart 2 while the bridge is stopped. GPS safety guards reserve UART1 even when no GPS was detected. Use UART2 for new installations. Legacy Serial1 downloads remain available by exact filename for existing GPS-free wiring."
        : /^RAK_4631_repeater_bridge_rs232_serial1(?:_lora_ota_no_external_sensors)?-(?:full|reduced)$/i.test(parentTarget)
          ? "This GPS-free Serial1 image uses UART1. Do not fit a powered UART GPS or header-connected W25 flash on the same UART1 pins. Use the unified UART2 image when those pins are occupied."
        : "Use the UART and pin map for this exact board. Canonical GPS-enabled RAK4631 uses UART2; select it with set bridge.uart 2 while the bridge is stopped. UART1 needs a compatible GPS-free image.";
      // MQTT images keep the historical bridge.enabled ESP-NOW alias.
      // Their independently saved UART uses the transport-specific controls.
      const uartSetting = info.mqtt ? "rs232.enabled" : "bridge.enabled";
      const uartRunning = info.mqtt ? "rs232.running" : "bridge.running";
      section("RS232 bridge" + (mode === "rs232" ? " - selected" : ""), [
        { label: "On", commands: ["set " + uartSetting + " on", "get " + uartRunning] },
        { label: "Off", commands: ["set " + uartSetting + " off"] },
        { label: "Set baud", commands: ["set " + uartSetting + " off", "set bridge.baud 115200", "set " + uartSetting + " on"] },
      ].sort(function (a, b) {
        return mode === "standard" ? Number(b.label === "Off") - Number(a.label === "Off") : 0;
      }), uartNote);
    }
    if (info.espnowBridge && infrastructure) {
      // Combined images need the transport-specific switch: bridge.enabled
      // keeps its historical meaning for the primary transport. Older
      // dedicated ESP-NOW releases retain their original bridge.* commands.
      const independentEspnow = info.rs232 || info.mqtt;
      toggle("ESP-NOW bridge", independentEspnow ? "set espnow.enabled" : "set bridge.enabled",
        independentEspnow ? "get espnow.running" : "get bridge.running",
        info.rs232
          ? "Independent of RS-232. Newly merged repeaters start with ESP-NOW off until enabled; saved settings survive reboot. get espnow.enabled checks the saved setting; get espnow.running checks its live state."
          : info.mqtt
            ? "Independent of MQTT in this Full image. get espnow.enabled checks the saved setting; get espnow.running checks its live state."
            : "set bridge.enabled controls the ESP-NOW bridge; get bridge.running checks its live state.");
      section("ESP-NOW bridge framing", ["wrapped", "raw"].map(function (mode) {
        return { label: mode, commands: ["set bridge.format " + mode] };
      }), info.mqtt
        ? "This Full image shares one 2.4 GHz radio between WiFi/MQTT and ESP-NOW. When both are enabled, ESP-NOW begins after WiFi connects and only when bridge.channel matches that access point's fixed channel. ESP-NOW-only mode does not need WiFi credentials. Primary ESP-NOW mesh uses set espnow.channel instead."
        : "Set bridge.channel to the bridge channel. Primary ESP-NOW mesh uses set espnow.channel instead; see the board guide before changing channels.");
    }
    if (full && (/sensecapindicator/i.test(profile.target) || profile.target === "M5Stack_Cardputer_Adv_companion_radio_full")) section("Wireless transport", [
      { label: "WiFi", commands: ["set companion.transport wifi", "reboot"] },
      { label: "Bluetooth", commands: ["set companion.transport ble", "reboot"] },
      { label: "Check", commands: ["get companion.transport"] },
    ], "USB stays available. This changes the secondary wireless transport, not the image's primary LoRa/ESP-NOW mesh.");
    if ((info.updateMethods || []).includes("wifi")) section("WiFi firmware uploader", [
      { label: "On (existing WiFi)", commands: ["start ota"] },
      { label: "On (setup access point)", commands: ["start ota ap"] },
      { label: "Off", commands: ["stop ota"] },
    ], full ? "Upload the exact application .bin to the returned URL on port 8080. Requires a compatible two-slot layout; never upload a merged image here."
      : "Stop WebConfig first if it is running. The uploader uses port 80; upload the exact application .bin, not a merged image.");
    if (infrastructure && (info.updateMethods || []).includes("bluetooth")) section("Bluetooth firmware update", [
      { label: "Start DFU", commands: ["start ota"], text: "Use the exact board's application DFU ZIP with the matching Bluetooth-capable bootloader." },
    ]);
    if (unifiedV4DisplayProfile(profile)) section("Display type", ["auto", "oled", "tft", "off"].map(function (type) {
      return {label: type === "auto" ? "Automatic" : type === "off" ? "Screen off" : type.toUpperCase(), commands: ["set display.type " + type]};
    }), "Saved choice applies immediately. Check with get display.type and board. Automatic mode continues without a screen if no supported display is detected.");
    if ((full || releaseBoundControl(profile, "displayRotation")) && info.display) section("Display rotation", [0, 90, 180, 270].map(function (angle) {
      return { label: angle === 0 ? "Board default" : angle + " degrees", commands: ["set display.rotation " + angle] };
    }), "Use on supported displays; 0 restores the board default. Check with get display.rotation.");
    return sections;
  }

  function runtimePanelDirections(profile, selection, runtimeFields) {
    const chosen = Object.assign({}, selection);
    const moved = runtimeFields || [];
    if (moved.includes("logging")) delete chosen.logging;
    if (moved.includes("mode") && !chosen.mode &&
        profileFieldValues(profile, "mode").includes("standard")) {
      chosen.mode = "standard";
    }
    const sections = runtimeDirections(profile, chosen);
    sections.forEach(function (item) {
      if (moved.includes("logging") && item.actions.some(function (action) {
        return action.selection && action.selection.logging;
      })) {
        const mode = selection && selection.logging || "none";
        const selected = item.actions.findIndex(function (action) {
          return action.selection && action.selection.logging === mode;
        });
        item.selectedIndex = selected < 0 ? 0 : selected;
        item.title = "Logging / MQTT output";
      }
      if (moved.includes("mode") && (/^RS232 bridge/.test(item.title) ||
          item.title === "ESP-NOW bridge")) {
        const on = /^RS232 bridge/.test(item.title)
          ? chosen.mode === "rs232" : chosen.mode === "espnow";
        item.selectedIndex = item.actions.findIndex(function (action) {
          return action.label === (on ? "On" : "Off");
        });
      }
    });
    return sections;
  }

  function renderRuntimeDirections(card, profile, selection, options) {
    const settings = options || {};
    const panel = createElement("section");
    panel.className = "firmware-picker-runtime";
    panel.appendChild(createElement("h4", "Restore your settings after flashing"));
    panel.appendChild(createElement("p", "These directions change with the selected firmware and logging mode. Choose On, Off, or Check below to see the exact steps. Nothing is sent to your device by this page."));
    const links = createElement("p");
    const consoleLink = createElement("a", "Open USB web console");
    consoleLink.href = "https://flasher.meshcore.io/console";
    links.appendChild(consoleLink);
    links.appendChild(document.createTextNode(" | "));
    const guide = createElement("a", "Complete role commands and board exceptions");
    guide.href = "https://github.com/mikecarper/MeshCore/blob/keymindCascade/docs/role_feature_switches.md";
    links.appendChild(guide);
    panel.appendChild(links);
    if (isFullCompanion(profile) || (profile.role === "companion" && ["usb", "usb-ble"].includes(profile.mode)) || ["repeater", "room", "sensor"].includes(profile.role)) {
      panel.appendChild(createElement("p", "Use a data-capable USB cable and 115200 baud. Updated USB Companion and infrastructure builds start in ASCII mode. " + (profile.role === "companion"
        ? "Open Companion USB terminal below for Linux connection and recovery commands. Use board and version to identify the node."
        : "Use board and ver to identify the node.")));
    }
    if (!profile.controls) panel.appendChild(createElement("p", "Additional hardware controls have not been verified for this exact release image. Use the role guide for those settings."));
    runtimePanelDirections(profile, selection, settings.runtimeFields).forEach(function (item, index) {
      const details = createElement("details");
      details.open = index === 0;
      details.appendChild(createElement("summary", item.title));
      if (item.note) details.appendChild(createElement("p", item.note));
      const fieldset = createElement("fieldset");
      fieldset.className = "firmware-picker-radio-control";
      fieldset.appendChild(createElement("legend", "Show steps for " + item.title));
      const choices = createElement("div");
      choices.className = "firmware-picker-radio-options";
      let actionIndex = item.selectedIndex >= 0 ? item.selectedIndex : 0;
      renderRadioChoices(choices, item.actions.map(function (action, i) {
        return { value: String(i), label: action.label };
      }), String(actionIndex), "firmware-picker-runtime-" + (++runtimeGroupCount));
      fieldset.appendChild(choices);
      details.appendChild(fieldset);
      const output = createElement("div");
      function show() {
        output.replaceChildren();
        const action = item.actions[actionIndex];
        if (action.text) output.appendChild(createElement("p", action.text));
        if (action.commands) {
          const pre = createElement("pre");
          pre.appendChild(createElement("code", action.commands.join("\n")));
          output.appendChild(pre);
          const button = createElement("button", "Copy commands");
          button.type = "button";
          button.addEventListener("click", function () {
            if (!global.navigator || !global.navigator.clipboard) {
              button.textContent = "Select and copy the commands above";
              return;
            }
            global.navigator.clipboard.writeText(action.commands.join("\n")).then(function () {
              button.textContent = "Copied";
            }).catch(function () { button.textContent = "Select and copy the commands above"; });
          });
          output.appendChild(button);
        }
      }
      choices.addEventListener("change", function (event) {
        actionIndex = Number(event.target.value) || 0;
        show();
        const action = item.actions[actionIndex];
        if (action.selection && settings.onSelectionChange &&
            (settings.runtimeFields || []).includes("logging")) {
          settings.onSelectionChange(action.selection);
        }
      });
      show();
      details.appendChild(output);
      panel.appendChild(details);
    });
    card.appendChild(panel);
  }

  function replaceFacts(container, facts) {
    container.replaceChildren();
    facts.forEach(function (fact) {
      container.appendChild(createElement("dt", fact[0]));
      container.appendChild(createElement("dd", fact[1]));
    });
  }

  function renderProfileCard(container, profile, asset, installKind, selection, options) {
    const card = createElement("article");
    card.className = "firmware-picker-card";
    card.appendChild(createElement(
      "h3",
      hardwareChoiceLabel("hardware", profile.hardware, [profile]) + " - " +
        (ROLE_LABELS[profile.role] || profile.role)
    ));

    const facts = createElement("dl");
    facts.className = "firmware-picker-facts";
    const factRows = [
      ["Target", profile.target],
      [
        "Connection / mode",
        profileFieldValues(profile, "mode").map(function (mode) {
          return labelFor("mode", mode);
        }).join(" / "),
      ],
      ["Logging", labelFor("logging", options && (options.runtimeFields || []).includes("logging")
        ? profile.logging : selection && selection.logging || profile.logging)],
      ["Firmware profile", firmwareProfileLabel(profile)],
      ["Install operation", labelFor("install", installKind)],
      ["File", asset.name],
      ["Size", formatBytes(asset.size)],
      ["Release", asset.releaseName],
    ];
    if (profile.dedicatedUsbLogging) {
      factRows.splice(3, 0, [
        "USB port split",
        "Interface 00 always; interface 02 after logging on + reboot",
      ]);
    }
    replaceFacts(facts, factRows);
    card.appendChild(facts);

    const actions = createElement("div");
    actions.className = "firmware-picker-actions";
    const download = createElement("a", "Download exact firmware");
    download.className = "firmware-picker-primary";
    download.href = asset.url || asset.releaseUrl;
    actions.appendChild(download);
    const release = createElement("a", "Open release notes");
    release.href = asset.releaseUrl;
    actions.appendChild(release);
    const migrationActions = migrationLinks(profile, asset);
    migrationActions.forEach(function (migrationAction) {
      const migration = createElement("a", migrationAction.label);
      migration.href = migrationAction.url;
      actions.appendChild(migration);
    });
    if (migrationActions.length && profile.migrationAssets) {
      actions.appendChild(createElement("span", profile.migrationAssets.combined
        ? "Same expansion firmware in Wi-Fi and LoRa formats."
        : "Separate expansion firmware for Wi-Fi and LoRa."));
    }
    if (migrationReleaseUrl(profile, asset) && migrationActions.length < 2) {
      actions.appendChild(createElement("span", migrationActions.length
        ? "The other standalone expansion format is unavailable for this release."
        : "Standalone expansion images are unavailable for this board and release."));
    }
    card.appendChild(actions);

    const notes = boardNotes(profile);
    if (notes.length) {
      const details = createElement("details");
      details.className = "firmware-picker-board-notes";
      details.appendChild(createElement("summary", "Board notes"));
      notes.forEach(function (text) {
        details.appendChild(createElement("p", text));
      });
      card.appendChild(details);
    }

    const steps = createElement("div");
    steps.className = "firmware-picker-steps";
    steps.appendChild(createElement("strong", "What to do"));
    const list = createElement("ol");
    installSteps(profile, installKind).forEach(function (text) {
      list.appendChild(createElement("li", text));
    });
    steps.appendChild(list);
    card.appendChild(steps);
    renderRuntimeDirections(card, profile, selection, options);
    container.appendChild(card);
  }

  function initPicker(root) {
    const repo = root.getAttribute("data-release-repo") || "mikecarper/MeshCore";
    const form = root.querySelector('[data-role="form"]');
    const status = root.querySelector('[data-role="status"]');
    const releaseSetStatus = root.querySelector('[data-role="release-set"]');
    const releaseSelector = root.querySelector('[data-role="release-version"]');
    const currentRelease = "1.19.0.2";
    const releaseFamilies = {
      "1.19.0.2": "v1.19.0.2-halo-keymind-cascade-dev-86ece2b4",
      "1.19.0.1": "v1.19.0.1-halo-keymind-cascade-dev-d63a64a0",
      "1.18.0.2": "v1.18.0.2-halo-keymind-cascade-dev-a723af94",
      "1.18.0.1": "v1.18.0.1-halo-keymind-cascade-dev-03214a16",
    };
    const releaseSources = {
      "1.19.0.2": "86ece2b45326f9d4ad4e8ab76c5afd35473b3c37",
      "1.19.0.1": "d63a64a0e78b73d9cebd18dea7265203cf554960",
      "1.18.0.2": "a723af94ed7d8036329fb1f57637e6a009864752",
      "1.18.0.1": "03214a16df2bd09d3272dfb001d2d322c6740f60",
    };
    let selectedRelease = new URL(global.location.href).searchParams.get("release") || currentRelease;
    let releaseLoadId = 0;
    let releaseVersionActive = false;
    const result = root.querySelector('[data-role="result"]');
    const resultEyebrow = root.querySelector('[data-role="result-eyebrow"]');
    const resultTitle = root.querySelector('[data-role="result-title"]');
    const resultNote = root.querySelector('[data-role="result-note"]');
    const resultList = root.querySelector('[data-role="result-list"]');
    const missing = root.querySelector('[data-role="missing"]');
    const search = root.querySelector('[data-field="asset-search"]');
    const assetResults = root.querySelector('[data-role="asset-results"]');
    const clearButton = form.querySelector('[data-action="clear"]');
    const shareLink = root.querySelector('[data-role="share-link"]');
    const copyLinkButton = root.querySelector('[data-action="copy-link"]');
    const linkStatus = root.querySelector('[data-role="link-status"]');
    const feedback = root.querySelector('[data-role="filter-feedback"]');
    const resultLink = root.querySelector('[data-role="view-results"]');
    const controls = {};
    FACET_FIELDS.forEach(function (field) {
      controls[field] = form.querySelector('[data-field="' + field + '"]');
    });
    controls.firmwareProfile = form.querySelector('[data-field="firmwareProfile"]');
    let catalog = { releaseSet: null, rows: [], profiles: [] };
    let unresolvedLinkedChoices = [];
    let bootloaderCatalog = null;
    let bootloaderNotice = "Loading the latest bootloader downloads...";
    const filters = {};
    const rakOptions = createElement("div");
    rakOptions.className = "firmware-picker-wide";
    rakOptions.hidden = true;
    const rakLabel = createElement("label");
    const rakToggle = createElement("input");
    rakToggle.type = "checkbox";
    rakToggle.dataset.role = "rak-alternatives";
    rakLabel.appendChild(rakToggle);
    rakLabel.appendChild(document.createTextNode(" Show specialized hardware and embedded bootloader packages"));
    rakOptions.appendChild(rakLabel);
    const rakHelp = createElement("p");
    rakHelp.className = "firmware-picker-control-help";
    rakOptions.appendChild(rakHelp);
    form.insertBefore(rakOptions, controls.firmwareProfile.closest("fieldset"));
    let showBothSensorProfiles = true;
    const sensorOptions = createElement("details");
    sensorOptions.className = "firmware-picker-chip-family firmware-picker-wide";
    sensorOptions.hidden = true;
    sensorOptions.appendChild(createElement("summary", "Advanced: sensor compatibility"));
    const sensorLabel = createElement("label");
    const sensorToggle = createElement("input");
    sensorToggle.type = "checkbox";
    sensorToggle.checked = showBothSensorProfiles;
    sensorLabel.appendChild(sensorToggle);
    sensorLabel.appendChild(document.createTextNode(" Show both sensor profiles"));
    sensorOptions.appendChild(sensorLabel);
    sensorOptions.appendChild(createElement("p", "Uncheck to show the recommended profile where both are available. Choose Reduced with LoRa OTA for repeaters and room servers, or Full for other roles."));
    form.insertBefore(sensorOptions, form.querySelector(".firmware-picker-form-actions"));
    let automaticChipFamily = false;
    const groupPrefix = "firmware-picker-" + (++pickerInstanceCount);
    if (resultLink) {
      result.id = result.id || groupPrefix + "-results";
      resultLink.href = "#" + result.id;
    }

    function updateSelectionUrl() {
      // Keep the original URL and avoid sharing a silently altered selection
      // until the user deliberately changes a choice or clears the form.
      if (unresolvedLinkedChoices.length) {
        if (shareLink) shareLink.hidden = true;
        if (copyLinkButton) copyLinkButton.disabled = true;
        return;
      }
      const selectedUrl = new URL(global.location.href);
      if (releaseVersionActive) selectedUrl.searchParams.set("release", selectedRelease);
      const url = shortSelectionUrl(selectedUrl.href, filters, automaticChipFamily);
      if (url !== global.location.href) {
        try {
          global.history.replaceState(global.history.state, "", url);
        } catch (error) {
          // Some local-file viewers block History API writes. The share link
          // still carries the complete selection on the public web picker.
        }
      }
      if (shareLink) {
        const base = new URL(global.location.protocol === "file:"
          ? root.getAttribute("data-share-url") || url : url);
        base.pathname = base.pathname.replace(/\/firmware_picker\/$/, "/p/");
        if (global.location.protocol === "file:") base.hash = global.location.hash;
        if (releaseVersionActive) base.searchParams.set("release", selectedRelease);
        shareLink.href = shortSelectionUrl(base.href, filters, automaticChipFamily);
        shareLink.hidden = false;
      }
      if (copyLinkButton) copyLinkButton.disabled = false;
    }

    function restoreSelectionUrl() {
      if (!catalog.profiles.length) return;
      const restored = selectionFromUrl(global.location.href, catalog.profiles);
      unresolvedLinkedChoices = restored.unavailable.slice();
      FACET_FIELDS.forEach(function (field) {
        filters[field] = restored.filters[field] || "";
      });
      automaticChipFamily = restored.automaticChipFamily;
      rakToggle.checked = false;
      if (linkStatus) linkStatus.textContent = restored.unavailable.length
        ? "Some linked choices are unavailable or incompatible in the current release: " +
          restored.unavailable.join(", ") + ". Choose an available firmware profile or clear all choices before downloading."
        : "";
      refreshFacets();
    }

    if (copyLinkButton && shareLink) copyLinkButton.addEventListener("click", function () {
      const copy = global.navigator.clipboard && global.navigator.clipboard.writeText;
      if (!copy) {
        linkStatus.textContent = "Copy the address bar, or copy the 'Short link to these settings' link.";
        return;
      }
      global.navigator.clipboard.writeText(shareLink.href).then(function () {
        linkStatus.textContent = "Link copied.";
      }).catch(function () {
        linkStatus.textContent = "Copy the address bar, or copy the 'Short link to these settings' link.";
      });
    });
    global.addEventListener("popstate", function () {
      const version = new URL(global.location.href).searchParams.get("release") || currentRelease;
      if (releaseVersionActive && version !== selectedRelease) loadRelease(version);
      else restoreSelectionUrl();
    });

    function matchingProfiles(ignoredField) {
      return selectionProfiles().filter(function (profile) {
        return profileMatchesFacets(profile, filters, ignoredField);
      });
    }

    function selectionProfiles() {
      const rak = rakSensorSelection(catalog.profiles, filters);
      if (rak) return rakToggle.checked || rak.explicitAlternative ? catalog.profiles : rak.profiles;
      return recommendedProfiles(catalog.profiles, filters, showBothSensorProfiles);
    }

    rakToggle.addEventListener("change", function () {
      // Do not carry a wiring or package choice into the other menu.
      PROFILE_FIELDS.concat("mode").forEach(field => { filters[field] = ""; });
      refreshFacets();
    });

    sensorToggle.addEventListener("change", function () {
      showBothSensorProfiles = sensorToggle.checked;
      if (!showBothSensorProfiles && explicitSensorAlternative(catalog.profiles, filters)) {
        PROFILE_FIELDS.forEach(function (field) { filters[field] = ""; });
      }
      refreshFacets();
    });

    function setSelectOptions(select, field, values, selected) {
      select.replaceChildren();
      const hardwareProfiles = field === "hardware" || field === "hardwareFamily"
        ? matchingProfiles(field) : [];
      const placeholders = {
        chipFamily: "Any chip family - skip this filter",
        hardwareFamily: "Any hardware",
        hardware: "Choose a hardware variant",
        mode: "Any connection / mode",
        variant: "Any hardware/profile variant",
      };
      const blank = createElement("option", placeholders[field] || "Any");
      blank.value = "";
      select.appendChild(blank);
      values.slice().sort(function (a, b) {
        return optionSort(field, a, b);
      }).forEach(function (value) {
        const label = field === "hardware" || field === "hardwareFamily"
          ? hardwareChoiceLabel(field, value, hardwareProfiles, filters.hardwareFamily)
          : labelFor(field, value, filters.hardware || filters.hardwareFamily);
        const option = createElement("option", label);
        option.value = value;
        select.appendChild(option);
      });
      select.disabled = values.length === 0;
      select.value = selected && values.includes(selected) ? selected : "";
    }

    function setRadioOptions(container, field, values, selected) {
      const hardwareProfiles = field === "hardware" || field === "hardwareFamily"
        ? matchingProfiles(field) : [];
      const options = [{ value: "", label: "Any" }].concat(
        values.slice().sort(function (a, b) {
          return optionSort(field, a, b);
        }).map(function (value) {
          return { value: value, label: field === "hardware" || field === "hardwareFamily"
            ? hardwareChoiceLabel(field, value, hardwareProfiles, filters.hardwareFamily)
            : labelFor(field, value, filters.hardware || filters.hardwareFamily) };
        })
      );
      renderRadioChoices(container, options, selected, groupPrefix + "-" + field, field);
      const fieldset = container.closest("fieldset");
      if (fieldset) fieldset.disabled = values.length === 0;
      setRefinementHint(container, field, options);
    }

    function setRefinementHint(container, field, options) {
      const fieldset = container.closest("fieldset");
      if (!fieldset) return;
      let badge = fieldset.querySelector('[data-role="same-firmware"]');
      let hint = fieldset.querySelector('[data-role="refinement-hint"]');
      if (!badge) {
        badge = createElement("span", "Same firmware");
        badge.className = "firmware-picker-same-firmware";
        badge.dataset.role = "same-firmware";
        fieldset.querySelector("legend").appendChild(badge);
        hint = createElement("p");
        hint.className = "firmware-picker-control-help firmware-picker-refinement-hint";
        hint.dataset.role = "refinement-hint";
        hint.id = groupPrefix + "-" + field + "-hint";
        fieldset.insertBefore(hint, container);
      }
      const same = choicesUseSameFirmware(selectionProfiles(), filters, field, options);
      badge.hidden = !same;
      hint.hidden = !same;
      hint.textContent = same ? "These choices do not narrow the firmware builds." +
        (["logging", "mode"].includes(field) ? " They can change setup instructions." : "") : "";
      const describedBy = (fieldset.getAttribute("aria-describedby") || "")
        .split(/\s+/).filter(function (id) { return id && id !== hint.id; });
      if (same) describedBy.push(hint.id);
      if (describedBy.length) fieldset.setAttribute("aria-describedby", describedBy.join(" "));
      else fieldset.removeAttribute("aria-describedby");
    }

    function setControlOptions(field, values) {
      const control = controls[field];
      if (!control) return;
      if (control.tagName === "SELECT") {
        setSelectOptions(control, field, values, filters[field] || "");
      } else {
        setRadioOptions(control, field, values, filters[field] || "");
      }
    }

    function valuesForField(field) {
      const ignored = field === "chipFamily" ? ["hardwareFamily", "hardware"]
        : field === "hardwareFamily" ? ["hardware"] : [];
      if (automaticChipFamily && (field === "hardwareFamily" || field === "hardware")) {
        ignored.push("chipFamily");
      }
      return facetValues(
        selectionProfiles(),
        filters,
        field,
        ignored
      );
    }

    function stabilizeFilters() {
      let changed = true;
      let passes = 0;
      while (changed && passes <= FACET_FIELDS.length) {
        changed = false;
        passes += 1;
        FACET_FIELDS.forEach(function (field) {
          if (PROFILE_FIELDS.includes(field)) return;
          if (field === "hardware" && !filters.hardwareFamily) {
            if (filters.hardware) {
              filters.hardware = "";
              changed = true;
            }
            return;
          }
          const values = valuesForField(field);
          if (filters[field] && !values.includes(filters[field])) {
            filters[field] = "";
            changed = true;
          } else if (field === "hardware" && filters.hardwareFamily &&
            !filters[field] && values.length === 1) {
            filters[field] = values[0];
            changed = true;
          }
        });
        if (firmwareProfileValue(filters) && !matchingProfiles().length) {
          PROFILE_FIELDS.forEach(function (field) { filters[field] = ""; });
          changed = true;
        }
      }
    }

    function refreshFacets() {
      const active = document.activeElement;
      const focusedChoice = active && form.contains(active) && active.type === "radio"
        ? { field: active.dataset.choiceField, value: active.value } : null;
      if (automaticChipFamily) filters.chipFamily = "";
      stabilizeFilters();
      if (automaticChipFamily && filters.hardwareFamily) {
        const chips = uniqueValues(matchingProfiles("chipFamily"), "chipFamily");
        filters.chipFamily = chips.length === 1 ? chips[0] : "";
      }
      FACET_FIELDS.forEach(function (field) {
        setControlOptions(field, valuesForField(field));
      });
      const selectedProfiles = selectionProfiles();
      const rak = rakSensorSelection(catalog.profiles, filters);
      rakOptions.hidden = !rak || !rak.hasAlternatives;
      if (rak && rak.explicitAlternative) rakToggle.checked = true;
      if (!rakOptions.hidden) {
        let hardwareHelp = "";
        if (filters.role === "repeater") {
          hardwareHelp = "The two main profiles use Unified firmware. " + (filters.hardware === "RAK_4631"
            ? "Show other packages for Ethernet or legacy GPS Power. "
            : "Show other packages for the Serial1 RS-232 bridge. ");
        } else if (filters.hardware === "RAK_4631" && filters.role === "room") {
          hardwareHelp = rak.roomEthernet
            ? "Both profiles include optional RAK13800 Ethernet. Show other packages for an existing Ethernet Room target. "
            : "Show other packages for an Ethernet room server. ";
        }
        rakHelp.textContent = hardwareHelp + "For LoRa OTA, match the installed target ID.";
      }
      sensorOptions.hidden = Boolean(rak) || !catalog.profiles.some(function (profile) {
        return profile.sensorProfile === "reduced" && profileMatchesFacets(profile, filters, PROFILE_FIELDS);
      });
      sensorToggle.checked = showBothSensorProfiles || explicitSensorAlternative(catalog.profiles, filters);
      if (sensorToggle.checked) sensorOptions.open = true;
      const primaryRak = rak && !rakToggle.checked;
      let profileChoices = primaryRak ? rak.choices : firmwareProfileChoices(selectedProfiles, filters);
      if (unresolvedLinkedChoices.length) {
        // Partial filters from the broken link are not a deliberate choice.
        // Offer only complete profiles backed by an available image.
        profileChoices = profileChoices.filter(function (choice) {
          return selectedProfiles.some(function (profile) {
            return firmwareProfileValue(profile) === choice.value &&
              profileMatchesFacets(profile, filters, PROFILE_FIELDS);
          });
        });
      }
      const profileControl = controls.firmwareProfile;
      renderRadioChoices(profileControl, primaryRak ? profileChoices :
        [{ value: "", label: "Any" }].concat(profileChoices),
        unresolvedLinkedChoices.length ? "" : firmwareProfileValue(filters), groupPrefix + "-firmwareProfile", "firmwareProfile");
      profileControl.closest("fieldset").disabled = profileChoices.length === 0;
      setRefinementHint(profileControl, "firmwareProfile", profileChoices);
      const requirements = selectionRequirements(selectedProfiles, filters);
      ["logging", "firmwareProfile", "mode", "install"].forEach(function (field) {
        const control = controls[field];
        if (control) control.closest("fieldset").hidden = requirements.hiddenFields.includes(field);
      });
      // With a broken link, even a single remaining choice must be explicitly
      // selected; do not let its otherwise hidden control become automatic.
      if (unresolvedLinkedChoices.length && profileControl) {
        profileControl.closest("fieldset").hidden = false;
      }
      const hardwareVariants = valuesForField("hardware");
      const hardwareVariantControl = root.querySelector(
        '[data-role="hardware-variant-control"]'
      );
      hardwareVariantControl.hidden = !filters.hardwareFamily ||
        hardwareVariants.length <= 1;
      const chipSummary = root.querySelector('[data-role="chip-family-summary"]');
      if (chipSummary) chipSummary.textContent = "Optional: chip family" +
        (filters.chipFamily ? " - " + labelFor("chipFamily", filters.chipFamily) : "");
      render();
      updateSelectionUrl();
      // Rebuilding the options must not interrupt native radio keyboard navigation.
      if (focusedChoice) {
        const control = controls[focusedChoice.field];
        const replacement = control && Array.from(control.querySelectorAll('input[type="radio"]'))
          .find(function (input) { return input.value === focusedChoice.value; });
        if (replacement) replacement.focus({ preventScroll: true });
      }
    }

    function render() {
      renderBootloader();
      result.hidden = true;
      missing.hidden = true;
      resultList.replaceChildren();
      if (unresolvedLinkedChoices.length) {
        const panel = root.querySelector('[data-role="bootloader"]');
        if (panel) panel.hidden = true;
        if (resultLink) resultLink.hidden = true;
        status.textContent = "A linked choice is unavailable. Choose an available firmware profile or clear all choices before downloading.";
        if (feedback) {
          feedback.hidden = false;
          feedback.dataset.state = "incomplete";
          feedback.querySelector('[data-role="filter-count"]').textContent = "Linked choice unavailable";
          feedback.querySelector('[data-role="filter-note"]').textContent = "Choose an available firmware profile or clear all choices to continue.";
        }
        return;
      }
      const requirements = selectionRequirements(selectionProfiles(), filters);
      const missingFields = requirements.missingFields;
      const cardOptions = {
        runtimeFields: requirements.hiddenFields,
        onSelectionChange: function (selection) {
          Object.keys(selection).forEach(function (field) {
            filters[field] = selection[field];
          });
          updateSelectionUrl();
        },
      };
      const matches = matchingProfiles();
      if (feedback) {
        const progress = selectionProgress(selectionProfiles(),
          Object.assign({}, filters, { install: requirements.installKind }));
        feedback.hidden = false;
        feedback.dataset.state = progress.state;
        feedback.querySelector('[data-role="filter-count"]').textContent = progress.title;
        feedback.querySelector('[data-role="filter-note"]').textContent = missingFields.length
          ? progress.note : "Matching files and install instructions are shown below.";
      }
      if (resultLink) resultLink.hidden = true;

      if (missingFields.length) {
        if (matches.length === 1) {
          status.textContent = "One firmware build remains. Confirm the hardware, role and any remaining install choice.";
        } else if (missingFields.length === CHOICE_FIELDS.length - 1 && !filters.chipFamily) {
          status.textContent = "Pick options in any order. " +
            matches.length + " compatible configurations are available.";
        } else {
          status.textContent = matches.length + " compatible configuration" +
            (matches.length === 1 ? " remains. " : "s remain. ") +
            "Choose " + missingFields.length + " more option" +
            (missingFields.length === 1 ? "" : "s") + " in any order.";
        }
        if (shouldShowCandidateResults(matches)) {
          const candidates = resolveProfileAssets(matches, requirements.installKind);
          candidates.sort((a, b) => profileOrder(a.profile) - profileOrder(b.profile));
          if (candidates.length) {
            status.textContent += " Possible files are shown below.";
            resultEyebrow.textContent = "Narrowed firmware candidates";
            resultTitle.textContent = "Possible firmware files";
            resultNote.textContent =
              "Confirm the remaining choices and the exact hardware before downloading.";
            resultNote.hidden = false;
            candidates.forEach(function (entry) {
              renderProfileCard(
                resultList,
                entry.profile,
                entry.asset,
                entry.installKind,
                filters,
                cardOptions
              );
            });
            result.hidden = false;
            if (resultLink) resultLink.hidden = false;
          }
        }
        return;
      }

      const installKind = requirements.installKind;
      const resolved = resolveProfileAssets(matches, installKind);
      if (!resolved.length) {
        missing.hidden = false;
        root.querySelector('[data-role="missing-text"]').textContent =
          "No exact file provides that installation method. Change the install method or one of the firmware options.";
        status.textContent = "No exact firmware file matched.";
        return;
      }

      status.textContent = resolved.length + " exact firmware configuration" +
        (resolved.length === 1 ? " matched." : "s matched.");
      resultEyebrow.textContent = "Exact firmware match";
      resultTitle.textContent = "Selected download";
      resultNote.textContent = "";
      resultNote.hidden = true;
      resolved.forEach(function (entry) {
        renderProfileCard(
          resultList,
          entry.profile,
          entry.asset,
          entry.installKind,
          filters,
          cardOptions
        );
      });
      result.hidden = false;
      if (resultLink) resultLink.hidden = false;
    }

    function renderBootloader() {
      const panel = root.querySelector('[data-role="bootloader"]');
      if (!panel) return;
      if (unresolvedLinkedChoices.length) {
        panel.hidden = true;
        return;
      }
      const hardware = filters.hardware;
      const chip = catalog.profiles.some(function (profile) {
        return profile.hardware === hardware && profile.chipFamily === "nrf52";
      }) ? "nrf52" : "";
      const matches = matchingProfiles();
      const bootloaderIncluded = matches.length > 0 && matches.every(function (profile) {
        return Boolean(profile.embeddedBootloader);
      });
      panel.hidden = chip !== "nrf52" || bootloaderIncluded;
      if (panel.hidden) return;
      const title = panel.querySelector('[data-role="bootloader-title"]');
      const content = panel.querySelector('[data-role="bootloader-content"]');
      content.replaceChildren();
      title.textContent = "Bootloader for " + humanizeHardware(hardware) +
        (bootloaderCatalog ? " - OTAFIX " + bootloaderCatalog.version : "");
      const loaderHardware = hardware === "Heltec_tower_v2" && matches.length &&
        matches.every(p => p.controls?.updateRequirements?.lora?.storage === "adaptive_internal_or_external_sd")
        ? "Heltec_tower_v2_sdcard" : hardware;
      const profile = bootloaderForHardware(bootloaderCatalog, loaderHardware, chip);
      if (profile) {
        content.appendChild(createElement("p", profile.label));
        const actions = createElement("div");
        actions.className = "firmware-picker-actions";
        const dfu = profile.files.bootloaderZip ?
          ["bootloaderZip", "Bootloader-only DFU ZIP"] : ["zip", "Bootloader + S140 DFU ZIP"];
        [["uf2", "Bootloader UF2"], dfu,
          ["hex", "Bootloader HEX (SWD)"]].forEach(function (item) {
          const link = createElement("a", item[1]);
          if (item[0] === "uf2") link.className = "firmware-picker-primary";
          link.href = profile.files[item[0]].url;
          actions.appendChild(link);
        });
        content.appendChild(actions);
        const guidance = profile.files.bootloaderZip ?
          "For Nordic DFU, use the bootloader-only ZIP with the matching S140 already installed. Back up first because you may need to reinstall your application. " :
          "This DFU ZIP includes the SoftDevice and bootloader. ";
        content.appendChild(createElement("p", guidance +
          "UF2 updates a compatible bootloader. Use HEX for SWD installation or recovery. " +
          "Ordinary application firmware preserves the installed bootloader. Separate with-bootloader firmware checks its embedded exact-board update after startup. Follow the release's migration instructions if your installed identity needs a recovery bridge."));
      } else if (bootloaderCatalog) {
        const unavailable = unavailableBootloaderForHardware(bootloaderCatalog, loaderHardware, chip);
        if (unavailable?.qualification?.status === "swd-only") {
          content.appendChild(createElement("p", unavailable.reason));
          const swd = createElement("a", "Find the separate SWD installer in the OTAFIX " + bootloaderCatalog.version + " release");
          swd.href = bootloaderCatalog.releaseUrl;
          content.appendChild(swd);
        } else {
          content.appendChild(createElement("p", unavailable ?
            "No verified OTAFIX " + bootloaderCatalog.version + " bootloader is available for this board. Application-only firmware keeps the installed bootloader. " + unavailable.reason :
            "No verified bootloader download matches this exact hardware in the current catalog. Check the release notes for board support."));
        }
        if (unavailable && Object.hasOwn(PREVIEW_QSPI_LOADERS, hardware.toLowerCase())) {
          const preview = createElement("a", "OTAFIX 2.4.13-preview.1 for " + PREVIEW_QSPI_LOADERS[hardware.toLowerCase()] +
            " (hardware untested)");
          preview.href = "https://github.com/" + BOOTLOADER_REPO + "/releases/tag/v0.11.0-OTAFIX2.4.13-preview.1";
          content.appendChild(preview);
        }
      }
      if (bootloaderNotice) content.appendChild(createElement("p", bootloaderNotice));
      const notes = createElement("a", "Bootloader release notes and migration instructions");
      notes.href = bootloaderCatalog ? bootloaderCatalog.releaseUrl : BOOTLOADER_RELEASE_URL;
      content.appendChild(notes);
    }

    function renderSearch() {
      assetResults.replaceChildren();
      const query = search.value.trim().toLowerCase();
      if (query.length < 2) return;
      const matches = catalog.rows.filter(function (row) {
        return row.name.toLowerCase().includes(query);
      }).sort(function (a, b) {
        const byLength = a.name.length - b.name.length;
        return byLength || a.name.localeCompare(b.name);
      }).slice(0, 80);
      if (!matches.length) {
        assetResults.appendChild(
          createElement("p", "No current release filename matched.")
        );
        return;
      }
      const list = createElement("ul");
      list.className = "firmware-asset-list";
      matches.forEach(function (row) {
        const item = createElement("li");
        const link = createElement("a", row.name);
        link.href = row.url || row.releaseUrl;
        item.appendChild(link);
        const meta = createElement(
          "span",
          row.releaseName + " - " + formatBytes(row.size)
        );
        meta.className = "firmware-asset-meta";
        item.appendChild(meta);
        list.appendChild(item);
      });
      assetResults.appendChild(list);
    }

    form.addEventListener("change", function (event) {
      const target = event.target;
      const field = target.dataset.choiceField || target.dataset.field;
      if (field === "firmwareProfile") {
        const chosen = firmwareProfileFilters(target.value);
        if (!chosen) return;
        if (target.value) unresolvedLinkedChoices = [];
        if (!unresolvedLinkedChoices.length && linkStatus) linkStatus.textContent = "";
        PROFILE_FIELDS.forEach(function (part) { filters[part] = chosen[part]; });
        refreshFacets();
        return;
      }
      if (!FACET_FIELDS.includes(field)) return;
      if (["hardwareFamily", "hardware", "role", "chipFamily"].includes(field)) rakToggle.checked = false;
      if (!unresolvedLinkedChoices.length && linkStatus) linkStatus.textContent = "";
      if (field === "chipFamily") {
        automaticChipFamily = false;
        // A deliberate family switch takes precedence over an old board.
        if (target.value && !matchingProfiles("chipFamily").some(function (profile) {
          return profile.chipFamily === target.value;
        })) {
          filters.hardwareFamily = "";
          filters.hardware = "";
        }
      }
      if (field === "hardwareFamily" || field === "hardware") {
        automaticChipFamily = true;
      }
      if (field === "hardwareFamily") filters.hardware = "";
      filters[field] = target.value;
      refreshFacets();
    });
    form.addEventListener("reset", function (event) {
      event.preventDefault();
      if (!catalog.profiles.length) return;
      unresolvedLinkedChoices = [];
      automaticChipFamily = false;
      showBothSensorProfiles = true;
      rakToggle.checked = false;
      sensorOptions.open = false;
      if (linkStatus) linkStatus.textContent = "";
      FACET_FIELDS.forEach(function (field) {
        filters[field] = "";
      });
      refreshFacets();
    });
    search.addEventListener("input", renderSearch);

    const endpoint = "https://api.github.com/repos/" +
      encodeURIComponent(repo.split("/")[0]) + "/" +
      encodeURIComponent(repo.split("/")[1]) +
      "/releases";
    const embeddedElement = document.getElementById("firmware-picker-data");
    const embedded = embeddedElement ? JSON.parse(embeddedElement.textContent) : null;
    const bootloaderUrl = root.getAttribute("data-bootloaders-url");
    const bootloaderManifestRequest = embedded ? Promise.resolve(embedded.bootloaders) :
      bootloaderUrl ? fetch(bootloaderUrl).then(function (response) {
        if (!response.ok) throw new Error("Bootloader catalog HTTP " + response.status);
        return response.json();
      }) : Promise.resolve(null);
    const bootloaderReleaseRequest = embedded ? Promise.resolve(null) :
      fetch("https://api.github.com/repos/" + BOOTLOADER_REPO + "/releases/latest",
        { headers: { Accept: "application/vnd.github+json" } }).then(function (response) {
          return response.ok ? response.json() : null;
        }).catch(function () { return null; });
    Promise.all([bootloaderManifestRequest, bootloaderReleaseRequest]).then(function (data) {
      bootloaderCatalog = buildBootloaderCatalog(data[0], data[1]);
      bootloaderNotice = embedded ? "Bootloader release included in this saved picker." :
        data[1] ? "" : "Could not check for a newer bootloader release. Downloads are for the version shown above.";
      renderBootloader();
    }).catch(function () {
      bootloaderNotice = "Bootloader downloads could not be loaded. Open the release notes below.";
      renderBootloader();
    });
    let releaseRequest;
    let snapshotRequest;
    let inventoryRequest;
    const controlsRequests = {};
    function releasesForPicker() {
      if (!releaseRequest) {
        releaseRequest = (embedded ? Promise.resolve(embedded.releases) :
          fetchAllReleases(endpoint, fetch)).catch(function (error) {
          releaseRequest = null;
          throw error;
        });
      }
      return releaseRequest;
    }
    function controlsForVersion(version) {
      if (embedded) return Promise.resolve(embedded.controls);
      if (!controlsRequests[version]) {
        const historicalControls = {
          "1.19.0.1": "data-cascade-11901-controls-url",
          "1.18.0.2": "data-previous-controls-url",
          "1.18.0.1": "data-legacy-controls-url",
        };
        const url = root.getAttribute(historicalControls[version] || "data-controls-url");
        controlsRequests[version] = (url ? fetch(url).then(function (response) {
          if (!response.ok) throw new Error("Firmware details are unavailable");
          return response.json();
        }) : Promise.reject(new Error("Firmware details are unavailable"))).catch(function (error) {
          delete controlsRequests[version];
          throw error;
        });
      }
      return controlsRequests[version];
    }
    function localPickerJson(attribute) {
      const sourceUrl = root.getAttribute(attribute);
      return Promise.resolve().then(function () {
          if (!sourceUrl) return null;
          const base = new URL(global.location.href);
          const url = new URL(sourceUrl, base);
          // Firmware metadata must come from this documentation site.
          if (url.origin !== base.origin || !/^https?:$/.test(url.protocol)) return null;
          const controller = typeof AbortController === "function" ? new AbortController() : null;
          let timeout;
          const deadline = new Promise(function (resolve) {
            timeout = setTimeout(function () {
              if (controller) controller.abort();
              resolve(null);
            }, 5000);
          });
          const request = fetch(url.href, controller ? { signal: controller.signal } : undefined)
            .then(function (response) { return response.ok ? response.json() : null; })
            .catch(function () { return null; });
          return Promise.race([request, deadline]).finally(function () { clearTimeout(timeout); });
        }).catch(function () { return null; });
    }
    function snapshotForPicker() {
      if (!snapshotRequest) snapshotRequest = localPickerJson("data-snapshot-url");
      return snapshotRequest;
    }
    function inventoryForPicker() {
      if (!inventoryRequest) inventoryRequest = localPickerJson("data-inventory-url");
      return inventoryRequest;
    }
    function loadRelease(version) {
      const loadId = ++releaseLoadId;
      selectedRelease = version;
      if (releaseSelector) releaseSelector.value = version;
      catalog = { releaseSet: null, rows: [], profiles: [] };
      form.inert = true;
      result.hidden = true;
      resultList.replaceChildren();
      assetResults.replaceChildren();
      missing.hidden = true;
      if (resultLink) resultLink.hidden = true;
      if (shareLink) shareLink.hidden = true;
      if (copyLinkButton) copyLinkButton.disabled = true;
      const bootloaderPanel = root.querySelector('[data-role="bootloader"]');
      if (bootloaderPanel) bootloaderPanel.hidden = true;
      releaseSetStatus.textContent = "Loading firmware version " + version + "...";
      status.textContent = "Loading firmware version " + version + "...";
      if (!Object.prototype.hasOwnProperty.call(releaseFamilies, version)) {
        releaseSetStatus.textContent = "The requested firmware version is unavailable.";
        status.textContent = "Choose an available firmware version.";
        return;
      }
      Promise.all([snapshotForPicker(), controlsForVersion(version), inventoryForPicker()])
      .then(function (data) {
        if (loadId !== releaseLoadId) return;
        const requestedTag = releaseFamilies[version];
        if (!data[1] || data[1].familyTag !== requestedTag || data[1].source !== releaseSources[version]) {
          throw new Error("Firmware details do not match the selected version");
        }
        const compact = snapshotReleasesForFamily(data[0], requestedTag, data[1].source, repo, data[1], data[2]);
        return (compact ? Promise.resolve(compact) : releasesForPicker()).then(function (releases) {
          if (loadId !== releaseLoadId) return null;
          let next;
          try { next = buildCatalog(releases, data[1], requestedTag); }
          catch (error) {
            if (!compact) throw error;
            return releasesForPicker().then(function (live) {
              return loadId === releaseLoadId ? buildCatalog(live, data[1], requestedTag) : null;
            });
          }
          if (compact && (!next.releaseSet || !next.profiles.length)) {
            return releasesForPicker().then(function (live) {
              return loadId === releaseLoadId ? buildCatalog(live, data[1], requestedTag) : null;
            });
          }
          return next;
        });
      })
      .then(function (next) {
        if (!next || loadId !== releaseLoadId) return;
        catalog = next;
        if (!catalog.releaseSet || !catalog.profiles.length) {
          throw new Error(catalog.unavailableL1OneWattProfiles ?
            "Wio Tracker L1 1W storage or update metadata could not be verified; refresh or check the release" :
            "no complete release family was found");
        }
        const set = catalog.releaseSet;
        releaseSetStatus.replaceChildren();
        releaseSetStatus.appendChild(
          createElement(
            "strong",
            set.name + (set.prerelease ? " - prerelease" : "")
          )
        );
        releaseSetStatus.appendChild(document.createTextNode(
          " | " + catalog.profiles.length + " configurations | " +
          catalog.rows.length + " firmware files | " +
          set.releases.length + " release pages"
        ));
        if (set.url) {
          releaseSetStatus.appendChild(document.createTextNode(" | "));
          const link = createElement("a", "open primary release");
          link.href = set.url;
          releaseSetStatus.appendChild(link);
        }
        if (catalog.unavailableL1OneWattProfiles) {
          releaseSetStatus.appendChild(document.createTextNode(
            " | Some Wio Tracker L1 1W choices are unavailable because storage or update metadata could not be verified. Refresh or check the release."));
        }
        clearButton.disabled = false;
        form.inert = false;
        restoreSelectionUrl();
        renderSearch();
      })
      .catch(function (error) {
        if (loadId !== releaseLoadId) return;
        status.textContent =
          "Could not load the GitHub release catalog: " + error.message;
        releaseSetStatus.textContent = "Firmware version " + version + " is unavailable.";
        missing.hidden = false;
        root.querySelector('[data-role="missing-text"]').textContent =
          "Open the release collection and search for the exact hardware name.";
      });
    }
    if (releaseSelector && !embedded) {
      releaseVersionActive = true;
      releaseSelector.disabled = false;
      releaseSelector.addEventListener("change", function () {
        const url = new URL(global.location.href);
        url.searchParams.set("release", releaseSelector.value);
        global.history.replaceState(global.history.state, "", url.href);
        loadRelease(releaseSelector.value);
      });
      loadRelease(selectedRelease);
    } else {
      // Standalone embedded pickers retain their self-contained release.
      const releaseControl = root.querySelector('[data-role="release-control"]');
      if (releaseControl) releaseControl.hidden = true;
      releasesForPicker().then(function (releases) {
        return controlsForVersion(selectedRelease).then(function (metadata) {
          catalog = buildCatalog(releases, metadata);
          if (!catalog.releaseSet || !catalog.profiles.length) {
            throw new Error(catalog.unavailableL1OneWattProfiles ?
              "Wio Tracker L1 1W storage or update metadata could not be verified; refresh or check the release" :
              "no complete release family was found");
          }
          const set = catalog.releaseSet;
          releaseSetStatus.replaceChildren();
          releaseSetStatus.appendChild(createElement("strong", set.name + (set.prerelease ? " - prerelease" : "")));
          releaseSetStatus.appendChild(document.createTextNode(" | " + catalog.profiles.length +
            " configurations | " + catalog.rows.length + " firmware files | " + set.releases.length + " release pages"));
          if (set.url) {
            releaseSetStatus.appendChild(document.createTextNode(" | "));
            const link = createElement("a", "open primary release");
            link.href = set.url;
            releaseSetStatus.appendChild(link);
          }
          if (catalog.unavailableL1OneWattProfiles) {
            releaseSetStatus.appendChild(document.createTextNode(
              " | Some Wio Tracker L1 1W choices are unavailable because storage or update metadata could not be verified. Refresh or check the release."));
          }
          clearButton.disabled = false;
          restoreSelectionUrl();
        });
      }).catch(function (error) {
        status.textContent = "Could not load the GitHub release catalog: " + error.message;
        missing.hidden = false;
        root.querySelector('[data-role="missing-text"]').textContent =
          "Open the release collection and search for the exact hardware name.";
      });
    }
  }

  const api = Object.freeze({
    buildBootloaderCatalog: buildBootloaderCatalog,
    bootloaderForHardware: bootloaderForHardware,
    unavailableBootloaderForHardware: unavailableBootloaderForHardware,
    FILTER_FIELDS: FILTER_FIELDS,
    FACET_FIELDS: FACET_FIELDS,
    PROFILE_FIELDS: PROFILE_FIELDS,
    ROLE_LABELS: ROLE_LABELS,
    LOGGING_LABELS: LOGGING_LABELS,
    OTA_LABELS: OTA_LABELS,
    MODE_LABELS: MODE_LABELS,
    FEATURE_LABELS: FEATURE_LABELS,
    INSTALL_LABELS: INSTALL_LABELS,
    CANDIDATE_RESULT_LIMIT: CANDIDATE_RESULT_LIMIT,
    selectReleaseSet: selectReleaseSet,
    fetchAllReleases: fetchAllReleases,
    snapshotReleasesForFamily: snapshotReleasesForFamily,
    flattenReleaseAssets: flattenReleaseAssets,
    parseFirmwareAsset: parseFirmwareAsset,
    parseTargetProfile: parseTargetProfile,
    applyFullCompanionCapabilities: applyFullCompanionCapabilities,
    applyMergedRak4631RepeaterCapabilities:
      applyMergedRak4631RepeaterCapabilities,
    applyMergedStandardUsbLoggingCapabilities:
      applyMergedStandardUsbLoggingCapabilities,
    applyDualCdcFullCompanionCapabilities: applyFullCompanionCapabilities,
    applyNrf52FullCompanionCapabilities:
      applyFullCompanionCapabilities,
    canonicalHardware: canonicalHardware,
    omitTransportsReplacedByFull: omitTransportsReplacedByFull,
    omitLegacyObserverCompatibilityProfiles:
      omitLegacyObserverCompatibilityProfiles,
    omitStationG3SlotDuplicates: omitStationG3SlotDuplicates,
    t114AutoDisplayProfile: t114AutoDisplayProfile,
    combinedPicoCompanion: combinedPicoCompanion,
    releaseBoundControl: releaseBoundControl,
    omitConsolidatedProfiles: omitConsolidatedProfiles,
    recommendedProfiles: recommendedProfiles,
    rakSensorSelection: rakSensorSelection,
    optionalAutoDisplayProfile: optionalAutoDisplayProfile,
    omitT114DisplayDuplicates: omitT114DisplayDuplicates,
    omitTransportsReplacedByDualCdcFull:
      omitTransportsReplacedByFull,
    omitNrf52TransportsReplacedByFull:
      omitTransportsReplacedByFull,
    hardwareFamilyFor: hardwareFamilyFor,
    humanizeHardwareVariant: humanizeHardwareVariant,
    buildCatalog: buildCatalog,
    profileMatches: profileMatches,
    profileFieldValues: profileFieldValues,
    profileMatchesFacets: profileMatchesFacets,
    facetValues: facetValues,
    uniqueValues: uniqueValues,
    firmwareProfileValue: firmwareProfileValue,
    firmwareProfileFilters: firmwareProfileFilters,
    firmwareProfileLabel: firmwareProfileLabel,
    firmwareProfileChoices: firmwareProfileChoices,
    selectionProgress: selectionProgress,
    choicesUseSameFirmware: choicesUseSameFirmware,
    selectionRequirements: selectionRequirements,
    selectionUrl: selectionUrl,
    shortSelectionUrl: shortSelectionUrl,
    selectionFromUrl: selectionFromUrl,
    canonicalAsset: canonicalAsset,
    resolveProfileAssets: resolveProfileAssets,
    shouldShowCandidateResults: shouldShowCandidateResults,
    runtimeDirections: runtimeDirections,
    runtimePanelDirections: runtimePanelDirections,
    renderRuntimeDirections: renderRuntimeDirections,
    renderProfileCard: renderProfileCard,
    boardNotes: boardNotes,
    installSteps: installSteps,
    migrationReleaseUrl: migrationReleaseUrl,
    migrationPackageForProfile: migrationPackageForProfile,
    migrationAssetsForProfile: migrationAssetsForProfile,
    migrationLinks: migrationLinks,
    humanizeHardware: humanizeHardware,
    hardwareChoiceLabel: hardwareChoiceLabel,
    humanizeVariant: humanizeVariant,
    labelFor: labelFor,
    formatBytes: formatBytes,
  });

  if (typeof module !== "undefined" && module.exports) module.exports = api;
  global.MeshCoreFirmwarePicker = api;

  if (typeof document !== "undefined") {
    document.addEventListener("DOMContentLoaded", function () {
      document.querySelectorAll("[data-firmware-picker]").forEach(initPicker);
    });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
