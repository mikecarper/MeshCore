import '../lora_ota_port.js';
import '../lora_ota_wifi_port.js';
import '../lora_ota_companion.js?v=games-stock-1';

const NUS = (id) => `6e40000${id}-b5a3-f393-e0a9-e50e24dcca9e`;
const text = new TextDecoder();
const encode = new TextEncoder();
const read32 = (bytes, offset) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength).getUint32(offset, true);
const keyHex = (bytes) => Array.from(bytes, (value) => value.toString(16).padStart(2, '0')).join('');
const decodeName = (bytes) => text.decode(bytes).split('\0', 1)[0].replace(/[\x00-\x1f\x7f]/g, '').trim();
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function deadline(promise, ms, message) {
  let timer;
  return Promise.race([promise, new Promise((_, reject) => {
    timer = setTimeout(() => reject(new Error(message)), ms);
  })]).finally(() => clearTimeout(timer));
}

async function openFramed(kind, { address, receive, fail }) {
  const port = kind === 'USB' ? await navigator.serial.requestPort() : globalThis.LoraOtaWifiPort.create(address);
  if (kind === 'USB') await globalThis.LoraOtaPort.openSerialPort(port);
  else await port.open();
  let reader, writer, closed = false;
  const close = async () => {
    if (closed) return;
    closed = true;
    try { await reader?.cancel(); } catch (_) { /* Already disconnected. */ }
    try { reader?.releaseLock(); } catch (_) { /* Already released. */ }
    try { writer?.releaseLock(); } catch (_) { /* Already released. */ }
    try { await port.close(); } catch (_) { /* Already disconnected. */ }
  };
  try {
    reader = port.readable.getReader();
    writer = port.writable.getWriter();
    const decoder = new globalThis.LoraOtaCompanion.Decoder();
    void (async () => {
      try {
        while (!closed) {
          const { value, done } = await reader.read();
          if (done) break;
          for (const frame of decoder.feed(value)) receive(frame);
        }
      } catch (_) { /* The same cleanup applies to EOF and errors. */ }
      if (!closed) fail(new Error(`${kind} Companion disconnected.`));
    })();
    return { close, send: (payload) => writer.write(Uint8Array.of(0x3c, payload.length & 255, payload.length >> 8, ...payload)) };
  } catch (error) {
    await close();
    throw error;
  }
}

async function openBluetooth({ receive, fail }) {
  const device = await navigator.bluetooth.requestDevice({ filters: [{ services: [NUS(1)] }] });
  let tx, rx, closed = false;
  const onValue = ({ target }) => {
    if (!closed && target.value) receive(new Uint8Array(target.value.buffer, target.value.byteOffset, target.value.byteLength).slice());
  };
  const disconnect = () => fail(new Error('Bluetooth Companion disconnected.'));
  const close = async () => {
    if (closed) return;
    closed = true;
    device.removeEventListener('gattserverdisconnected', disconnect);
    tx?.removeEventListener('characteristicvaluechanged', onValue);
    if (device.gatt.connected) device.gatt.disconnect();
  };
  const wait = (operation) => deadline(operation, 15000, 'Bluetooth Companion setup timed out.');
  try {
    device.addEventListener('gattserverdisconnected', disconnect);
    const connecting = device.gatt.connect();
    connecting.then(() => { if (closed && device.gatt.connected) device.gatt.disconnect(); }, () => {});
    const server = await wait(connecting);
    const service = await wait(server.getPrimaryService(NUS(1)));
    rx = await wait(service.getCharacteristic(NUS(2)));
    tx = await wait(service.getCharacteristic(NUS(3)));
    tx.addEventListener('characteristicvaluechanged', onValue);
    await wait(tx.startNotifications());
    return { close, send: (payload) => rx.writeValueWithResponse ? rx.writeValueWithResponse(payload) : rx.writeValue(payload) };
  } catch (error) {
    await close();
    throw error;
  }
}

const gamePrefix = '~MCG2:';
const errors = { 1: 'This Companion did not recognize the command.',
  2: 'The Companion does not have that contact.', 3: 'The Companion send queue is full. Try again.',
  4: 'The Companion is busy. Try again in a moment.', 6: 'The Companion rejected the request.' };

export class GameCompanion {
  constructor(onDisconnect) {
    this.onDisconnect = onDisconnect;
    this.queue = Promise.resolve();
    this.link = null;
    this.pending = null;
    this.closed = false;
    this.peers = new Map();
    this.timestamp = 0;
  }

  async open(kind, address = '') {
    const options = { address, receive: (frame) => this.receive(frame), fail: (error) => void this.close(error) };
    const open = kind === 'Bluetooth' ? openBluetooth : openFramed.bind(null, kind);
    this.link = await open(options);
    if (this.closed) { await this.link.close(); throw new Error('The Companion disconnected during setup.'); }
    if (kind === 'USB') await delay(550);
    const info = await this.run(Uint8Array.of(1, 3, 0, 0, 0, 0, 0, 0, ...encode.encode('MeshCore Games')),
      (frame) => frame[0] === 5 ? frame : undefined);
    if (info.length < 58) throw new Error('The Companion returned an incomplete identity.');
    this.key = keyHex(info.subarray(4, 36));
    if (/^0+$/.test(this.key)) throw new Error('The Companion has no usable radio identity.');
    this.name = decodeName(info.subarray(58)) || 'MeshCore Companion';
    return this;
  }

  receive(frame) {
    if (!frame.length || !this.pending) return;
    const pending = this.pending;
    try {
      if (frame[0] === 1) throw new Error(errors[frame[1]] || 'The Companion refused the command.');
      if (frame[0] === 15) throw new Error('This capability is disabled on the Companion.');
      const result = pending.read(frame, pending);
      if (result !== undefined) pending.finish(null, result);
    } catch (error) { pending.finish(error); }
  }

  enqueue(task) {
    const request = this.queue.then(task);
    this.queue = request.catch(() => {});
    return request;
  }

  run(payload, read, timeout) {
    return this.enqueue(() => this.exchange(payload, read, timeout));
  }

  exchange(payload, read, timeout = 6500) {
    return new Promise((resolve, reject) => {
      if (this.closed || !this.link) { reject(new Error('Connect your Companion first.')); return; }
      const pending = { read, finish: (error, value) => {
        if (this.pending !== pending) return;
        this.pending = null;
        clearTimeout(pending.timer);
        if (error) reject(error);
        else resolve(value);
      } };
      this.pending = pending;
      pending.timer = setTimeout(() => {
        const error = new Error('The Companion stopped responding. Reconnect and try again.');
        void this.close(error);
      }, timeout);
      Promise.resolve().then(() => this.link.send(payload)).catch((error) => {
        if (this.pending === pending) void this.close(error);
      });
    });
  }

  contacts() {
    let rows = null;
    return this.run(Uint8Array.of(4), (frame) => {
      // Contact enumeration can restart if the device's contact table changes.
      if (frame[0] === 2 && frame.length === 5 && read32(frame, 1) <= 4096) rows = new Map();
      if (frame[0] === 3 && rows && frame.length === 148 && rows.size < 4096) {
        const key = keyHex(frame.subarray(1, 33));
        rows.set(key, { key, type: frame[33], name: decodeName(frame.subarray(100, 132)) });
      }
      if (frame[0] === 4 && frame.length === 5 && rows) {
        const prefixes = new Map();
        for (const row of rows.values()) {
          const prefix = row.key.slice(0, 12);
          prefixes.set(prefix, prefixes.has(prefix) ? null : row);
        }
        this.peers = prefixes;
        return [...prefixes.values()].filter((row) => row?.type === 1 && row.key !== this.key);
      }
    }, 30000);
  }

  inbox(parseEvent) {
    return this.enqueue(async () => {
      if (this.closed || this.closing) throw new Error('Connect your Companion first.');
      const read = () => this.exchange(Uint8Array.of(0x0a), (frame) =>
        [0x07, 0x08, 0x0a, 0x10, 0x11, 0x1b].includes(frame[0]) ? frame : undefined);
      this.inboxRead = globalThis.LoraOtaCompanion.readPreservingInbox(this.key, read, (frame) => {
        const from = frame[0] === 0x07 ? 1 : frame[0] === 0x10 ? 4 : -1;
        if (from < 0 || frame.length <= from + 12 || frame[from + 7] !== 0) return null;
        const peer = this.peers.get(keyHex(frame.subarray(from, from + 6)));
        if (peer?.type !== 1 || peer.key === this.key) return null;
        const message = decodeName(frame.subarray(from + 12));
        if (!message.startsWith(gamePrefix)) return null;
        const base64 = message.slice(gamePrefix.length);
        if (!/^[A-Za-z0-9_-]{20,79}$/.test(base64)) return null;
        const data = Uint8Array.from(atob(base64.replaceAll('-', '+').replaceAll('_', '/')), (character) => character.charCodeAt(0));
        const event = parseEvent(data);
        return event ? { key: peer.key, event } : null;
      });
      try { return await this.inboxRead; }
      finally { this.inboxRead = null; }
    });
  }

  sendEvent(key, data) {
    if (!/^[a-f0-9]{64}$/.test(key) || data.length < 15 || data.length > 59) return Promise.reject(new Error('Invalid game recipient or turn.'));
    const prefix = key.slice(0, 12);
    if (this.peers.get(prefix)?.key !== key) return Promise.reject(new Error('Refresh contacts to identify the other Companion.'));
    const peer = prefix.match(/../g).map((pair) => parseInt(pair, 16));
    const body = btoa(String.fromCharCode(...data)).replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/, '');
    this.timestamp = Math.max(Math.floor(Date.now() / 1000), this.timestamp + 1);
    const timestamp = new Uint8Array(4);
    new DataView(timestamp.buffer).setUint32(0, this.timestamp, true);
    let tag;
    return this.run(Uint8Array.of(0x02, 0, 0, ...timestamp, ...peer, ...encode.encode(gamePrefix + body)), (frame, pending) => {
      if (frame[0] === 0x06 && frame.length >= 10 && tag === undefined) {
        tag = read32(frame, 2);
        if (!tag) throw new Error('The Companion did not return a direct message acknowledgment ID.');
        clearTimeout(pending.timer);
        const ms = Math.min(90000, Math.max(5500, read32(frame, 6) + 2000));
        // The serial link is working. An absent LoRa reply does not invalidate it.
        pending.timer = setTimeout(() => pending.finish(new Error('The other Companion did not confirm delivery.')), ms);
      }
      if (frame[0] === 0x82 && frame.length >= 9 && tag !== undefined && read32(frame, 1) === tag) return true;
    });
  }

  async close(error) {
    if (this.closed) return;
    if (!error && this.inboxRead) {
      this.closing = true;
      try { await this.inboxRead; } catch (_) { /* Interrupted reads retain their saved reservation. */ }
      if (this.closed) return;
    }
    this.closed = true;
    this.pending?.finish(error || new Error('Companion disconnected.'));
    try { await this.link?.close(); }
    finally { if (error) this.onDisconnect?.(error); }
  }
}
