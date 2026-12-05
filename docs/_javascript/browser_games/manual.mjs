import { actions, button, element } from './ui.mjs?v=3';
import { SharedTurns, SeaBattleTurns, maxTurnBytes } from './turns.mjs?v=2';

// Group codes add the table size and seat: the recipient on invitations, the sender on turns.
// Keep the original wire format for two-player matches.
function encode(wireId, { id, revision, players }, seat, payload = []) {
  const group = players > 2;
  const header = group ? 11 : 9;
  const bytes = new Uint8Array(header + payload.length);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, id, true);
  bytes[4] = wireId;
  view.setUint32(5, revision, true);
  if (group) bytes.set([players, seat], 9);
  bytes.set(payload, header);
  return (group ? 'MCM2:' : 'MCM1:') + btoa(String.fromCharCode(...bytes)).replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/, '');
}

function decode(text, games) {
  const code = text.trim();
  if (!/^MCM[12]:[A-Za-z0-9_-]+$/.test(code) || code.length > 90) throw Error('Paste a complete game code.');
  const group = code.startsWith('MCM2:');
  const header = group ? 11 : 9;
  const raw = code.slice(5).replaceAll('-', '+').replaceAll('_', '/');
  let bytes;
  try { bytes = Uint8Array.from(atob(raw), (character) => character.charCodeAt(0)); }
  catch { throw Error('The game code is invalid.'); }
  if (bytes.length < header || bytes.length > header + maxTurnBytes) throw Error('The game code is invalid.');
  const view = new DataView(bytes.buffer);
  const id = view.getUint32(0, true), revision = view.getUint32(5, true);
  const game = games.find((item) => item.wireId === bytes[4]);
  const players = group ? bytes[9] : 2;
  const seat = group ? bytes[10] : 1;
  if (!id || !game || (!revision && bytes.length !== header) || (revision && bytes.length === header))
    throw Error('The game code is invalid.');
  if (group && (players < 3 || players > (game.maxPlayers ?? 2) || seat >= players || (!revision && !seat)))
    throw Error('This player count or seat is invalid for this game.');
  return { id, revision, game, players, seat, payload: bytes.subarray(header) };
}

export function readInvitation(code, games) {
  const event = decode(code, games);
  if (event.revision) throw Error('Paste the invitation code first.');
  return event;
}

export function manualGame(game, invitation) {
  let match = null, output = '', message = '', incoming = '';
  let busy = false, playerCount = 2;
  const panel = element('section', undefined, 'game-manual-panel');
  panel.hasMatch = () => Boolean(match || incoming.trim());
  panel.matchesInvitation = ({ id, players, seat }) => match?.id === id && match.players === players && match.seat === seat;

  async function start({ id, seat, players }) {
    const active = { id, seat, players, inviteSeat: 1, revision: 0, view: null, sync: null };
    match = active;
    busy = true;
    draw();
    const ready = () => match === active && !busy && !output;
    const send = (payload) => {
      if (match !== active || output || payload.length > maxTurnBytes) return;
      active.revision++;
      output = encode(game.wireId, active, seat, payload);
      queueMicrotask(draw);
    };
    try {
      if (game.id === 'sea-battle') {
        active.sync = new SeaBattleTurns(seat, ready, send);
        active.view = active.sync.view;
      } else {
        active.sync = new SharedTurns(id, seat, ready, send, players);
        active.view = await game.create(active.sync);
      }
      if (match === active && seat === 0) output = encode(game.wireId, active, active.inviteSeat);
    } catch {
      if (match === active) { match = null; message = 'Could not start this game.'; }
    } finally {
      busy = false;
      draw();
    }
  }

  function applyCode() {
    try {
      const event = decode(incoming, [game]);
      if (!match) {
        if (event.revision) throw Error('Paste the invitation code first.');
        incoming = '';
        message = '';
        void start(event);
        return;
      }
      if (output) throw Error('Send your current code before applying the next one.');
      if (event.id !== match.id || event.players !== match.players) throw Error('This code belongs to another game.');
      if (event.revision <= match.revision) throw Error('This code has already been applied.');
      if (event.revision !== match.revision + 1) throw Error('A turn is missing. Paste the previous code first.');
      if (match.players > 2 && event.seat !== match.sync.actor)
        throw Error(`Expected a turn from Player ${match.sync.actor + 1}.`);
      match.revision = event.revision;
      if (!match.sync.receive(event.payload)) {
        message = 'The game states disagree. Start a new match.';
        match = null;
      } else {
        incoming = '';
        message = 'Turn applied.';
      }
    } catch (error) { message = error.message; }
    draw();
  }

  function receiveField(joining) {
    const prompt = joining ? 'Have an invitation?' : `Paste turn ${match.revision + 1} from Player ${match.sync.actor + 1}`;
    const label = element('label', prompt, 'game-code-label');
    const input = element('textarea');
    input.value = incoming;
    input.placeholder = joining ? 'Paste invitation code' : 'Paste turn code';
    input.setAttribute('aria-label', 'Received game code');
    input.autocapitalize = 'off';
    input.spellcheck = false;
    const apply = button(joining ? 'Join game' : 'Apply turn', applyCode, { disabled: busy || !incoming.trim() });
    input.oninput = () => {
      incoming = input.value;
      apply.disabled = busy || !incoming.trim();
    };
    label.append(input);
    return [label, actions(apply)];
  }

  function markSent() {
    output = message = '';
    if (match.revision === 0 && match.inviteSeat < match.players - 1) {
      match.inviteSeat++;
      output = encode(game.wireId, match, match.inviteSeat);
    }
    draw();
  }

  function draw() {
    const children = [];
    const info = element('p', message, 'game-score');
    info.setAttribute('role', 'status');
    if (!match) {
      const setup = actions();
      if (game.maxPlayers > 2) {
        const field = element('div', undefined, 'game-field');
        const picker = element('select');
        picker.id = 'game-player-count';
        const label = element('label', 'Players');
        label.htmlFor = picker.id;
        for (let count = 2; count <= game.maxPlayers; count++) picker.add(new Option(`${count} players`, count));
        picker.value = String(playerCount);
        picker.onchange = () => { playerCount = Number(picker.value); };
        field.append(label, picker);
        setup.append(field);
      }
      setup.append(button('Create invitation', () => {
        incoming = message = '';
        void start({ id: crypto.getRandomValues(new Uint32Array(1))[0] || 1, seat: 0, players: playerCount });
      }));
      children.push(setup, ...receiveField(true), info);
    } else {
      const group = match.players > 2;
      children.push(element('p', `You are player ${match.seat + 1}${group ? ' of ' + match.players : ''}.`, 'game-score'));
      if (busy) children.push(element('p', 'Opening game...'));
      else if (output) {
        const title = match.revision ? `Send turn ${match.revision}` : `Send Player ${match.inviteSeat + 1} their invitation`;
        const label = element('label', title, 'game-code-label');
        const outgoing = element('textarea');
        outgoing.readOnly = true;
        outgoing.value = output;
        outgoing.setAttribute('aria-label', 'Code to send');
        label.append(outgoing);
        const copy = button('Copy code', async () => {
          try {
            await navigator.clipboard.writeText(outgoing.value);
            info.textContent = 'Copied.';
          } catch {
            outgoing.focus();
            outgoing.select();
            info.textContent = 'Select and copy the code above.';
          }
        });
        const instruction = !group ? 'Paste this code into your chat. After sending it, tap Sent.' :
          match.revision ? 'Send this code to the group and tap Sent. Everyone else pastes it once, in turn order.' :
          `Send this code only to Player ${match.inviteSeat + 1}, then tap Sent. Each player gets a different invitation.`;
        children.push(label, element('p', instruction, 'game-score'), actions(copy, button('Sent', markSent)), info);
      } else if (match.view) {
        if (match.sync.actor >= 0 && match.sync.actor !== match.seat && !match.sync.outcome)
          children.push(...receiveField(false));
        match.sync.refresh();
        children.push(info, match.view);
      }
      children.push(actions(button('End game', () => {
        if (!confirm(`End this ${game.name} match?`)) return;
        match = null;
        output = incoming = message = '';
        draw();
      }, { disabled: busy })));
    }
    panel.replaceChildren(...children);
  }
  if (invitation) void start(invitation);
  else draw();
  return panel;
}
