import { deployShips, seaSize } from './boards.mjs?v=4';
import { actions, button, element, grid, playable } from './ui.mjs?v=3';

export const maxTurnBytes = 44;

function seededRandom(seed) {
  let state = seed >>> 0;
  return () => {
    state ^= state << 13;
    state ^= state >>> 17;
    state ^= state << 5;
    return (state >>> 0) / 4294967296;
  };
}

// The same game rules run on every peer. Record the available control's index
// and any explicit numeric inputs. Batch UI gestures into one LoRa turn.
export class SharedTurns {
  constructor(seed, seat, connected, send, players = 2) {
    this.players = players;
    this.seat = seat;
    this.random = seededRandom(seed);
    this.connected = connected;
    this.send = send;
    this.actor = -1;
    this.controls = [];
    this.batch = [];
  }

  bind(actor, controls, flush = false) {
    this.actor = actor;
    this.controls = controls;
    this.flush = flush;
    this.refresh();
  }

  refresh() {
    const ready = this.connected() && this.actor === this.seat;
    for (const { available, node } of this.controls) node.disabled = !available || !ready;
  }

  invoke(index, params) {
    const item = this.controls[index];
    if (!item?.available || index >= 128 || params.length !== (item.parameters ? 2 : 0) ||
        params.some((n) => !Number.isInteger(n) || n < 0 || n > 255) ||
        (item.validParameters && !item.validParameters(params))) return false;
    item.action(...params);
    return true;
  }

  act(index, params) {
    if (!this.connected() || this.actor !== this.seat || !this.invoke(index, params)) return;
    this.batch.push(index | (params.length ? 0x80 : 0), ...params);
    if (this.actor !== this.seat || this.flush || this.batch.length >= maxTurnBytes - 2) {
      const bytes = this.batch;
      this.batch = [];
      this.send(bytes);
    }
  }

  receive(bytes) {
    if (!bytes.length || bytes.length > maxTurnBytes || this.actor < 0 || this.actor === this.seat || this.batch.length) return false;
    const sender = this.actor;
    for (let i = 0; i < bytes.length;) {
      const action = bytes[i++];
      const length = action & 0x80 ? 2 : 0;
      if (i + length > bytes.length || this.actor !== sender ||
          !this.invoke(action & 0x7f, Array.from(bytes.subarray(i, i + length)))) return false;
      i += length;
    }
    return true;
  }
}

const ready = 1, shot = 2, result = 3;
const square = (index) => `${'ABCDEFG'[index % seaSize]}${Math.floor(index / seaSize) + 1}`;

// Sea Battle sends coordinates and results only. It never shares a fleet or
// its random seed. Like an ordinary tabletop match, this trusts each opponent's hits.
export class SeaBattleTurns {
  constructor(seat, connected, send) {
    this.seat = seat;
    this.connected = connected;
    this.send = send;
    this.actor = 0;
    this.fleet = deployShips();
    this.incoming = new Set();
    this.outgoing = new Map();
    this.phase = 'setup';
    this.target = null;
    this.outcome = '';
    this.view = playable((draw) => { this.refresh = draw; return this.render(); });
  }

  render() {
    const canPlay = this.connected() && this.actor === this.seat;
    if (this.phase === 'setup') {
      const field = grid(seaSize, 'fleet');
      this.fleet.forEach((ship) => field.append(element('span', ship ? 'O' : '.', `cell ${ship ? 'seat-1' : ''}`)));
      return { status: canPlay ? 'Prepare your fleet.' : 'Waiting for the other fleet to be ready.', body: [field, actions(
        button('Shuffle fleet', () => { this.fleet = deployShips(); this.refresh(); }, { disabled: this.actor !== this.seat }),
        button('Lock fleet', () => {
          if (this.seat === 0) this.actor = 1;
          else { this.phase = 'battle'; this.actor = 0; }
          this.send([ready]);
        }, { disabled: !canPlay }),
      )] };
    }
    const targetGrid = grid(seaSize, 'fleet');
    const ownGrid = grid(seaSize, 'fleet');
    for (let index = 0; index < this.fleet.length; index++) {
      const outcome = this.outgoing.get(index);
      targetGrid.append(button(outcome === undefined ? square(index) : outcome ? 'X' : 'o', () => {
        this.target = index;
        this.actor = 1 - this.seat;
        this.send([shot, index]);
      }, { label: `Fire at ${square(index)}`, className: `cell ${outcome ? 'seat-1' : ''}`,
        disabled: !canPlay || Boolean(this.outcome) || this.target !== null || outcome !== undefined }));
      const hit = this.incoming.has(index);
      ownGrid.append(element('span', hit ? (this.fleet[index] ? 'X' : 'o') : this.fleet[index] ? 'O' : '.',
        `cell ${this.fleet[index] ? 'seat-2' : ''}`));
    }
    const last = [...this.outgoing].at(-1);
    const detail = last ? `${square(last[0])}: ${['miss', 'hit', 'ship sunk', 'last ship sunk'][last[1]]}.` : '';
    const status = this.outcome || (this.target !== null ? 'Waiting for the shot result.' : canPlay ? 'Choose a target.' : "Opponent's turn.");
    return { status, body: [element('p', detail, 'game-score'), targetGrid, element('h4', 'Your fleet'), ownGrid] };
  }

  receive(bytes) {
    if (this.actor !== 1 - this.seat || this.outcome) return false;
    if (bytes.length === 1 && bytes[0] === ready && this.phase === 'setup') {
      if (this.seat === 1) this.actor = 1;
      else { this.phase = 'battle'; this.actor = 0; }
    } else if (bytes.length === 2 && bytes[0] === shot && this.phase === 'battle' && this.target === null) {
      const index = bytes[1];
      if (index >= this.fleet.length || this.incoming.has(index)) return false;
      this.incoming.add(index);
      const ship = this.fleet[index];
      const sunk = ship && this.fleet.every((part, cell) => part !== ship || this.incoming.has(cell));
      const lost = this.fleet.every((part, cell) => !part || this.incoming.has(cell));
      if (lost) this.outcome = 'The opponent sank your last ship.';
      this.actor = this.seat;
      this.send([result, index, lost ? 3 : sunk ? 2 : ship ? 1 : 0]);
    } else if (bytes.length === 3 && bytes[0] === result && bytes[1] === this.target && bytes[2] <= 3) {
      this.outgoing.set(this.target, bytes[2]);
      this.target = null;
      if (bytes[2] === 3) this.outcome = 'You sank the last ship and won.';
      // After confirming the shot, the defender fires next.
      this.actor = 1 - this.seat;
    } else return false;
    this.refresh();
    return true;
  }
}
