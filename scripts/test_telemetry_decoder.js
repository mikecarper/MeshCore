"use strict";

const assert = require("assert");
const fs = require("fs");
const os = require("os");
const path = require("path");
const vm = require("vm");
const { spawnSync } = require("child_process");
const decoder = require("../docs/_javascript/telemetry_decoder.js");

let passed = 0;

function test(name, callback) {
  callback();
  passed += 1;
  process.stdout.write(`ok ${passed} - ${name}\n`);
}

function assertDecoderError(callback, pattern) {
  assert.throws(
    callback,
    (error) => error instanceof decoder.TelemetryDecodeError && pattern.test(error.message)
  );
}

const TEMPERATURE_PACKET =
  "3E00545442311122334455667788800092651E0008000102354A4E5082";
const VOLTAGE_PACKET =
  "3E00545642311122334455667788800092651E000800010264C8FEFFDC";
const EXTERNAL_VOLTAGE_PACKET =
  "3E00495642311122334455667788800092651E00020800000004019026927109C427107FFF";

function pack15(codes) {
  const output = Buffer.alloc(Math.ceil((codes.length * 15) / 8));
  let bitOffset = 0;
  codes.forEach((code) => {
    for (let bit = 14; bit >= 0; bit -= 1, bitOffset += 1) {
      if (code & (1 << bit)) {
        output[Math.floor(bitOffset / 8)] |= 1 << (7 - (bitOffset % 8));
      }
    }
  });
  return output;
}

// Independent MSB-first encoder for the 0x17 summary wire vectors.
function extremaBytes(series, rows, options = {}) {
  const width = 8;
  const missing = 0;
  const header = Buffer.from([0x17, 1, series, 0, 30, 0, 0, 0, 0]);
  header.writeUInt32LE(options.epoch ?? 1704067200, 5);
  const out = Buffer.alloc(Math.ceil((7 * (14 + 6 * width)) / 8));
  let offset = 0;
  function put(value, bits) {
    for (let n = bits - 1; n >= 0; --n, ++offset) {
      out[Math.floor(offset / 8)] |= ((value >> n) & 1) << (7 - offset % 8);
    }
  }
  for (let day = 0; day < 7; ++day) {
    const row = rows[day] || { min: 127, max: 127,
      low: [missing, missing, missing], high: [missing, missing, missing] };
    put(row.min, 7); put(row.max, 7);
    for (const code of [...row.low, ...row.high]) put(code, width);
  }
  return Buffer.concat([header, out]);
}

function extremaReply(series, rows, options) {
  return `> ${extremaBytes(series, rows, options).toString("base64")}`;
}

function combinedExtremaBytes(rows, options = {}) {
  const header = Buffer.from([0x18, 1, 30, 0, 0, 0, 0]);
  header.writeUInt32LE(options.epoch ?? 1704067200, 3);
  const out = Buffer.alloc(105);
  let offset = 0;
  function put(value, bits) {
    for (let n = bits - 1; n >= 0; --n, ++offset) {
      out[Math.floor(offset / 8)] |= ((value >> n) & 1) << (7 - offset % 8);
    }
  }
  for (let day = 0; day < 7; ++day) for (const type of ["temperature", "voltage"]) {
    const row = rows[day]?.[type] || { min: 63, max: 63, low: [0, 0, 0], high: [0, 0, 0] };
    put(row.min, 6); put(row.max, 6);
    for (const code of [...row.low, ...row.high]) put(code, 8);
  }
  assert.strictEqual(offset, 840);
  return Buffer.concat([header, out]);
}

function externalPage(epoch, channel, codes) {
  const header = Buffer.alloc(8);
  header[0] = 0x14;
  header.writeUInt32LE(epoch, 1);
  header[5] = 30;
  header[6] = codes.length;
  header[7] = channel;
  return `> ${Buffer.concat([header, pack15(codes)]).toString("base64")}`;
}

function externalPacket(epoch, channel, codes) {
  const header = Buffer.alloc(20);
  header.write("IVB1", 0, "ascii");
  Buffer.from("1122334455667788", "hex").copy(header, 4);
  header.writeUInt32LE(epoch, 12);
  header.writeUInt16LE(30, 16);
  header[18] = channel;
  header[19] = codes.length;
  return Buffer.concat([
    Buffer.from("3e00", "hex"), header, pack15(codes),
  ]).toString("hex").toUpperCase();
}

function pack5(codes) {
  const output = Buffer.alloc(Math.ceil(codes.length * 5 / 8));
  codes.forEach((code, index) => {
    for (let bit = 0; bit < 5; bit += 1) {
      const offset = index * 5 + bit;
      output[offset >> 3] |= ((code >> (4 - bit)) & 1) << (7 - (offset % 8));
    }
  });
  return output;
}

function noisePageBytes(epoch, profile, codes, interval = 15) {
  const header = Buffer.alloc(7);
  header[0] = profile === 1 ? 0x15 : 0x16;
  header.writeUInt32LE(epoch, 1);
  header[5] = interval;
  header[6] = codes.length;
  return Buffer.concat([header, pack5(codes)]);
}

function noisePage(epoch, profile, codes, interval = 15) {
  return `> ${noisePageBytes(epoch, profile, codes, interval).toString("base64")}`;
}

function noisePacketBytes(epoch, profile, codes, interval = 15,
                          source = "1122334455667788") {
  const header = Buffer.alloc(19);
  header.write(profile === 1 ? "N1B1" : "N2B1", 0, "ascii");
  Buffer.from(source, "hex").copy(header, 4);
  header.writeUInt32LE(epoch, 12);
  header.writeUInt16LE(interval, 16);
  header[18] = codes.length;
  return Buffer.concat([header, pack5(codes)]);
}

// Run the real browser entry point. The DOM boundary starts with the empty host
// shipped in Markdown and exposes only controls inserted by the actual script.
function browserFixture(readyState = "complete") {
  const fields = new Map();
  const examples = new Map();
  const downloads = [];
  const blobs = new Map();
  const events = new Map();
  function element(tagName = "div", attributes = {}) {
    const handlers = new Map();
    return {
      tagName, value: "", checked: false, hidden: false, textContent: "", children: [],
      classList: { add() {} },
      getAttribute(name) { return attributes[name] ?? null; },
      setAttribute(name, value) { attributes[name] = value; },
      addEventListener(name, callback) { handlers.set(name, callback); },
      emit(name, event = {}) {
        assert.ok(handlers.has(name), `Missing ${name} handler on ${tagName}`);
        return handlers.get(name)(event);
      },
      append(...children) { this.children.push(...children); },
      appendChild(child) { this.children.push(child); },
      replaceChildren(...children) { this.children = children; },
      focus() { this.focused = true; },
      click() {
        downloads.push({ filename: this.download, blob: blobs.get(this.href) });
      },
      remove() {},
    };
  }
  const root = element();
  let markup = "<p>Enable JavaScript on the documentation website to use the decoder.</p>";
  Object.defineProperty(root, "innerHTML", {
    get() { return markup; },
    set(value) {
      markup = value;
      fields.clear(); examples.clear();
      for (const match of value.matchAll(/<([a-z][a-z0-9]*)\b([^>]*)>/gi)) {
        const attributes = Object.fromEntries(
          Array.from(match[2].matchAll(/([\w-]+)="([^"]*)"/g), (item) => [item[1], item[2]])
        );
        const node = element(match[1], attributes);
        node.hidden = /(?:^|\s)hidden(?:\s|$)/.test(match[2]);
        if (attributes["data-role"]) fields.set(attributes["data-role"], node);
        if (attributes["data-telemetry-example"]) {
          examples.set(attributes["data-telemetry-example"], node);
        }
      }
    },
  });
  root.querySelector = (selector) => {
    const match = selector.match(/^\[data-role='([^']+)'\]$/);
    return match ? fields.get(match[1]) ?? null : null;
  };
  root.querySelectorAll = (selector) => selector === "[data-telemetry-example]"
    ? Array.from(examples.values()) : [];
  const context = {
    atob: globalThis.atob, URLSearchParams, location: { search: "" },
    Blob: class { constructor(parts, options) { this.parts = parts; this.options = options; } },
    URL: {
      createObjectURL(blob) { const url = `blob:${blobs.size}`; blobs.set(url, blob); return url; },
      revokeObjectURL(url) { blobs.delete(url); },
    },
    document: {
      readyState, body: element("body"), createElement: element,
      createElementNS: (_namespace, tagName) => element(tagName),
      querySelector: (selector) => selector === "[data-telemetry-decoder]" ? root : null,
      addEventListener: (name, callback) => events.set(name, callback),
    },
  };
  vm.runInNewContext(fs.readFileSync(
    path.join(__dirname, "../docs/_javascript/telemetry_decoder.js"), "utf8"
  ), context);
  return { root, fields, examples, downloads, boot() { events.get("DOMContentLoaded")(); } };
}

test("GitHub readers can open the hosted decoder from its packet section", () => {
  const documentation = fs.readFileSync(
    path.join(__dirname, "../docs/telemetry_decoder.md"), "utf8"
  );
  const hostedDecoder =
    "https://mikecarper.github.io/MeshCore/telemetry_decoder/#decode-a-packet";
  const introduction = documentation.split(/^## /m)[0];
  assert.ok(introduction.includes(
    'class="meshcore-hosted-doc-link"><a href="https://mikecarper.github.io/MeshCore/telemetry_decoder/"'
  ), "The source-visible banner must link to the canonical hosted page.");
  assert.ok(!introduction.includes(hostedDecoder),
    "The introduction must use the banner that disappears on the official host.");
  const packetSection = documentation.split("## Decode a packet\n")[1]
    .split(/^## /m)[0];
  assert.ok(packetSection.includes(`href="${hostedDecoder}"`),
    "The GitHub #decode-a-packet anchor must lead readers to the working tool.");
  assert.match(documentation, /GitHub's Markdown preview[\s\S]*cannot run/);
  assert.doesNotMatch(documentation, /<(?:textarea|input|button)\b/i,
    "GitHub Markdown must not display a browser-only form.");
  assert.match(documentation, /<div class="telemetry-tool" data-telemetry-decoder>/);
  const configuration = fs.readFileSync(path.join(__dirname, "../mkdocs.yml"), "utf8");
  assert.match(configuration, /^\s+- _javascript\/telemetry_decoder\.js\?v=\S+$/m,
    "A versioned script prevents the old cached script from using the new empty host.");
});

test("decoder and CLI commands come before the detailed reference", () => {
  const documentation = fs.readFileSync(
    path.join(__dirname, "../docs/telemetry_decoder.md"), "utf8"
  );
  const headings = Array.from(documentation.matchAll(/^## (.+)$/gm), match => match[1].trim());
  assert.deepStrictEqual(headings.slice(0, 3), [
    "Decode a packet", "CLI history pages", "Send raw telemetry packets",
  ]);
});

test("browser initialization creates the form and wires every example", () => {
  const fixture = browserFixture();
  assert.match(fixture.root.innerHTML, /<textarea[\s\S]*data-role="input"/);
  for (const [example, count] of [
    ["packetTemperature", 8], ["packetVoltage", 8],
    ["packetExternalVoltage", 8], ["externalVoltage", 48],
    ["packetNoise", 8], ["noiseSecondary", 8],
    ["dailyExtrema", 14],
    ["combinedExtrema", 28],
  ]) {
    fixture.examples.get(example).emit("click");
    assert.strictEqual(fixture.fields.get("results").hidden, false,
      fixture.fields.get("error").textContent);
    assert.strictEqual(fixture.fields.get("error").hidden, true);
    assert.strictEqual(fixture.fields.get("table").children[1].children.length, count);
  }
});

test("browser form waits for DOM ready and preserves decode, clear and CSV", () => {
  const fixture = browserFixture("loading");
  assert.strictEqual(fixture.fields.size, 0);
  fixture.boot();
  fixture.fields.get("input").value = VOLTAGE_PACKET;
  let prevented = false;
  fixture.fields.get("input").emit("keydown", {
    key: "Enter", ctrlKey: true, preventDefault() { prevented = true; },
  });
  assert.strictEqual(prevented, true);
  fixture.fields.get("download").emit("click");
  assert.strictEqual(fixture.downloads.length, 1);
  assert.strictEqual(fixture.downloads[0].filename,
    "meshcore-telemetry-1122334455667788-voltage.csv");
  const csv = fixture.downloads[0].blob.parts.join("");
  assert.match(csv, /2\.86 V/);
  assert.strictEqual(csv.split("\r\n").length, 9);
  fixture.fields.get("clear").emit("click");
  assert.strictEqual(fixture.fields.get("input").value, "");
  assert.strictEqual(fixture.fields.get("results").hidden, true);
  fixture.fields.get("input").value = "not a telemetry packet";
  fixture.fields.get("decode").emit("click");
  assert.strictEqual(fixture.fields.get("error").hidden, false);
  fixture.examples.get("packetTemperature").emit("click");
  assert.strictEqual(fixture.fields.get("error").hidden, true);
  assert.strictEqual(fixture.fields.get("results").hidden, false);
});

test("decodes complete analyzer temperature packet hex", () => {
  const decoded = decoder.decodeRawTelemetryHex(TEMPERATURE_PACKET);
  assert.strictEqual(decoded.kind, "temperature");
  assert.strictEqual(decoded.typeCode, "TTB1");
  assert.strictEqual(decoded.sourceId, "1122334455667788");
  assert.strictEqual(decoded.firstEpoch, 1704067200);
  assert.strictEqual(decoded.intervalMinutes, 30);
  assert.strictEqual(decoded.count, 8);
  assert.strictEqual(decoded.packet.routeName, "direct");
  assert.strictEqual(decoded.packet.payloadType, 0x0f);
  assert.strictEqual(decoded.packet.hopCount, 0);
  assert.deepStrictEqual(
    decoded.rows.map((row) => [row.status, row.valueC]),
    [
      ["Missing", null],
      ["Below range", null],
      ["Above range", null],
      ["Value", 0],
      ["Value", 21],
      ["Value", 25],
      ["Value", 27],
      ["Value", 77],
    ]
  );
});

test("decodes analyzer voltage packet and exact voltage codes", () => {
  const decoded = decoder.decodeTelemetry(VOLTAGE_PACKET.toLowerCase());
  assert.strictEqual(decoded.kind, "voltage");
  assert.strictEqual(decoded.typeCode, "TVB1");
  assert.deepStrictEqual(
    decoded.rows.map((row) => [row.status, row.millivolts]),
    [
      ["Missing", null],
      ["Below range", null],
      ["Value", 1880],
      ["Value", 2860],
      ["Value", 3860],
      ["Value", 4400],
      ["Above range", null],
      ["Value", 4060],
    ]
  );
});

test("decodes full-range I2C voltage packets", () => {
  const decoded = decoder.decodeTelemetry(EXTERNAL_VOLTAGE_PACKET);
  assert.strictEqual(decoded.kind, "external-voltage");
  assert.strictEqual(decoded.typeCode, "IVB1");
  assert.strictEqual(decoded.channel, 2);
  assert.strictEqual(decoded.count, 8);
  assert.deepStrictEqual(
    decoded.rows.map((row) => [row.status, row.millivolts]),
    [
      ["Missing", null],
      ["Value", 20],
      ["Value", 1000],
      ["Value", 12340],
      ["Value", 100000],
      ["Value", 200000],
      ["Value", 400000],
      ["Value", 655340],
    ]
  );
});

test("decodes and merges four I2C voltage CLI pages", () => {
  const firstEpoch = 1704067200;
  const pages = [];
  for (let page = 3; page >= 0; page -= 1) {
    const codes = Array.from(
      { length: 48 }, (_, index) => page * 48 + index + 1
    );
    pages.push(externalPage(firstEpoch + page * 48 * 1800, 7, codes));
  }
  const decoded = decoder.decodeTelemetry(pages.join("\n"));
  assert.strictEqual(decoded.kind, "external-voltage");
  assert.strictEqual(decoded.channel, 7);
  assert.strictEqual(decoded.count, 192);
  assert.strictEqual(decoded.pageCount, 4);
  assert.strictEqual(decoded.rows[0].millivolts, 20);
  assert.strictEqual(decoded.rows[191].millivolts, 3840);
  const csv = decoder.modelToCsv(decoder.tableModel(decoded, false));
  assert.strictEqual(csv.split("\r\n").length, 193);
});

test("merges sequential IVB1 chunks but rejects mixed channels", () => {
  const firstEpoch = 1704067200;
  const first = externalPacket(firstEpoch, 2, [1, 2, 3]);
  const second = externalPacket(firstEpoch + 3 * 1800, 2, [4, 5, 6]);
  const decoded = decoder.decodeTelemetry(`${second}\n${first}`);
  assert.strictEqual(decoded.count, 6);
  assert.strictEqual(decoded.pageCount, 2);
  assert.deepStrictEqual(
    decoded.rows.map((row) => row.millivolts),
    [20, 40, 60, 80, 100, 120]
  );
  assertDecoderError(
    () => decoder.decodeTelemetry(
      `${first}\n${externalPacket(firstEpoch + 3 * 1800, 3, [4, 5, 6])}`
    ),
    /same type, source, channel, and interval/
  );
});

test("accepts payload-only spaced hex", () => {
  const payload = TEMPERATURE_PACKET.slice(4).match(/.{2}/g).join(" ");
  const decoded = decoder.decodeRawTelemetryHex(payload);
  assert.strictEqual(decoded.payloadOffset, 0);
  assert.strictEqual(decoded.packet, null);
  assert.strictEqual(decoded.sourceId, "1122334455667788");
});

test("extracts raw hex from a quoted analyzer-style field", () => {
  const decoded = decoder.decodeTelemetry(`{\n  "raw": "${VOLTAGE_PACKET}"\n}`);
  assert.strictEqual(decoded.kind, "voltage");
  assert.strictEqual(decoded.packet.isRawCustom, true);
});

test("recognizes a routed packet and its path", () => {
  const routed = `3E4212345678${TEMPERATURE_PACKET.slice(4)}`;
  const decoded = decoder.decodeRawTelemetryHex(routed);
  assert.strictEqual(decoded.packet.routeName, "direct");
  assert.strictEqual(decoded.packet.hopCount, 2);
  assert.strictEqual(decoded.packet.pathHashBytes, 2);
  assert.strictEqual(decoded.payloadOffset, 6);
});

test("retains legacy CLI Base64 decoding", () => {
  const decoded = decoder.decodeTelemetry(decoder.EXAMPLES.voltage.reply);
  assert.strictEqual(decoded.kind, "voltage");
  assert.strictEqual(decoded.count, 48);
  assert.strictEqual(decoded.format, undefined);
});

test("rejects unrelated, truncated, and ambiguous hex", () => {
  assertDecoderError(
    () => decoder.decodeRawTelemetryHex("00000000000000000000000000000000000000"),
    /does not contain TTB1, TVB1, IVB1, N1B1, or N2B1/
  );
  assertDecoderError(
    () => decoder.decodeRawTelemetryHex(TEMPERATURE_PACKET.slice(0, -2)),
    /payload bytes are missing/
  );
  assertDecoderError(
    () => decoder.decodeRawTelemetryHex(`${TEMPERATURE_PACKET}${VOLTAGE_PACKET}`),
    /More than one telemetry snapshot/
  );
});

test("exports raw telemetry rows as CSV", () => {
  const decoded = decoder.decodeRawTelemetryHex(VOLTAGE_PACKET);
  const csv = decoder.modelToCsv(decoder.tableModel(decoded, false));
  assert.match(csv, /Timestamp \(UTC\)/);
  assert.match(csv, /2\.86 V/);
  assert.strictEqual(csv.split("\r\n").length, 9);
});

test("all 32 noise codes agree between CLI and the existing RAW_CUSTOM header", () => {
  const codes = Array.from({ length: 32 }, (_, index) => index);
  for (const profile of [1, 2]) {
    const cli = decoder.decodeTelemetry(noisePage(1704067200, profile, codes));
    const rawBytes = noisePacketBytes(1704067200, profile, codes);
    const raw = decoder.decodeTelemetry(`3e4212345678${rawBytes.toString("hex")}`);
    assert.strictEqual(cli.profile, profile);
    assert.strictEqual(raw.profile, profile);
    assert.strictEqual(raw.sourceId, "1122334455667788");
    assert.strictEqual(raw.payloadOffset, 6);
    assert.strictEqual(raw.packet.hopCount, 2);
    assert.strictEqual(raw.intervalMinutes, 15);
    assert.strictEqual(raw.firstEpoch, 1704067200);
    assert.strictEqual(raw.byteLength, 19 + 20);
    assert.deepStrictEqual(raw.rows, cli.rows);
    assert.deepStrictEqual(cli.rows.slice(0, 3).map((row) => row.noiseDbm), [-120, -119, -118]);
    assert.deepStrictEqual(cli.rows.slice(3, 30).map((row) => row.noiseDbm),
      Array.from({ length: 27 }, (_, index) => -116 + index * 2));
    assert.deepStrictEqual(cli.rows.slice(30).map((row) => [row.status, row.noiseDbm]),
      [["MAX", null], ["Missing", null]]);
    assert.strictEqual(cli.rows[31].epoch, 1704067200 + 31 * 900);
  }
});

test("noise pages fit the current CLI buffer and merge all eight days", () => {
  const epoch = 1704067200;
  const pages = [];
  for (let first = 0; first < 768; first += 176) {
    const count = Math.min(176, 768 - first);
    const page = noisePage(epoch + first * 900, 1, Array(count).fill(12));
    assert.ok(page.length + 1 <= 160, "Reply and terminating NUL fit the existing buffer.");
    pages.unshift(page);
  }
  const decoded = decoder.decodeTelemetry(pages.join("\n"));
  assert.strictEqual(decoded.pageCount, 5);
  assert.strictEqual(decoded.count, 768);
  assert.strictEqual(decoded.rows[0].epoch, epoch);
  assert.strictEqual(decoded.rows[767].epoch, epoch + 767 * 900);
  assert.strictEqual(decoder.decodeTelemetry(pages[4]).byteLength, 117);
  const fullRaw = decoder.decodeTelemetry(
    noisePacketBytes(epoch, 1, Array(255).fill(31)).toString("hex")
  );
  assert.strictEqual(fullRaw.count, 255);
  assert.strictEqual(fullRaw.byteLength, 179);
  assert.ok(fullRaw.rows.every((row) => row.status === "Missing"));
});

test("correlation-prefixed noise replies preserve full pages and merge by timestamp", () => {
  const epoch = 1704067200;
  for (const profile of [1, 2]) {
    const page = noisePage(epoch, profile, Array(176).fill(1));
    const bare = page.slice(2);
    assert.strictEqual(`01|${bare}`.length + 1, 160);
    for (const input of [`01|${bare}`, `02|>${bare}`, `03|> ${bare}`]) {
      const decoded = decoder.decodeTelemetry(input);
      assert.strictEqual(decoded.count, 176);
      assert.strictEqual(decoded.profile, profile);
      assert.ok(decoded.rows.every((row) => row.noiseDbm === -119));
      assert.strictEqual(decoder.extractBase64(input), bare);
    }
    const older = noisePage(epoch - 176 * 900, profile, Array(176).fill(0)).slice(2);
    const merged = decoder.decodeTelemetry(`01|${bare}\n02|>${older}`);
    assert.strictEqual(merged.count, 352);
    assert.strictEqual(merged.pageCount, 2);
    assert.strictEqual(merged.profile, profile);
    assert.strictEqual(merged.rows[0].noiseDbm, -120);
    assert.strictEqual(merged.rows[351].noiseDbm, -119);
  }
});

test("noise decoder rejects wrong interval, count, size, padding and enclosing packet", () => {
  const epoch = 1704067200;
  for (const interval of [0, 14, 30]) {
    assertDecoderError(() => decoder.decodeTelemetry(noisePage(epoch, 1, [0], interval)),
      /interval/);
    assertDecoderError(() => decoder.decodeTelemetry(
      noisePacketBytes(epoch, 1, [0], interval).toString("hex")), /interval/);
  }
  assertDecoderError(() => decoder.decodeTelemetry(noisePage(epoch, 1, [])), /count/);
  assertDecoderError(() => decoder.decodeTelemetry(noisePage(epoch, 1, Array(177).fill(0))),
    /between 1 and 176/);
  const cli = noisePageBytes(epoch, 1, [0]);
  cli[7] = 1;
  assertDecoderError(() => decoder.decodeTelemetry(cli.toString("base64")), /padding bits/);
  const raw = noisePacketBytes(epoch, 1, [0]);
  raw[19] = 1;
  assertDecoderError(() => decoder.decodeTelemetry(raw.toString("hex")), /padding bits/);
  for (const bytes of [noisePageBytes(epoch, 1, [0]), noisePacketBytes(epoch, 1, [0])]) {
    const encode = (value) => bytes[0] === 0x15 ? value.toString("base64") : value.toString("hex");
    assertDecoderError(() => decoder.decodeTelemetry(encode(bytes.subarray(0, bytes.length - 1))),
      /bytes|shorter/);
    assertDecoderError(() => decoder.decodeTelemetry(encode(Buffer.concat([bytes, Buffer.from([0])]))),
      /should be/);
  }
  assertDecoderError(() => decoder.decodeTelemetry(`3a00${noisePacketBytes(epoch, 1, [0]).toString("hex")}`),
    /complete RAW_CUSTOM/);
  assertDecoderError(() => decoder.decodeTelemetry(`3e01${noisePacketBytes(epoch, 1, [0]).toString("hex")}`),
    /complete RAW_CUSTOM/);
});

test("noise merge preserves source, profile and interval boundaries", () => {
  const epoch = 1704067200;
  const first = noisePage(epoch, 1, [0, 1]);
  assertDecoderError(() => decoder.decodeTelemetry(`${first}\n${noisePage(epoch, 2, [0, 1])}`),
    /radio profile/);
  const raw = noisePacketBytes(epoch, 1, [0, 1]).toString("hex");
  assertDecoderError(() => decoder.decodeTelemetry(`${raw}\n${noisePacketBytes(epoch, 2, [0, 1]).toString("hex")}`),
    /radio profile/);
  assertDecoderError(() => decoder.decodeTelemetry(`${raw}\n${noisePacketBytes(epoch, 1, [0, 1], 15, "8877665544332211").toString("hex")}`),
    /same type, source/);
  const decoded = decoder.decodeTelemetry(first);
  assertDecoderError(() => decoder.mergeDecodedTelemetry([decoded, { ...decoded, intervalMinutes: 30 }]),
    /interval/);
});

test("noise table and CSV keep MAX and missing separate from numeric dBm", () => {
  const decoded = decoder.decodeTelemetry(noisePage(1704067200, 2, [0, 1, 29, 30, 31]));
  const model = decoder.tableModel(decoded, false);
  assert.strictEqual(model.rows[3].values[3], ">-64 dBm");
  assert.strictEqual(model.rows[4].values[2], "Missing");
  const csv = decoder.modelToCsv(model);
  assert.strictEqual(csv.split("\r\n")[0],
    "sample,timestamp_utc,radio_profile,status,noise_floor_dbm,raw_code");
  assert.match(csv, /,2,value,-120,0/);
  assert.match(csv, /,2,value,-119,1/);
  assert.match(csv, /,2,value,-64,29/);
  assert.match(csv, /,2,max,,30/);
  assert.match(csv, /,2,missing,,31/);
  const fixture = browserFixture();
  fixture.examples.get("noiseSecondary").emit("click");
  assert.strictEqual(fixture.fields.get("chart").hidden, false);
  fixture.fields.get("download").emit("click");
  assert.strictEqual(fixture.downloads[0].filename, "meshcore-telemetry-noise-radio2.csv");
  assert.match(fixture.downloads[0].blob.parts.join(""), /,2,max,,30/);
  fixture.examples.get("packetVoltage").emit("click");
  assert.strictEqual(fixture.fields.get("chart").hidden, true);
});

test("noise chart leaves MAX, missing and unrecorded time gaps", () => {
  const decoded = decoder.decodeTelemetry(noisePage(1704067200, 1, [0, 1, 30, 29, 31, 2]));
  decoded.rows.push({ ...decoded.rows[0], index: 6, epoch: 1704067200 + 8 * 900 });
  const chart = decoder.noiseChartModel(decoded);
  assert.deepStrictEqual(chart.segments.map((segment) => segment.length), [2, 1, 1, 1]);
  assert.strictEqual(chart.segments[0][0].y, 150);
  assert.strictEqual(chart.segments[1][0].y, 20);
  assert.match(chart.description, /MAX and missing samples leave gaps/);
  assert.strictEqual(decoder.noiseChartModel(decoder.decodeTelemetry(VOLTAGE_PACKET)), null);
});

test("daily extrema decode temperature and battery with neighboring slots and rolling-day times", () => {
  const cases = [
    [1, [72, 73, 74], [77, 78, 79], "20 °C", "25 °C"],
    [2, [102, 103, 104], [202, 203, 204], "2.89 V", "3.89 V"],
  ];
  for (const [series, low, high, lowText, highText] of cases) {
    const rows = [{ min: 3, max: 1, low, high }];
    rows[6] = { min: 0, max: 0, low, high };
    const input = extremaReply(series, rows);
    const item = decoder.decodeTelemetry(input);
    const interval = 1800;
    assert.strictEqual(item.kind, "extrema");
    assert.strictEqual(item.series, series);
    assert.strictEqual(item.rows.length, 7);
    assert.strictEqual(item.rows[0].minimum.value, lowText);
    assert.strictEqual(item.rows[0].maximum.value, highText);
    assert.strictEqual(item.rows[0].minimum.epoch, 1704067200 - 3 * interval);
    assert.strictEqual(item.rows[0].maximum.epoch, 1704067200 - interval);
    assert.strictEqual(item.rows[6].minimum.epoch, 1704067200 - 6 * 86400);
    assert.strictEqual(item.rows[1].minimum.epoch, null);
    assert.strictEqual(item.rows[1].minimum.value, "Missing");
    const model = decoder.tableModel(item, false);
    assert.strictEqual(model.rows.length, 14);
    assert.strictEqual(model.rows[0].values[3], item.rows[0].minimum.previous);
    assert.strictEqual(model.rows[0].values[5], item.rows[0].minimum.next);
    const csv = decoder.modelToCsv(model);
    assert.match(csv, /^rolling_day,extreme,timestamp_utc,previous,value,next\r\n/);
    assert.ok(csv.includes(lowText));
    const encoded = input.slice(2);
    assert.strictEqual(decoder.decodeTelemetry(`01|${encoded}`).kind, "extrema");
    assert.ok(input.length < 160);
  }
});

test("daily extrema preserve out-of-range and missing sample values", () => {
  for (const [series, low, high, expected] of [
    [1, [0, 1, 3], [129, 2, 0], ["Missing", "< -50 °C", "> 77 °C"]],
    [2, [0, 1, 2], [254, 255, 0], ["Missing", "< 1.88 V", "> 4.40 V"]],
  ]) {
    const item = decoder.decodeTelemetry(extremaReply(series, [{ min: 47, max: 0, low, high }]));
    assert.strictEqual(item.rows[0].minimum.previous, expected[0]);
    assert.strictEqual(item.rows[0].minimum.value, expected[1]);
    assert.strictEqual(item.rows[0].maximum.value, expected[2]);
    assert.strictEqual(item.rows[0].maximum.next, "Missing");
  }
  const fixture = browserFixture();
  fixture.examples.get("dailyExtrema").emit("click");
  fixture.fields.get("download").emit("click");
  assert.strictEqual(fixture.downloads[0].filename, "meshcore-telemetry-extrema.csv");
  assert.match(fixture.downloads[0].blob.parts.join(""), /20 °C/);
});

test("daily extrema reject malformed headers, rows, timestamps, lengths and padding", () => {
  const base = extremaBytes(1, [{ min: 3, max: 1,
    low: [72, 73, 74], high: [77, 78, 79] }]);
  const check = (bytes, pattern) => assertDecoderError(
    () => decoder.decodeTelemetry(`> ${bytes.toString("base64")}`), pattern);
  for (const [at, value, pattern] of [[1, 2, /version/], [2, 3, /series/],
    [3, 1, /channel/], [4, 15, /interval/]]) {
    const bad = Buffer.from(base); bad[at] = value; check(bad, pattern);
  }
  check(base.subarray(0, 8), /header/);
  check(base.subarray(0, base.length - 1), /bytes/);
  check(Buffer.concat([base, Buffer.from([0])]), /bytes/);
  const badPadding = Buffer.from(base); badPadding[badPadding.length - 1] |= 1;
  check(badPadding, /padding/);
  for (const bad of [
    { min: 48, max: 1, low: [72, 73, 74], high: [77, 78, 79] },
    { min: 127, max: 1, low: [0, 0, 0], high: [77, 78, 79] },
    { min: 127, max: 127, low: [0, 1, 0], high: [0, 0, 0] },
    { min: 3, max: 1, low: [72, 0, 74], high: [77, 78, 79] },
    { min: 3, max: 1, low: [72, 131, 74], high: [77, 78, 79] },
  ]) check(extremaBytes(1, [bad]), /index|availability|samples|reserved/);
  check(extremaBytes(1, [{ min: 1, max: 1, low: [1, 2, 3], high: [1, 2, 3] }],
    { epoch: 0 }), /Unix epoch/);
  assertDecoderError(() => decoder.decodeTelemetry(`${extremaReply(1, [])}\n${extremaReply(1, [])}`),
    /separately/);
});

test("combined temperature and battery extrema fit one reply and export clear CSV", () => {
  const bytes = combinedExtremaBytes([{
    temperature: { min: 3, max: 1, low: [72, 73, 74], high: [77, 78, 79] },
    voltage: { min: 2, max: 0, low: [102, 103, 104], high: [202, 203, 204] },
  }]);
  assert.strictEqual(bytes.length, 112);
  const encoded = bytes.toString("base64");
  assert.strictEqual(encoded.length, 152);
  assert.strictEqual(`ab|${encoded}`.length + 1, 156);
  for (const text of [`> ${encoded}`, `ab|${encoded}`]) {
    const item = decoder.decodeTelemetry(text);
    assert.strictEqual(item.kind, "extrema-combined");
    assert.strictEqual(item.rows.length, 7);
    assert.strictEqual(item.rows[0].temperature.minimum.value, "20 °C");
    assert.strictEqual(item.rows[0].voltage.maximum.value, "3.89 V");
    assert.strictEqual(item.rows[0].temperature.minimum.epoch, 1704067200 - 3 * 1800);
    assert.strictEqual(item.rows[0].voltage.maximum.epoch, 1704067200);
    assert.strictEqual(item.rows[1].temperature.minimum.epoch, null);
    const model = decoder.tableModel(item, false);
    assert.strictEqual(model.rows.length, 28);
    const csv = decoder.modelToCsv(model);
    assert.match(csv, /^rolling_day,measurement,extreme,timestamp_utc,previous,value,next\r\n/);
    assert.match(csv, /Temperature,minimum,[^\r\n]+19 °C,20 °C,21 °C/);
    assert.match(csv, /Battery voltage,maximum,[^\r\n]+3\.88 V,3\.89 V,3\.90 V/);
  }
  const fixture = browserFixture();
  fixture.examples.get("combinedExtrema").emit("click");
  assert.strictEqual(fixture.fields.get("results").hidden, false,
    fixture.fields.get("error").textContent);
  fixture.fields.get("download").emit("click");
  assert.strictEqual(fixture.downloads[0].filename, "meshcore-telemetry-extrema-combined.csv");
  assert.match(fixture.downloads[0].blob.parts.join(""), /Battery voltage/);
});

test("combined extrema reject malformed data without inventing readings", () => {
  const base = combinedExtremaBytes([{ temperature: {
    min: 3, max: 1, low: [72, 73, 74], high: [77, 78, 79],
  } }]);
  const check = (bytes, pattern) => assertDecoderError(
    () => decoder.decodeTelemetry(`> ${bytes.toString("base64")}`), pattern);
  for (const [at, value, pattern] of [[1, 2, /version/], [2, 15, /interval/]]) {
    const bad = Buffer.from(base); bad[at] = value; check(bad, pattern);
  }
  check(base.subarray(0, 6), /header/);
  check(base.subarray(0, base.length - 1), /bytes/);
  check(Buffer.concat([base, Buffer.from([0])]), /bytes/);
  for (const bad of [
    { min: 48, max: 1, low: [72, 73, 74], high: [77, 78, 79] },
    { min: 63, max: 1, low: [0, 0, 0], high: [77, 78, 79] },
    { min: 63, max: 63, low: [0, 1, 0], high: [0, 0, 0] },
    { min: 3, max: 1, low: [72, 0, 74], high: [77, 78, 79] },
    { min: 3, max: 1, low: [72, 131, 74], high: [77, 78, 79] },
  ]) check(combinedExtremaBytes([{ temperature: bad }]), /index|availability|samples|reserved/);
  check(combinedExtremaBytes([{ temperature: { min: 1, max: 1,
    low: [1, 2, 3], high: [1, 2, 3] } }], { epoch: 0 }), /Unix epoch/);
});

test("browser decoder consumes real C++ extrema encoder output with both reply prefixes", () => {
  const script = String.raw`
import os, pathlib, subprocess, sys, tempfile
sys.path.insert(0, 'test')
from test_telemetry_daily_extrema import HARNESS
with tempfile.TemporaryDirectory() as tmp:
    src = pathlib.Path(tmp) / 'fixture.cpp'
    exe = pathlib.Path(tmp) / 'fixture'
    src.write_text(HARNESS)
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++11', '-I', 'src', str(src), '-o', str(exe)], check=True)
    sys.stdout.write(subprocess.check_output([str(exe)], text=True))
`;
  const result = spawnSync("python3", ["-c", script], {
    cwd: path.join(__dirname, ".."), encoding: "utf8", timeout: 60000,
  });
  assert.strictEqual(result.status, 0, result.stderr);
  const lines = result.stdout.trim().split(/\r?\n/);
  assert.strictEqual(lines.length, 4);
  const singles = lines.slice(0, 2).map((line) => {
    const text = line.replace(/^>\s*/, "");
    const plain = decoder.decodeTelemetry(`> ${text}`);
    const correlated = decoder.decodeTelemetry(`ab|${text}`);
    assert.deepStrictEqual(correlated.rows, plain.rows);
    return plain;
  });
  const text = lines[2].replace(/^>\s*/, "");
  assert.strictEqual(text.length, 152);
  const combined = decoder.decodeTelemetry(`> ${text}`);
  assert.deepStrictEqual(decoder.decodeTelemetry(`ab|${text}`).rows, combined.rows);
  for (let day = 0; day < 7; ++day) {
    for (const [i, key] of [[0, "temperature"], [1, "voltage"]]) {
      assert.deepStrictEqual(combined.rows[day][key].minimum, singles[i].rows[day].minimum);
      assert.deepStrictEqual(combined.rows[day][key].maximum, singles[i].rows[day].maximum);
    }
  }
  assert.deepStrictEqual(singles.map((item) => item.series), [1, 2]);
  assert.deepStrictEqual(combined.rows[0].temperature.minimum.codes, [40, 1, 20]);
  assert.strictEqual(combined.rows[0].temperature.maximum.value, "> 77 °C");
  assert.strictEqual(combined.rows[0].voltage.minimum.value, "< 1.88 V");
});

test("Companion terminal renders CLI telemetry across short writes", () => {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), "meshcore-terminal-telemetry-"));
  const root = path.join(__dirname, "..");
  try {
    const source = path.join(directory, "fixture.cpp");
    const executable = path.join(directory, "fixture");
    fs.writeFileSync(source, String.raw`
#include <iostream>
#include "CompanionTelemetryTerminal.h"

struct Terminal {
  unsigned calls = 0;
  size_t write(const uint8_t* bytes, size_t len) {
    if (++calls % 3 == 0) return 0;
    len = len > 5 ? 5 : len;
    std::cout.write(reinterpret_cast<const char*>(bytes), len);
    return len;
  }
};

int main(int argc, char** argv) {
  if (argc != 2) return 1;
  mesh::CompanionTelemetryTerminal page;
  if (!page.start(argv[1], 0)) return 2;
  Terminal terminal;
  for (unsigned i = 0; page.active() && i < 10000; ++i) page.service(terminal);
  return page.active() ? 3 : 0;
}
`);
    const compiled = spawnSync(process.env.CXX || "g++", ["-std=c++11", "-Wall", "-Wextra", "-Werror",
      "-DENABLE_USB_INTERFACE", "-I", "src", "-I", "examples/companion_radio", source,
      "examples/companion_radio/CompanionTelemetryTerminal.cpp", "-o", executable],
    { cwd: root, encoding: "utf8", timeout: 60000 });
    assert.strictEqual(compiled.status, 0, compiled.stderr);
    const render = (reply) => spawnSync(executable, [reply], { encoding: "utf8", timeout: 5000 });
    for (const [kind, columns, rowsPerSample] of [
      ["temperature", "Temperature (C),Time (UTC)", 1], ["voltage", "Battery voltage (V),Time (UTC)", 1],
      ["externalVoltage", "I2C channel 2 (V),Time (UTC)", 1], ["gps", "Latitude,Longitude,Status,Time (UTC)", 1],
      ["noiseSecondary", "Radio2 noise (dBm),Time (UTC)", 1],
      ["dailyExtrema", "Value,Day,Series,Extreme,Time (UTC),Previous,Next", 2],
      ["combinedExtrema", "Value,Day,Series,Extreme,Time (UTC),Previous,Next", 4],
    ]) {
      const { reply } = decoder.EXAMPLES[kind];
      const decoded = decoder.decodeTelemetry(reply);
      const plain = render(reply);
      assert.strictEqual(plain.status, 0, kind);
      assert.strictEqual(render(`ab|${reply.slice(2)}`).stdout, plain.stdout, kind);
      const lines = plain.stdout.split("\r\n");
      assert.strictEqual(lines[0], columns, kind);
      assert.strictEqual(lines.length, decoded.count * rowsPerSample + 2, kind);
      assert.strictEqual(lines.at(-1), "> ", kind);
    }
    const fullNoise = noisePage(1704067200, 1, Array.from({ length: 176 }, (_, i) => i % 32));
    const noise = render(fullNoise);
    assert.strictEqual(noise.status, 0);
    assert(noise.stdout.startsWith("Radio1 noise (dBm),Time (UTC)\r\n-120,2024-01-01 00:00\r\n"));
    assert(noise.stdout.includes("MAX,2024-01-01 07:30\r\nMissing,2024-01-01 07:45\r\n"));
    assert.strictEqual(noise.stdout.split("\r\n").length, 178);
    const extrema = render(decoder.EXAMPLES.dailyExtrema.reply);
    assert(extrema.stdout.includes("20,1,Temperature (C),Min,2023-11-14 21:00,19,21\r\n"));
    assert(extrema.stdout.includes("Missing,2,Temperature (C),Min,-,Missing,Missing\r\n"));
    for (const invalid of ["OK", "ab|Err - no history", fullNoise.slice(0, -4),
      noisePage(1704067200, 1, [1, 2], 30)]) {
      const result = render(invalid);
      assert.strictEqual(result.status, 2, invalid);
      assert.strictEqual(result.stdout, "", invalid);
    }
  } finally {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

process.stdout.write(`1..${passed}\n`);
