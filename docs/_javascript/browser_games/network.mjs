import { GameCompanion } from './companion.mjs?v=5';
import { SharedTurns, SeaBattleTurns, maxTurnBytes } from './turns.mjs';
import { actions, button, element } from './ui.mjs?v=3';

// Private operation 0 events. The browser variant is independently versioned.
const marker = 0x47, version = 2;
const invite = 1, accept = 2, turn = 3, leave = 4;
const header = 11;
function eventBytes(game, id, revision, action, payload = []) {
  const body = [game, marker, version, action, ...payload];
  const data = new Uint8Array(header + body.length);
  data.set([1, 0, body.length]);
  const view = new DataView(data.buffer);
  view.setUint32(3, id, true);
  view.setUint32(7, revision, true);
  data.set(body, header);
  return data;
}

function parseEvent(data, games) {
  if (data.length < 15 || data.length > 59 || data.length !== header + data[2] || data[0] !== 1 || data[1] !== 0 ||
      data[12] !== marker || data[13] !== version) return null;
  const game = games.find(({ wireId }) => wireId === data[11]);
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const id = view.getUint32(3, true), revision = view.getUint32(7, true), action = data[14];
  if (!id || !game) return null;
  if (action === turn && data.length > 15 && data.length <= 15 + maxTurnBytes && revision) {
    return { id, revision, action, game, payload: data.subarray(15) };
  }
  if (data.length === 15 && ((action === invite || action === accept) && !revision || action === leave && revision)) {
    return { id, revision, action, game };
  }
  return null;
}

const contactName = (contact) => `${contact.name || 'Companion'} (${contact.key.slice(0, 8)})`;

function savedMessagesView(resume) {
  const panel = element('details', undefined, 'game-saved-inbox');
  const title = element('summary', 'Saved chat');
  const status = element('p', '', 'game-score');
  status.setAttribute('role', 'status');
  const list = element('ul');
  let exported = null;
  const download = button('Export saved messages', () => {
    try {
      const snapshot = globalThis.LoraOtaCompanion.preservedSnapshot();
      if (!snapshot.messages.length) return;
      const url = URL.createObjectURL(new Blob([JSON.stringify(snapshot.messages, null, 2)], { type: 'application/json' }));
      const link = element('a');
      link.download = 'meshcore-saved-messages.json';
      link.href = url;
      document.body.append(link);
      link.click();
      link.remove();
      setTimeout(() => URL.revokeObjectURL(url), 30000);
      exported = snapshot;
      clear.disabled = false;
      status.textContent = 'Confirm the download before clearing these browser copies.';
    } catch (error) { status.textContent = error.message; }
  });
  const clear = button('Clear exported messages', async () => {
    if (!exported || !confirm('Clear the saved browser copies after exporting them? The messages cannot be returned to the radio.')) return;
    try {
      await globalThis.LoraOtaCompanion.clearPreservedMessages(exported.token,
        exported.messages.some(({ kind }) => kind === 'interrupted'));
      exported = null;
      redraw();
      resume();
    } catch (error) { status.textContent = error.message; }
  }, { disabled: true });
  function redraw() {
    try {
      const messages = globalThis.LoraOtaCompanion.preservedMessages();
      title.textContent = `Saved chat (${messages.length})`;
      download.disabled = !messages.length;
      clear.disabled = !exported;
      status.textContent = 'Non-game messages read while playing are kept in this browser.';
      list.replaceChildren(...[...messages].reverse().map((message) => {
        const sender = message.sender ? `Contact ${message.sender}` : message.kind === 'channel' ? `Channel ${message.channel}` : 'Companion';
        return element('li', `${sender}: ${message.text}`);
      }));
    } catch (error) { status.textContent = error.message; }
  }
  panel.append(title, status, actions(download, clear), list);
  panel.addEventListener('toggle', () => { if (panel.open) redraw(); });
  redraw();
  return { panel, redraw };
}

export function mountNetwork(panel, games) {
  const status = element('p', 'Companion disconnected.', 'game-status');
  status.setAttribute('role', 'status');
  const selector = element('select');
  selector.id = 'game-transport';
  const options = [['USB', Boolean(navigator.serial)], ['Bluetooth', Boolean(navigator.bluetooth)], ['Wi-Fi', Boolean(window.WebSocket)]];
  for (const [name, available] of options) {
    const option = element('option', available ? name : `${name} (unavailable in this browser)`);
    option.value = name;
    option.disabled = !available;
    selector.append(option);
  }
  const address = element('input');
  address.id = 'game-address';
  address.autocapitalize = 'off';
  address.spellcheck = false;
  address.placeholder = '192.168.1.50';
  address.maxLength = 15;
  address.autocomplete = 'off';
  const modeLabel = element('label', 'Connection');
  modeLabel.htmlFor = selector.id;
  const ipLabel = element('label', 'Companion Wi-Fi address');
  ipLabel.htmlFor = address.id;
  const transportField = element('div', undefined, 'game-field');
  transportField.append(modeLabel, selector);
  const ipField = element('div', undefined, 'game-field');
  ipField.append(ipLabel, address);
  const form = element('div', undefined, 'game-connect-controls');
  const play = element('section', undefined, 'game-network-play');
  play.hidden = true;
  play.setAttribute('aria-label', 'LoRa games');
  const how = element('p', undefined, 'game-score');
  const banner = element('p', 'Play a two-player LoRa match through a standard MeshCore Companion. Both players open this page and connect their radios.', 'game-rules');
  let link = null, match = null, peerList = [], connection = null, contactLoading = false, playerKey = '';
  let polling = false, timer, opened = false, note = '', inviteFrom = null;

  const connect = button('Connect Companion', async () => {
    if (connection) {
      const old = connection;
      connection = null;
      link = null;
      clearTimeout(timer);
      connect.disabled = true;
      status.textContent = 'Disconnecting Companion...';
      draw();
      await old.close();
      setConnectionState(false);
      status.textContent = 'Companion disconnected.';
      return;
    }
    const kind = selector.value;
    const candidate = new GameCompanion((error) => {
      if (link !== candidate) return;
      connection = null;
      link = null;
      clearTimeout(timer);
      status.textContent = error.message;
      setConnectionState(false);
      draw();
    });
    connection = candidate;
    connect.disabled = true;
    selector.disabled = address.disabled = true;
    status.textContent = `Connecting via ${kind}...`;
    try {
      await candidate.open(kind, address.value.trim());
      if (playerKey !== candidate.key) {
        match = inviteFrom = null;
        peerList = [];
      }
      playerKey = candidate.key;
      link = candidate;
      status.textContent = `Connected to ${candidate.name} via ${kind}.`;
      setConnectionState(true);
      if (opened) { refresh(); schedulePoll(0); }
    } catch (error) {
      connection = null;
      await candidate.close();
      status.textContent = error.name === 'NotFoundError' || error.name === 'AbortError'
        ? 'Connection canceled.' : `${kind} connection failed. ${error.message}`;
      setConnectionState(false);
    }
    draw();
  }, { className: 'game-connect-button' });

  const openGame = button('Play over LoRa', () => {
    opened = !opened;
    play.hidden = !opened;
    openGame.textContent = opened ? 'Hide LoRa games' : 'Play over LoRa';
    openGame.setAttribute('aria-label', openGame.textContent);
    openGame.setAttribute('aria-expanded', String(opened));
    if (opened) {
      note = '';
      refresh();
      schedulePoll(0);
    } else clearTimeout(timer);
    draw();
  });
  openGame.setAttribute('aria-expanded', 'false');
  form.append(transportField, ipField, connect);
  const saved = savedMessagesView(() => { note = ''; draw(); schedulePoll(0); });
  panel.replaceChildren(element('h2', 'Companion connection'), banner, form, status, how, actions(openGame), play, saved.panel);

  function updateMode() {
    ipField.hidden = selector.value !== 'Wi-Fi';
    if (selector.value === 'Wi-Fi') how.textContent = 'Enable Wi-Fi and browser access on the Companion and allow local network access if prompted.';
    else if (selector.value === 'Bluetooth') how.textContent = 'Disconnect other apps from the radio. Enter the PIN shown on the Companion if prompted.';
    else how.textContent = 'Use a USB data cable and a browser with Web Serial, such as Chrome or Edge on a computer.';
  }
  selector.addEventListener('change', updateMode);
  function setConnectionState(connected) {
    selector.disabled = address.disabled = connected;
    connect.textContent = connected ? 'Disconnect Companion' : 'Connect Companion';
    connect.setAttribute('aria-label', connect.textContent);
    connect.disabled = !selector.value;
    openGame.disabled = !connected && !opened;
  }
  setConnectionState(false);
  updateMode();

  function schedulePoll(ms = 1250) {
    clearTimeout(timer);
    if (link && opened && !polling) timer = setTimeout(poll, ms);
  }

  async function poll() {
    if (!link || !opened || polling) return;
    const current = link;
    polling = true;
    try {
      // Bound each pass so draining chat leaves time for local sends.
      for (let i = 0; i < 4 && opened && link === current; i++) {
        const { empty, event, saved: message } = await current.inbox((data) => parseEvent(data, games));
        if (message) saved.redraw();
        if (empty) break;
        if (event && link === current) receive(event.key, event.event);
      }
    } catch (error) {
      if (link === current) { note = error.message; draw(); return; }
    } finally { polling = false; }
    schedulePoll();
  }

  async function refresh() {
    if (!link || contactLoading) return;
    const current = link;
    contactLoading = true;
    draw();
    try {
      const rows = await current.contacts();
      if (link === current) {
        peerList = rows.sort((a, b) => a.name.localeCompare(b.name));
        draw();
      }
    } catch (error) { if (link === current) note = error.message; }
    finally { contactLoading = false; draw(); }
  }

  function makeMatch(game, id, key, seat, phase) {
    return { game, id, key, seat, phase, revision: 0, pending: null, sending: false, view: null, sync: null };
  }

  async function loadGame(active) {
    active.phase = 'loading';
    draw();
    const canPlay = () => link && match === active && active.phase === 'playing' && !active.pending && !active.sending;
    const send = (bytes) => queueTurn(active, bytes);
    try {
      if (active.game.id === 'sea-battle') {
        active.sync = new SeaBattleTurns(active.seat, canPlay, send);
        active.view = active.sync.view;
      } else {
        active.sync = new SharedTurns(active.id, active.seat, canPlay, send);
        active.view = await active.game.create(active.sync);
      }
      if (match === active) {
        active.phase = 'playing';
        // An accept can come before its firmware ACK. Send it once the board is ready.
        if (active.seat === 1 && active.pending) void sendPending();
        draw();
      }
    } catch (_) {
      if (match === active) { active.phase = 'failed'; note = 'The game could not start.'; draw(); }
    }
  }

  function receive(key, event) {
    if (!match && event.action === invite) {
      if (!inviteFrom) { inviteFrom = { key, id: event.id, game: event.game }; draw(); }
      return;
    }
    if (!match || match.id !== event.id || match.key !== key || match.game !== event.game) return;
    if (event.action === accept && match.phase === 'waiting') {
      match.pending = null;
      note = '';
      void loadGame(match);
    } else if (event.action === leave) {
      // Either seat can leave while a turn is in flight with the same revision.
      match.pending = null;
      match.phase = 'failed';
      note = 'The other player left the match.';
      draw();
    } else if (event.action === turn && match.phase === 'playing' && event.revision === match.revision + 1) {
      // An ordered reply proves the peer received the preceding message even if its ACK was lost.
      match.pending = null;
      match.revision = event.revision;
      note = '';
      if (!match.sync.receive(event.payload)) {
        match.phase = 'failed';
        note = 'The two game states disagree. Start a new match.';
      }
      draw();
    }
  }

  function queueTurn(active, bytes) {
    if (!link || match !== active || active.pending || !bytes.length || bytes.length > maxTurnBytes) return;
    active.pending = eventBytes(active.game.wireId, active.id, ++active.revision, turn, bytes);
    void sendPending();
  }

  async function sendPending() {
    const active = match;
    if (!link || !active?.pending || active.sending) return;
    const packet = active.pending;
    active.sending = true;
    note = 'Sending over LoRa...';
    draw();
    try {
      await link.sendEvent(active.key, packet);
      if (match === active && active.pending === packet) {
        active.pending = null;
        note = 'Delivered to the other Companion.';
      }
    } catch (error) {
      if (match === active && active.pending === packet) note = `${error.message} Retry sends the same event.`;
    } finally {
      active.sending = false;
      if (match === active) draw();
    }
  }

  function startMatch(key, game) {
    if (!link || match || !game || !peerList.some((peer) => peer.key === key)) return;
    const id = crypto.getRandomValues(new Uint32Array(1))[0] || 1;
    match = makeMatch(game, id, key, 0, 'waiting');
    inviteFrom = null;
    match.pending = eventBytes(game.wireId, id, 0, invite);
    void sendPending();
  }

  function acceptMatch() {
    if (!link || !inviteFrom || match) return;
    const { game, id, key } = inviteFrom;
    match = makeMatch(game, id, key, 1, 'loading');
    inviteFrom = null;
    match.pending = eventBytes(game.wireId, id, 0, accept);
    void loadGame(match);
  }

  async function leaveMatch() {
    const previous = match;
    if (!previous || previous.sending) return;
    const transport = link;
    match = null;
    note = '';
    draw();
    if (transport) {
      try { await transport.sendEvent(previous.key, eventBytes(previous.game.wireId, previous.id, previous.revision + 1, leave)); }
      catch (_) { /* Leaving only requires ending the local session. */ }
    }
  }

  function draw() {
    if (!opened) return;
    const focused = play.contains(document.activeElement) ? document.activeElement.dataset.gameKey : null;
    const body = [element('h3', match ? `${match.game.name} over LoRa` : 'LoRa games')];
    const info = element('p', note, 'game-score');
    info.setAttribute('role', 'status');
    if (!link) body.push(element('p', 'Reconnect your Companion to continue.'));
    if (match) {
      const peer = peerList.find(({ key }) => key === match.key) || { key: match.key };
      const heading = element('p', match.phase === 'waiting' ? `Waiting for ${contactName(peer)} to accept.` :
        match.phase === 'loading' ? 'Loading game...' : `${contactName(peer)} / You are player ${match.seat + 1}.`, 'game-status');
      heading.setAttribute('role', 'status');
      body.push(heading);
      if (match.phase === 'playing' && match.view) {
        match.sync.refresh();
        body.push(match.view);
      }
      const controls = actions();
      if (match.pending) controls.append(button('Retry delivery', sendPending, { disabled: !link || match.sending }));
      controls.append(button('Leave match', leaveMatch, { disabled: match.sending }));
      body.push(controls, info);
    } else if (link) {
      if (inviteFrom) {
        const sender = peerList.find(({ key }) => key === inviteFrom.key) || { key: inviteFrom.key };
        body.push(element('p', `${contactName(sender)} invited you to play ${inviteFrom.game.name}.`), actions(button('Accept match', acceptMatch),
          button('Dismiss invitation', () => { inviteFrom = null; draw(); })));
      }
      const contacts = element('select');
      contacts.setAttribute('aria-label', 'Opponent');
      contacts.dataset.gameKey = 'Opponent';
      const previous = play.querySelector('select')?.value;
      if (peerList.length) {
        for (const peer of peerList) {
          const option = element('option', contactName(peer));
          option.value = peer.key;
          contacts.append(option);
        }
        if (peerList.some((peer) => peer.key === previous)) contacts.value = previous;
      } else {
        contacts.append(element('option', contactLoading ? 'Loading contacts...' : 'No Companion contacts'));
        contacts.disabled = true;
      }
      const gamePicker = element('select');
      gamePicker.setAttribute('aria-label', 'Game');
      gamePicker.dataset.gameKey = 'Game';
      const previousGame = play.querySelector('select[data-game-key="Game"]')?.value;
      for (const game of games) {
        const option = element('option', game.name);
        option.value = game.id;
        gamePicker.append(option);
      }
      gamePicker.value = previousGame || 'four-in-a-row';
      const controls = actions(gamePicker, contacts, button('Send invite', () => {
        startMatch(contacts.value, games.find(({ id }) => id === gamePicker.value));
      }, { disabled: !peerList.length }),
        button('Refresh contacts', refresh, { disabled: contactLoading }));
      body.push(element('p', 'Add each other as contacts on both radios. Keep this panel open to receive invitations and turns.'), controls, info);
    }
    play.replaceChildren(...body);
    if (focused) [...play.querySelectorAll('[data-game-key]:not(:disabled)')]
      .find((control) => control.dataset.gameKey === focused)?.focus({ preventScroll: true });
  }
}
