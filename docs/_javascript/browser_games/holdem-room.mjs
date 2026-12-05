import { GameCompanion } from './companion.mjs?v=5';

export const HoldemGame = 20;
export const Op = Object.freeze({ List: 1, Create: 2, Join: 3, Start: 4, State: 5, Move: 6, Close: 9 });
export const NoCard = 255;

const encoder = new TextEncoder();
const decoder = new TextDecoder();
export const hex = (bytes) => Array.from(bytes, (value) => value.toString(16).padStart(2, '0')).join('').toUpperCase();
const view = (bytes) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
const uint32 = (bytes, offset) => view(bytes).getUint32(offset, true);
const validCard = (value) => value < 52 || value === NoCard;

function join(...parts) {
  const bytes = new Uint8Array(parts.reduce((total, part) => total + part.length, 0));
  let at = 0;
  for (const part of parts) {
    bytes.set(part, at);
    at += part.length;
  }
  return bytes;
}

function encodeKey(key) {
  if (!/^[a-f0-9]{64}$/i.test(key)) throw Error('Choose a room from the Companion’s contacts.');
  return Uint8Array.from(key.match(/../g), (byte) => Number.parseInt(byte, 16));
}

export function checkLength(bytes, length) {
  if (bytes.length < length || bytes.length - length > 15 || bytes.subarray(length).some(Boolean))
    throw Error('Invalid reply from the room.');
}

export function matchLabel(match) {
  return match.toString(16).padStart(8, '0').toUpperCase();
}

export function tableList(reply, gameId) {
  const { bytes } = reply;
  const count = bytes[11];
  if (!(count <= 3)) throw Error('Invalid table list from the room.');
  checkLength(bytes, 12 + 7 * count);
  const tables = [];
  for (let i = 0; i < count; i++) {
    const at = 12 + 7 * i;
    if (bytes[at + 4] !== gameId) continue;
    const match = uint32(bytes, at);
    const seats = bytes[at + 5];
    if (!match || seats < 1 || seats > 4 || bytes[at + 6] > 1)
      throw Error('Invalid table list from the room.');
    tables.push({ match, seats, started: Boolean(bytes[at + 6]) });
  }
  return tables;
}

export function tableState(reply) {
  const { bytes, match, revision } = reply;
  const count = bytes[13];
  const turn = bytes[14];
  if (bytes[11] !== HoldemGame || count < 1 || count > 4 ||
      bytes[18] !== 16 + 5 * count || (turn !== NoCard && turn >= count))
    throw Error('This room needs firmware with Texas Hold’em support.');
  const at = 19 + count * 6;
  checkLength(bytes, at + bytes[18]);
  const state = holdemSnapshot(bytes.subarray(at, at + bytes[18]), count, turn);
  state.players.forEach((player, i) => { player.key = hex(bytes.subarray(19 + 6 * i, 25 + 6 * i)); });
  return { match, revision, ...state };
}

export function holdemSnapshot(data, count, turn) {
  const [phase, dealer, dealt, folded, showdown, ...cards] = data.subarray(0, 10);
  const [pot, price, minRaise, seat, first, second] = data.subarray(10, 16);
  if (phase > 5 || seat >= count || (dealer !== NoCard && dealer >= count) ||
      ![...cards, first, second].every(validCard))
    throw Error('Invalid table state from the room.');
  const players = [];
  for (let i = 0; i < count; i++) {
    const offset = 16 + 5 * i;
    const [chips, bet, award, a, b] = data.subarray(offset, offset + 5);
    if (!validCard(a) || !validCard(b)) throw Error('Invalid card from the room.');
    players.push({ chips, bet, award, cards: [a, b] });
  }
  return { phase, dealer, dealt, folded, showdown, cards, pot, price, minRaise, seat,
    hand: [first, second], turn, players };
}

const roomStatus = [
  '', 'The room rejected this action.', 'Ask the room admin to run set room.games on.',
  'This Companion needs write access or a seat at this table.', 'This table has closed.',
  'The table or room is full.', 'The table changed while you were waiting.', 'It is another player’s turn.',
];

export class RoomReplyError extends Error {
  constructor(status, revision) {
    super(roomStatus[status] || 'The room rejected the request.');
    this.status = status;
    this.revision = revision;
  }
}

export class RoomCompanion {
  constructor(kind, { signal, onLost } = {}) {
    this.kind = kind;
    this.signal = signal;
    this.radio = new GameCompanion(onLost);
  }

  async open() {
    if (this.signal?.aborted) throw new Error('Connection canceled.');
    await this.radio.open(this.kind);
    this.key = this.radio.key.toUpperCase();
  }

  exchange(payload, accept, { timeout = 12000 } = {}) {
    if (this.signal?.aborted) return Promise.reject(new Error('Companion disconnected.'));
    return this.radio.run(payload, (frame, pending) => accept(frame, (ms, message, remote = false) => {
      clearTimeout(pending.timer);
      pending.timer = setTimeout(() => {
        const error = new Error(message);
        if (remote) pending.finish(error);
        else void this.radio.close(error);
      }, ms);
    }), timeout);
  }

  contacts() {
    let contacts;
    return this.exchange(Uint8Array.of(4), (frame, extend) => {
      if (frame[0] === 2) {
        if (frame.length !== 5 || uint32(frame, 1) > 4096) throw Error('Invalid Companion contact list.');
        contacts = [];
      } else if (frame[0] === 3) {
        if (!contacts || contacts.length >= 4096 || frame.length !== 148)
          throw Error('Invalid Companion contact.');
        const bytes = frame.subarray(100, 132);
        const end = bytes.indexOf(0);
        const key = hex(frame.subarray(1, 33));
        contacts.push({ key, room: frame[33] === 3,
          name: decoder.decode(end < 0 ? bytes : bytes.subarray(0, end)).trim() || key.slice(0, 12) });
      } else if (frame[0] === 4) {
        if (!contacts || frame.length !== 5) throw Error('Incomplete Companion contact list.');
        return contacts;
      }
      if ([2, 3].includes(frame[0])) extend(15000, 'Contact list stopped. Reconnect the Companion.');
    }, { timeout: 15000, timeoutMessage: 'Could not load the Companion’s contacts.' });
  }

  async login(key, password) {
    const secret = encoder.encode(password);
    if (secret.length > 15 || /[\x00\r\n]/.test(password)) throw Error('Room password must fit in 15 bytes.');
    const publicKey = encodeKey(key);
    this.room = null;
    await this.remote(join(Uint8Array.of(26), publicKey, secret), (frame, tag) => {
      // SENT echoes a prefix for login. LOGIN_SUCCESS carries the room clock.
      if (tag !== uint32(publicKey, 0) || frame.length < 8 ||
          hex(frame.subarray(2, 8)) !== key.slice(0, 12)) return;
      if (frame[0] === 0x86) throw Error('Room rejected the login. Check the password.');
      if (frame[0] !== 0x85 || frame.length < 13) return;
      const role = frame[12] & 7;
      if (role !== 2 && role !== 3) throw Error('Playing requires a room writer or admin password.');
      return true;
    });
    this.room = key;
  }

  game(op, match = 0, revision = 0, body = []) {
    if (!this.room) throw Error('Sign in to the room first.');
    const header = new Uint8Array(11);
    header.set([1, op, body.length]);
    view(header).setUint32(3, match, true);
    view(header).setUint32(7, revision, true);
    const request = join(Uint8Array.of(0x32), encodeKey(this.room), Uint8Array.of(0x0d), header, body);
    return this.remote(request, (frame, tag) => {
      if (frame[0] !== 0x8c || frame.length < 17 || uint32(frame, 2) !== tag) return;
      const bytes = frame.subarray(6);
      if (bytes[0] !== 1 || bytes[1] !== op || uint32(bytes, 3) !== match)
        throw Error('Invalid game reply from the room.');
      const revision = uint32(bytes, 7);
      if (bytes[2]) throw new RoomReplyError(bytes[2], revision);
      return { bytes, match, revision };
    });
  }

  remote(payload, accept) {
    let tag;
    return this.exchange(payload, (frame, setTimer) => {
      if (frame[0] === 6 && frame.length === 10 && tag === undefined) {
        tag = uint32(frame, 2);
        const estimate = uint32(frame, 6);
        const budget = Math.max(estimate * 1.2, estimate + 5000) + 10000;
        setTimer(Math.max(15000, Math.min(120000, budget)), 'No reply from the room.', true);
      } else if (tag !== undefined) {
        return accept(frame, tag);
      }
    }, { timeout: 22000, timeoutMessage: 'Companion did not confirm sending the request.' });
  }

  close() {
    return this.radio.close();
  }
}
