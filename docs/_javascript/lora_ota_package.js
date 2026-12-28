/* Validate application mOTA files before serving them over a radio. */
(function (root, factory) {
  const node = typeof module === 'object' && module.exports;
  const api = factory(node ? require('./lora_ota_checks.js') : root.LoraOtaChecks);
  if (node) module.exports = api;
  else root.MeshCoreMotaPackage = api;
})(typeof globalThis !== 'undefined' ? globalThis : this, function (checks) {
  'use strict';
  const MAX_SIZE = 64 * 1024 * 1024;
  const equal = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
  const text = b => {
    const end = b.indexOf(0);
    const part = end < 0 ? b : b.subarray(0, end);
    if (part.some(v => v > 127)) throw new Error('mOTA hardware ID is not ASCII');
    return String.fromCharCode(...part);
  };
  function cryptoApi() {
    if (globalThis.crypto && globalThis.crypto.subtle) return globalThis.crypto.subtle;
    if (typeof require === 'function') return require('node:crypto').webcrypto.subtle;
    throw new Error('Web Crypto is unavailable; use a secure browser connection');
  }
  async function sha256(bytes) { return new Uint8Array(await cryptoApi().digest('SHA-256', bytes)); }
  async function parseEndF(input) {
    const image = new Uint8Array(input instanceof ArrayBuffer ? input : input.buffer.slice(input.byteOffset, input.byteOffset + input.byteLength)).slice();
    if (image.length < 56 || image.length > MAX_SIZE) throw new Error('Invalid firmware image size');
    const end = image.length - 56, ev = new DataView(image.buffer, end, 56);
    if (!equal(image.slice(end, end + 4), Uint8Array.of(69, 110, 100, 70)) || ev.getUint32(4, true) !== end ||
        !equal((await sha256(image.subarray(0, end))).slice(0, 8), image.slice(end + 8, end + 16)))
      throw new Error('Firmware EndF trailer or body hash is invalid');
    return {image, imageSize: image.length, bodyHash: image.slice(end + 8, end + 16), imageHash: await sha256(image),
      fwVersion: ev.getUint32(16, true), targetId: ev.getUint32(20, true), hwId: text(image.slice(end + 24, end + 56))};
  }
  // OTAFIX 2.4.18 verifies a whole installer on delivery. Only the permanent
  // application is available to a subsequent delta, including after tail reuse.
  async function parseBase(input) {
    const outer = await parseEndF(input), image = outer.image;
    const n = image.length - (3 + 41330 + 3 + 24 + 56);
    if (n < 96 || String.fromCharCode(...image.subarray(n - 88, n - 80)) !== 'MCTail18') return outer;
    if (image.length % 256 || String.fromCharCode(...image.subarray(n - 80, n - 72)) !== 'mOTALay1' ||
        !equal(image.subarray(n - 80, n - 56), image.subarray(-80, -56)) ||
        !equal(image.subarray(n - 40, n), image.subarray(-40)) ||
        !image.subarray(n, n + 3).every(b => b === 255) || !image.subarray(-83, -80).every(b => b === 255))
      throw Error('Invalid OTAFIX installer layout or identity');
    return parseEndF(image.subarray(0, n));
  }
  async function merkleRoot(leaves) {
    if (!leaves.length) throw new Error('mOTA payload is empty');
    let level = leaves;
    while (level.length > 1) {
      const next = [];
      for (let i = 0; i < level.length; i += 2) {
        if (i + 1 === level.length) next.push(level[i]);
        else {
          const pair = new Uint8Array(8);
          pair.set(level[i]); pair.set(level[i + 1], 4);
          next.push((await sha256(pair)).slice(0, 4));
        }
      }
      level = next;
    }
    return level[0];
  }
  async function parseMota(input, options = {}) {
    return parsePackage(input, options, false);
  }
  async function parseBootloaderMota(input, expectedSigner) {
    if (!expectedSigner || expectedSigner.length !== 32) throw Error('A trusted OTAFIX signer is required');
    return parsePackage(input, {expectedSigner}, true);
  }
  // Stack images have no application EndF. Keep this separate from the
  // application importer, and require a board-matched trusted signer.
  async function parseResidentMota(input, dest, expectedSigner) {
    const hw = checks.gp37ResidentId(dest?.targetId, dest?.hwId);
    if (!hw || expectedSigner?.length !== 32) throw Error('A paired GP37 board and trusted signing key are required');
    const info = await parsePackage(input, {expectedSigner}, false, true);
    const kind = info.targetId === dest.targetId+2 ? 's140' : info.targetId === dest.targetId+1 ? 'zephyr' : null;
    if (!kind || info.hwId !== hw || info.flags !== 3 || info.fwVersion !== 1 || info.blockSize !== 1024 ||
        info.baseHash.some(Boolean) || info.payloadSize !== (kind === 's140' ? 151552 : 53248))
      throw Error('The signed Bluetooth package does not match the selected board or layout');
    if (kind === 's140' && Array.from(info.imageHash, b => b.toString(16).padStart(2,'0')).join('') !==
        '2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695')
      throw Error('Expected the original Nordic S140 6.1.1 image');
    return {...info, residentKind:kind};
  }
  async function parsePackage(input, options, bootloader, resident=false) {
    // Copy to avoid changes to the caller's input buffer during validation.
    const blob = new Uint8Array(input instanceof ArrayBuffer ? input : input.buffer.slice(input.byteOffset, input.byteOffset + input.byteLength)).slice();
    if (blob.length < 210 || blob.length > MAX_SIZE) throw new Error('mOTA file size is invalid');
    const view = new DataView(blob.buffer);
    const slice = (start, end) => blob.slice(start, end);
    const ascii = (offset, value) => equal(slice(offset, offset + value.length), Uint8Array.from(value, c => c.charCodeAt(0)));
    if (!ascii(0, 'mOTA') || !ascii(blob.length - 5, 'vk496')) throw new Error('Not a MeshCore mOTA container');
    if (view.getUint32(4, true) !== blob.length) throw new Error('mOTA declared size does not match file');
    if (blob[8] !== (bootloader ? 3 : 2)) throw new Error(bootloader ? 'Expected an OTAFIX bootloader mOTA package' : 'Only version 2 application mOTA packages are supported');
    const flags = blob[9];
    if (bootloader ? flags !== 7 : flags & ~3) throw new Error('Unsupported mOTA flags');
    if (blob[10] !== 0x12) throw new Error('Unsupported mOTA hash algorithm');
    const targetId = view.getUint32(11, true), fwVersion = view.getUint32(15, true);
    const imageSize = view.getUint32(19, true), payloadSize = view.getUint32(23, true);
    const blockLog = blob[27];
    if (blockLog < 1 || blockLog > 11 || !payloadSize || !imageSize || imageSize > MAX_SIZE)
      throw new Error('Invalid mOTA payload, image, or block size');
    const blockSize = 1 << blockLog, merkle = slice(28, 32), imageHash = slice(32, 64);
    const codecId = blob[64], hwId = text(slice(65, 97)), baseHash = slice(97, 105);
    const signer = slice(105, 137), signature = slice(137, 201);
    const full = !!(flags & 1), signed = !!(flags & 2);
    if (bootloader && (imageSize !== 40960 || payloadSize !== imageSize || blockSize !== 1024 ||
        !/^(?:NRF_BL_[0-9A-F]{8}_[\w-]{1,16}|XIAO_BL_2886004[45])$/.test(hwId) ||
        baseHash.some(Boolean) || (fwVersion & 255) !== 255))
      throw Error('Invalid stable OTAFIX bootloader package');
    const upkr = codecId === 3 && signed && ((targetId === 0x5A340120 && hwId === 'RAK_3401') ||
      (targetId === 0x5A009620 && hwId === 'Heltec_t096'));
    if (full ? codecId !== 0 : (codecId !== 1 && codecId !== 2 && !upkr)) throw new Error('Unsupported mOTA codec');
    if (!equal(slice(201, 205), Uint8Array.of(255, 255, 255, 255))) throw new Error('mOTA approval marker is not erased');
    const blockCount = Math.ceil(payloadSize / blockSize), payloadOffset = 205 + blockCount * 4;
    if (blockCount > 65535) throw new Error('mOTA has more blocks than the radio protocol supports');
    if (payloadOffset + payloadSize !== blob.length - 5) throw new Error('mOTA manifest geometry does not match file');
    const payload = slice(payloadOffset, payloadOffset + payloadSize), leaves = [];
    for (let i = 0; i < blockCount; i++) {
      const hash = (await sha256(payload.subarray(i * blockSize, Math.min((i + 1) * blockSize, payloadSize)))).slice(0, 4);
      if (!equal(hash, slice(205 + i * 4, 209 + i * 4))) throw new Error('mOTA block hash does not match payload');
      leaves.push(hash);
    }
    if (!equal(await merkleRoot(leaves), merkle)) throw new Error('mOTA Merkle root does not match payload');
    if (signed) {
      let key;
      try { key = await cryptoApi().importKey('raw', signer, {name: 'Ed25519'}, false, ['verify']); }
      catch (_) { throw new Error('This browser cannot verify Ed25519 mOTA signatures'); }
      if (!(await cryptoApi().verify('Ed25519', key, signature, blob.subarray(8, 137))))
        throw new Error('mOTA Ed25519 signature is invalid');
    }
    if (options.expectedSigner) {
      const expected = new Uint8Array(options.expectedSigner);
      if (expected.length !== 32 || !signed || !equal(expected, signer)) throw new Error('mOTA signer is not the expected key');
    }
    if (full) {
      if (payloadSize !== imageSize || !equal(await sha256(payload), imageHash)) throw new Error('Full image size or hash is invalid');
      if (!bootloader && !resident) {
        const endf = await parseEndF(payload);
        if ((endf.targetId && endf.targetId !== targetId) || (endf.fwVersion && endf.fwVersion !== fwVersion) || (endf.hwId && hwId && endf.hwId !== hwId))
          throw new Error('Firmware EndF identity differs from mOTA manifest');
      }
    }
    return {blob, payload, flags, full, isFull: full, isBootloader: bootloader, signed, targetId, fwVersion, imageSize, payloadSize, payloadOffset, blockSize, blockCount,
      merkleRoot: merkle, imageHash, codecId, hwId, baseHash, signer, signature,
      // A delta can only be reconstructed and checked against its exact base on the destination.
      reconstructedImageVerified: full};
  }
  async function buildFullMota(input, options = {}) {
    const info = await parseEndF(input), image = info.image, end = image.length - 56;
    if (image.length > MAX_SIZE - 210) throw new Error('Invalid firmware image size');
    const hwId = image.slice(end + 24, end + 56);
    const blockSize = options.blockSize === undefined ? 1024 : options.blockSize;
    if (!Number.isInteger(blockSize) || blockSize < 2 || blockSize > 2048 || (blockSize & (blockSize - 1)))
      throw new Error('Invalid mOTA block size');
    if (Math.ceil(image.length / blockSize) > 65535) throw new Error('Firmware needs too many mOTA blocks');
    const leaves = [];
    for (let i = 0; i < image.length; i += blockSize) leaves.push((await sha256(image.subarray(i, i + blockSize))).slice(0, 4));
    const payloadOffset = 205 + leaves.length * 4, total = payloadOffset + image.length + 5;
    if (total > MAX_SIZE) throw new Error('mOTA package is too large');
    const blob = new Uint8Array(total), view = new DataView(blob.buffer);
    blob.set([109, 79, 84, 65]); view.setUint32(4, total, true);
    blob[8] = 2; blob[9] = 1; blob[10] = 0x12;
    view.setUint32(11, info.targetId, true); view.setUint32(15, info.fwVersion, true);
    view.setUint32(19, image.length, true); view.setUint32(23, image.length, true);
    blob[27] = Math.log2(blockSize); blob.set(await merkleRoot(leaves), 28);
    blob.set(await sha256(image), 32); blob.set(hwId, 65); blob.fill(255, 201, 205);
    leaves.forEach((leaf, i) => blob.set(leaf, 205 + i * 4));
    blob.set(image, payloadOffset); blob.set([118, 107, 52, 57, 54], total - 5);
    return blob;
  }
  async function deriveSigningKey(passphrase) {
    const encoder = new TextEncoder();
    const password = encoder.encode(passphrase.normalize('NFC'));
    if (!password.length || password.length > 4096) {
      password.fill(0);
      throw Error('Enter a signing passphrase of 1 to 4096 UTF-8 bytes.');
    }
    // Keep this domain and work factor stable so the same phrase recreates
    // the OTA signer across browsers. The DFU tool uses a separate domain.
    const salt = encoder.encode('MeshCore mOTA Ed25519 signing v1');
    const algorithm = 'Ed25519';
    let seed;
    // RFC 8410 PKCS#8 wrapper for a 32-byte Ed25519 seed.
    const pkcs8 = new Uint8Array(48);
    pkcs8.set([0x30, 0x2e, 2, 1, 0, 0x30, 5, 6, 3, 0x2b, 0x65, 0x70, 4, 0x22, 4, 0x20]);
    try {
      const subtle = cryptoApi();
      const material = await subtle.importKey('raw', password, 'PBKDF2', false, ['deriveBits']);
      password.fill(0);
      seed = new Uint8Array(await subtle.deriveBits({name:'PBKDF2', salt, iterations:600000, hash:'SHA-256'}, material, 256));
      pkcs8.set(seed, 16);
      const temporary = await subtle.importKey('pkcs8', pkcs8, algorithm, true, ['sign']);
      const {x} = await subtle.exportKey('jwk', temporary);
      const publicKey = Uint8Array.from(atob(x.replace(/-/g, '+').replace(/_/g, '/')), char => char.charCodeAt(0));
      if (publicKey.length !== 32) throw Error('Invalid Ed25519 key');
      const privateKey = await subtle.importKey('pkcs8', pkcs8, algorithm, false, ['sign']);
      return {privateKey, publicKey};
    } catch (_) {
      throw Error('This browser could not derive an Ed25519 signing key.');
    } finally {
      password.fill(0);
      seed?.fill(0);
      pkcs8.fill(0);
    }
  }
  async function signMota(info, key) {
    if (info.signed) throw Error('The mOTA package already has a signature.');
    const signed = info.blob.slice();
    signed[9] |= 2;
    signed.set(key.publicKey, 105);
    const signature = await cryptoApi().sign('Ed25519', key.privateKey, signed.subarray(8, 137));
    signed.set(new Uint8Array(signature), 137);
    return parseMota(signed, {expectedSigner:key.publicKey});
  }
  // Rebuilding a different block geometry changes the manifest ID and all
  // recovery hashes. First reproduce a matching browser journal, if any.
  // Only newly constructed full packages may use the larger geometry.
  function recoveryOwner(options) {
    const source = String(options.sourceKey || '').toLowerCase();
    const target = String(options.targetKey || '').toLowerCase();
    const prior = options.recovery;
    const validKey = value => /^[0-9a-f]{64}$/.test(value);
    return validKey(source) && validKey(target) && prior &&
      String(prior.source || '').toLowerCase() === source && String(prior.target || '').toLowerCase() === target &&
      /^[0-9a-f]{64}$/i.test(prior.packageHash || '') && /^[0-9a-f]{8}$/i.test(prior.id || '') &&
      ['prepared', 'pull attempted', 'ready', 'install attempted', 'installed'].includes(prior.phase);
  }
  async function matchesRecovery(blob, options = {}) {
    if (!recoveryOwner(options) || !(blob instanceof Uint8Array) || blob.length < 32) return false;
    const hex = bytes => Array.from(bytes, b => b.toString(16).padStart(2, '0')).join('');
    return hex(blob.subarray(28, 32)) === options.recovery.id.toLowerCase() &&
      hex(await sha256(blob)) === options.recovery.packageHash.toLowerCase();
  }
  async function buildFullForSource(input, options = {}) {
    const image = input instanceof Uint8Array ? input : new Uint8Array(input);
    if (recoveryOwner(options)) {
      for (const blockSize of [1024, 2048]) {
        const blob = await buildFullMota(image, {blockSize});
        if (await matchesRecovery(blob, options))
          return {blob, blockSize, recovered:true, reason:'recovery'};
      }
    }
    const large = image.length > 1024 * 1024;
    const proven = options.nativeFolder === true && Number.isInteger(options.sourceMaxBlock) &&
      options.sourceMaxBlock >= 2048 && Number.isInteger(options.targetMaxBlock) && options.targetMaxBlock >= 2048;
    const blockSize = large && proven ? 2048 : 1024;
    return {blob:await buildFullMota(image, {blockSize}), blockSize, recovered:false,
      reason:large && options.nativeFolder === true && !proven ? 'unconfirmed' : blockSize === 2048 ? 'source-compatible' : 'default'};
  }
  return {parseMota, parseBootloaderMota, parseResidentMota, parseEndF, parseBase, buildFullMota, buildFullForSource, matchesRecovery, deriveSigningKey, signMota};
});
