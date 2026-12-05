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

export function mountManual(panel, games) {
  let match = null, output = '', message = '';
  let busy = false, incoming = '';
  const intro = element('p', 'Copy each code into a message to the other player. Paste the code they send back here.', 'game-rules');
  const content = element('div');
  panel.append(intro, content);

  async function start(game, id, seat) {
    const active = { game, id, seat, revision: 0, view: null, sync: null };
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
      const event = decode(incoming, games);
      if (!match) {
        if (event.revision) throw Error('Paste the invitation code first.');
        incoming = '';
        message = '';
        void start(event.game, event.id, 1);
        return;
      }
      if (output) throw Error('Send your current code before applying the next one.');
      if (event.id !== match.id || event.game !== match.game) throw Error('This code belongs to another game.');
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

  function draw() {
    const children = [];
    if (!match) {
      const select = element('select');
      select.setAttribute('aria-label', 'Game to start');
      for (const game of games) {
        const option = element('option', game.name);
        option.value = game.id;
        select.append(option);
      }
      children.push(select, actions(button('Start a game', () => {
        const id = crypto.getRandomValues(new Uint32Array(1))[0] || 1;
        void start(games.find((game) => game.id === select.value), id, 0);
      }, { disabled: busy })));
    } else {
      children.push(element('h3', match.game.name), element('p', `You are player ${match.seat + 1}.`, 'game-score'));
      if (match.view) {
        match.sync.refresh();
        children.push(match.view);
      }
      if (output) {
        const outgoing = element('textarea');
        outgoing.readOnly = true;
        outgoing.value = output;
        outgoing.setAttribute('aria-label', 'Code to send');
        const copy = button('Copy code', async () => {
          try {
            await navigator.clipboard.writeText(output);
            message = 'Copied. Send the code to the other player.';
          } catch {
            outgoing.focus();
            outgoing.select();
            message = 'Select and copy the code above.';
          }
          info.textContent = message;
        });
        children.push(element('p', 'Send this code, then tap Sent.', 'game-score'), outgoing,
          actions(copy, button('Sent', () => { output = ''; message = ''; draw(); })));
      }
      children.push(actions(button('End game', () => {
        match = null;
        output = incoming = message = '';
        draw();
      })));
    }
    const input = element('textarea');
    input.value = incoming;
    input.placeholder = 'Paste invitation or turn code';
    input.setAttribute('aria-label', 'Received game code');
    input.oninput = () => { incoming = input.value; };
    const info = element('p', message, 'game-score');
    info.setAttribute('role', 'status');
    children.push(input, actions(button('Apply received code', applyCode, { disabled: busy })), info);
    content.replaceChildren(...children);
  }
  draw();
}
