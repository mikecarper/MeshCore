import { actions, button, element } from './ui.mjs?v=3';
import { Op, RoomCompanion, matchLabel, tableList } from './holdem-room.mjs?v=6';

export function field(text, control) {
  const label = element('label', undefined, 'poker-field');
  label.append(element('span', text), control);
  return label;
}

function option(label, value) {
  const item = element('option', label);
  item.value = value;
  return item;
}

export function roomGame({ gameId, name, slug, parseState, renderTable, waiting }) {
  const root = element('div', undefined, 'poker-game');
  const connection = element('select');
  if (navigator.bluetooth) connection.append(option('Bluetooth Companion', 'bluetooth'));
  if (navigator.serial) connection.append(option('USB Companion', 'usb'));
  const canConnect = connection.options.length > 0;
  for (const value of [new URLSearchParams(location.search).get('connection'), 'usb', 'bluetooth']) {
    if ([...connection.options].some((item) => item.value === value)) {
      connection.value = value;
      break;
    }
  }
  const connect = button('Connect Companion', connectCompanion);
  const disconnect = button('Disconnect', () => disconnectCompanion());
  disconnect.hidden = true;
  const connectPanel = element('div');
  if (canConnect) connectPanel.append(field('Connection', connection), actions(connect, disconnect));
  const appleMobile = /iPhone|iPad|iPod/i.test(navigator.userAgent) ||
    (navigator.platform === 'MacIntel' && navigator.maxTouchPoints > 1);
  if (appleMobile && !navigator.bluetooth) {
    const help = element('p', undefined, 'game-score');
    const install = element('a', 'Install Bluefy');
    install.href = 'https://apps.apple.com/us/app/bluefy-web-ble-browser/id1492822055';
    const open = element('a', `open ${name} in Bluefy`);
    const link = new URL(location.href);
    link.searchParams.set('connection', 'bluetooth');
    link.hash = slug + '-room';
    open.href = 'bluefy://open?url=' + encodeURIComponent(link.href);
    help.append(install, ' and ', open, ' to use Bluetooth.');
    connectPanel.append(help);
  } else if (!canConnect) connectPanel.append(element('p', 'Open this page in Chrome or Edge with USB or Bluetooth support.'));

  const roomSelect = element('select');
  const password = element('input');
  password.type = 'password';
  password.autocomplete = 'off';
  password.maxLength = 15;
  const signIn = button('Open room', openRoom);
  const reload = button('Reload contacts', () => run(loadContacts, 'Loading contacts\u2026'));
  const roomPanel = element('div');
  roomPanel.hidden = true;
  roomPanel.append(field('Room', roomSelect), field('Room password', password), actions(signIn, reload));
  const status = element('p', '', 'game-status');
  status.setAttribute('role', 'status');
  const tablesPanel = element('div');
  const tablePanel = element('div');
  root.append(connectPanel, roomPanel, status, tablesPanel, tablePanel);

  let client, controller, table, tables = [], contacts = [];
  let busy = false, ready = false, listed = false, disposed = false, uncertain = false;
  let pollTimer, pollDelay = 15000;
  const describe = (key) => {
    const found = contacts.filter((contact) => contact.key.startsWith(key));
    return found.length === 1 ? found[0].name : key;
  };
  const playerName = (seat) => seat === table.seat ? 'You' : describe(table.players[seat].key);

  function controls() {
    connection.disabled = Boolean(controller);
    connect.hidden = Boolean(controller);
    disconnect.hidden = !controller;
    roomPanel.hidden = !ready || Boolean(table);
    roomSelect.disabled = password.disabled = reload.disabled = busy;
    signIn.disabled = busy || !roomSelect.value;
    tablesPanel.hidden = !listed || Boolean(table);
    tablePanel.hidden = !table;
  }

  function render() {
    controls();
    if (tablesPanel.hidden) tablesPanel.replaceChildren();
    else {
      const buttons = actions(
        button('Create table', createTable, { disabled: busy }),
        button('Refresh tables', () => run(loadTables, 'Loading tables\u2026'), { disabled: busy }),
      );
      const list = element('div', undefined, 'game-choices');
      for (const entry of tables) {
        list.append(button(
          `Table ${matchLabel(entry.match)} \u00b7 ${entry.seats}/4 \u00b7 ${entry.started ? 'In play' : 'Open'}`,
          () => openTable(entry), { disabled: busy }));
      }
      tablesPanel.replaceChildren(buttons, list);
      if (!tables.length) tablesPanel.append(element('p', `No ${name} tables yet.`, 'game-score'));
    }
    if (tablePanel.hidden) tablePanel.replaceChildren();
    else drawTable();
  }

  function drawTable() {
    const focused = tablePanel.contains(document.activeElement) ? document.activeElement : null;
    const headline = element('h3', `Table ${matchLabel(table.match)}`);
    const content = renderTable(table, { playerName, move, change, busy, uncertain, draw: drawTable });
    const navigation = actions(
      button('Refresh hand', () => run(refreshHand, 'Checking the table\u2026'), { disabled: busy }),
      button('Back to tables', () => run(async () => {
        table = null;
        uncertain = false;
        await loadTables();
      }, 'Loading tables\u2026'), { disabled: busy }),
    );
    if (table.seat === 0) navigation.append(button('Close table', () => {
      if (window.confirm('Close this table for everyone?')) change(Op.Close, [], 'Closing table\u2026');
    }, { disabled: busy || uncertain }));
    tablePanel.replaceChildren(headline, ...content, navigation);
    if (focused) {
      const controls = [...tablePanel.querySelectorAll('button:not(:disabled), input:not(:disabled)')];
      const original = controls.find((control) => focused.dataset.gameKey && control.dataset.gameKey === focused.dataset.gameKey);
      (original ?? controls[0])?.focus({ preventScroll: true });
    }
  }

  function schedulePoll() {
    clearTimeout(pollTimer);
    if (disposed || document.hidden || busy || !table) return;
    if (waiting(table) || uncertain) {
      pollTimer = setTimeout(() => run(refreshHand, '', { quiet: true }), pollDelay);
    }
  }

  async function run(work, message, { quiet = false } = {}) {
    if (busy || disposed) return;
    const current = controller;
    busy = true;
    clearTimeout(pollTimer);
    status.textContent = message;
    if (!quiet) render();
    try {
      await work();
      pollDelay = 15000;
      if (current === controller) status.textContent = '';
    } catch (error) {
      if (current === controller && !disposed) {
        pollDelay = 30000;
        status.textContent = error.message;
      }
    } finally {
      if (current === controller) {
        busy = false;
        if (!disposed) render();
        schedulePoll();
      }
    }
  }

  async function connectCompanion() {
    if (controller) return;
    const attempt = controller = new AbortController();
    await run(async () => {
      try {
        const kind = connection.value === 'bluetooth' ? 'Bluetooth' : 'USB';
        client = new RoomCompanion(kind, { signal: attempt.signal, onLost: (error) => {
          if (ready && controller === attempt) disconnectCompanion(error.message);
        } });
        await client.open();
        if (attempt.signal.aborted) return;
        await loadContacts();
        if (attempt.signal.aborted) return;
        ready = true;
      } catch (error) {
        if (controller === attempt) await disconnectCompanion(error.message);
      }
    }, 'Connecting to Companion\u2026');
  }

  async function disconnectCompanion(message = '') {
    const attempt = controller;
    attempt?.abort();
    clearTimeout(pollTimer);
    const oldClient = client;
    client = null;
    ready = listed = uncertain = false;
    table = null;
    tables = contacts = [];
    password.value = '';
    if (oldClient) await oldClient.close();
    if (controller === attempt) {
      controller = null;
      busy = false;
      status.textContent = message;
      if (!disposed) render();
    }
  }

  async function loadContacts() {
    contacts = await client.contacts();
    const previous = roomSelect.value;
    const rooms = contacts.filter((contact) => contact.room).sort((a, b) => a.name.localeCompare(b.name));
    roomSelect.replaceChildren(...rooms.map((room) => option(room.name, room.key)));
    if (rooms.some((room) => room.key === previous)) roomSelect.value = previous;
    if (!rooms.length) roomSelect.append(option('No rooms in contacts. Add one in your MeshCore app.', ''));
  }

  function openRoom() {
    const room = roomSelect.value;
    const secret = password.value;
    password.value = '';
    return run(async () => {
      listed = false;
      table = null;
      await client.login(room, secret);
      await loadTables();
    }, 'Signing in over LoRa\u2026');
  }

  async function loadTables() {
    try {
      tables = tableList(await client.game(Op.List, 0, 0, [gameId]), gameId);
      listed = true;
    } catch (error) {
      if (error.status === 1) throw Error(`Update the room firmware to enable ${name}.`);
      throw error;
    }
  }

  function showHand(reply) {
    table = parseState(reply);
    uncertain = false;
  }

  async function refreshHand() {
    try {
      showHand(await client.game(Op.State, table.match));
    } catch (error) {
      if (error.status === 4) {
        table = null;
        uncertain = false;
        await loadTables();
      }
      throw error;
    }
  }

  function createTable() {
    const id = new Uint32Array(1);
    do { crypto.getRandomValues(id); } while (!id[0]);
    return run(async () => showHand(await client.game(Op.Create, id[0], 0, [gameId])), 'Creating table\u2026');
  }

  function openTable(entry) {
    return run(async () => {
      try {
        showHand(await client.game(Op.Join, entry.match, entry.seats));
      } catch (error) {
        if (error.status === 6) showHand(await client.game(Op.Join, entry.match, error.revision));
        else if (error.status === 1 && entry.started) throw Error('Only seated players can reopen a game in progress.');
        else throw error;
      }
    }, 'Opening table\u2026');
  }

  function change(op, body, message) {
    return run(async () => {
      const { match, revision } = table;
      try {
        const reply = await client.game(op, match, revision, body);
        if (op === Op.Close) {
          table = null;
          await loadTables();
        } else showHand(reply);
      } catch (error) {
        // A lost response can follow a successful move. Read the current
        // revision before enabling another action, and never resend the move.
        if (table && [undefined, 4, 6, 7].includes(error.status)) {
          uncertain = true;
          await refreshHand().catch(() => {});
        }
        throw error;
      }
    }, message);
  }

  function move(body) {
    return change(Op.Move, body, 'Sending move\u2026');
  }

  document.addEventListener('visibilitychange', schedulePoll);
  root.dispose = () => {
    disposed = true;
    document.removeEventListener('visibilitychange', schedulePoll);
    return disconnectCompanion();
  };
  render();
  return root;
}
