import { actions, button, element } from './ui.mjs?v=3';
import { SharedTurns, SeaBattleTurns, maxTurnBytes } from './turns.mjs';

const prefix = 'MCM1:';

function encode(game, id, revision, payload = []) {
  const bytes = new Uint8Array(9 + payload.length);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, id, true);
  bytes[4] = game;
  view.setUint32(5, revision, true);
  bytes.set(payload, 9);
  return prefix + btoa(String.fromCharCode(...bytes)).replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/, '');
}

function decode(text, games) {
  const code = text.trim();
  if (!/^MCM1:[A-Za-z0-9_-]+$/.test(code) || code.length > 90) throw Error('Paste a complete game code.');
  const raw = code.slice(prefix.length).replaceAll('-', '+').replaceAll('_', '/');
  let bytes;
  try { bytes = Uint8Array.from(atob(raw), (character) => character.charCodeAt(0)); }
  catch { throw Error('The game code is invalid.'); }
  if (bytes.length < 9 || bytes.length > 9 + maxTurnBytes) throw Error('The game code is invalid.');
  const view = new DataView(bytes.buffer);
  const id = view.getUint32(0, true), revision = view.getUint32(5, true);
  const game = games.find((item) => item.wireId === bytes[4]);
  if (!id || !game || (!revision && bytes.length !== 9) || (revision && bytes.length === 9))
    throw Error('The game code is invalid.');
  return { id, revision, game, payload: bytes.subarray(9) };
}

export function readInvitation(code, games) {
  const event = decode(code, games);
  if (event.revision) throw Error('Paste the invitation code first.');
  return event;
}

export function manualGame(game, invitation) {
  let match = null, output = '', message = '', incoming = '';
  let busy = false;
  const panel = element('section', undefined, 'game-manual-panel');
  panel.hasMatch = () => Boolean(match || incoming.trim());
  panel.matchId = () => match?.id;

  async function start(id, seat) {
    const active = { id, seat, revision: 0, view: null, sync: null };
    match = active;
    busy = true;
    draw();
    const ready = () => match === active && !busy && !output;
    const send = (payload) => {
      if (match !== active || output || payload.length > maxTurnBytes) return;
      output = encode(game.wireId, id, ++active.revision, payload);
      queueMicrotask(draw);
    };
    try {
      if (game.id === 'sea-battle') {
        active.sync = new SeaBattleTurns(seat, ready, send);
        active.view = active.sync.view;
      } else {
        active.sync = new SharedTurns(id, seat, ready, send);
        active.view = await game.create(active.sync);
      }
      if (match === active && seat === 0) output = encode(game.wireId, id, 0);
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
        void start(event.id, 1);
        return;
      }
      if (output) throw Error('Send your current code before applying the next one.');
      if (event.id !== match.id) throw Error('This code belongs to another game.');
      if (event.revision <= match.revision) throw Error('This code has already been applied.');
      if (event.revision !== match.revision + 1) throw Error('A turn is missing. Paste the previous code first.');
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
    const label = element('label', joining ? 'Have an invitation?' : "Other player's turn code", 'game-code-label');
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

  function draw() {
    const children = [];
    const info = element('p', message, 'game-score');
    info.setAttribute('role', 'status');
    if (!match) {
      children.push(element('p', 'Send an invitation to one other player, or paste the invitation they sent you.'),
        actions(button('Create invitation', () => {
          incoming = message = '';
          void start(crypto.getRandomValues(new Uint32Array(1))[0] || 1, 0);
        })), ...receiveField(true), info);
    } else {
      children.push(element('p', `You are player ${match.seat + 1}.`, 'game-score'));
      if (busy) children.push(element('p', 'Opening game...'));
      else if (output) {
        const label = element('label', match.revision ? 'Send your turn code' : 'Send your invitation code', 'game-code-label');
        const outgoing = element('textarea');
        outgoing.readOnly = true;
        outgoing.value = output;
        outgoing.setAttribute('aria-label', 'Code to send');
        label.append(outgoing);
        const copy = button('Copy code', async () => {
          try {
            await navigator.clipboard.writeText(outgoing.value);
            info.textContent = 'Copied. Paste it into a message to the other player.';
          } catch {
            outgoing.focus();
            outgoing.select();
            info.textContent = 'Select and copy the code above.';
          }
        });
        children.push(label, element('p', 'Paste this code into your chat. After sending it, tap Sent.', 'game-score'),
          actions(copy, button('Sent', () => { output = message = ''; draw(); })), info);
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
  if (invitation) void start(invitation.id, 1);
  else draw();
  return panel;
}
