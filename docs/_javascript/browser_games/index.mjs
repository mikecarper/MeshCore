import { button, element, actions } from './ui.mjs?v=3';
import { checkers, lineGame, reversi, seaBattle, territory } from './boards.mjs?v=4';
import { artillery, chess, expedition } from './strategy.mjs?v=4';
import { diceScoring, trivia, wordGrid, wordGuess } from './party.mjs?v=4';
import { mountNetwork } from './network.mjs?v=7';
import { holdem } from './holdem.mjs?v=8';
import { kingsCorner } from './kings-corner.mjs?v=2';
import { kingsCornerRoom } from './kings-corner-room.mjs?v=4';
import { manualGame, readInvitation } from './manual.mjs?v=4';

const holdemGame = {
  id: 'holdem', wireId: 20, name: 'Texas Hold\u2019em', maxPlayers: 4, players: '2-4 players', group: 'Card games',
  rules: 'Make the best five-card hand from your two cards and the community cards. Play with virtual chips.',
  create: async (online) => (await import('./holdem-local.mjs?v=4')).holdemLocal(online),
  room: holdem,
};
const games = [
  { id: 'kings-corner', wireId: 8, name: 'Kings Corner', maxPlayers: 4, players: '2-4 players', group: 'Card games',
    rules: 'Build descending piles in alternating colors. Kings open the corners. Move a card or a whole pile, then end your turn. Empty your hand to win.',
    create: kingsCorner, room: kingsCornerRoom },
  holdemGame,
  { id: 'artillery', wireId: 1, name: 'Scorched Earth-style Artillery', maxPlayers: 4, players: 'Solo or 2-4 players', group: 'Strategy',
    rules: 'Set an angle and power, then fire. Wind changes between shots. The last tank standing wins.', create: artillery },
  { id: 'sea-battle', wireId: 12, name: 'Battleship-style', players: '2 players', group: 'Strategy',
    rules: 'Shuffle and lock each secret fleet. Pass the screen between turns. Sink all three opposing ships to win.', create: seaBattle },
  { id: 'hex-territory', wireId: 13, name: 'Hex Territory', maxPlayers: 4, players: '2-4 players', group: 'Strategy',
    rules: 'Claim empty hexes next to your own. Each hex and each shared edge between your hexes scores one point. Play until the board fills.', create: territory },
  { id: 'expedition', wireId: 14, name: 'Expedition', maxPlayers: 4, players: '2-4 players, co-op', group: 'Strategy',
    rules: 'Choose one route per player each round. Work together to reach the shelter in seven rounds with your shared supplies.', create: expedition },
  { id: 'four-in-a-row', wireId: 2, name: 'Connect Four', players: '2 players', group: 'Board games',
    rules: 'Drop a piece into a column. Connect four pieces horizontally, vertically, or diagonally to win.', create: (online) => lineGame(true, online) },
  { id: 'tic-tac-toe', wireId: 15, name: 'Tic-tac-toe', players: '2 players', group: 'Board games',
    rules: 'Pick an empty square. Three of your marks in a straight line wins.', create: (online) => lineGame(false, online) },
  { id: 'reversi', wireId: 4, name: 'Reversi (Othello)', players: '2 players', group: 'Board games',
    rules: 'Place a disc to trap and flip opposing discs. If you cannot flip anything, your turn is skipped. The most discs wins.', create: reversi },
  { id: 'checkers', wireId: 6, name: 'Checkers', players: '2 players', group: 'Board games',
    rules: 'Select a piece, then its destination. Jumps are mandatory. Reach the last row to crown a king.', create: checkers },
  // Chess rules are provided by the vendored chess.js release (see chess.LICENSE).
  { id: 'chess', wireId: 5, name: 'Chess', players: '2 players', group: 'Board games',
    rules: 'Select a piece, then its destination. Uppercase letters are White. Lowercase letters are Black. Checkmate to win.',
    create: async (online) => chess((await import('./chess-1.4.0.mjs')).Chess, online) },
  { id: 'word-grid', wireId: 16, name: 'Boggle-style Word Grid', maxPlayers: 4, players: '1-4 players', group: 'Words and party',
    rules: 'Link adjacent letters to make words from the puzzle dictionary. Each letter scores one point. Finish to hand off the board.', create: wordGrid },
  { id: 'word-guess', wireId: 17, name: 'Hangman', maxPlayers: 4, players: 'Solo or 2-4 players', group: 'Words and party',
    rules: 'Use the category as your hint. Pick letters to reveal the word before your seventh miss.', create: wordGuess },
  { id: 'trivia', wireId: 18, name: 'Trivia', maxPlayers: 4, players: '1-4 players', group: 'Words and party',
    rules: 'Take turns answering eight questions. The answer appears after everyone has chosen.', create: trivia },
  { id: 'dice', wireId: 19, name: 'Yahtzee-style Dice', maxPlayers: 4, players: '1-4 players', group: 'Words and party',
    rules: 'Roll up to three times per turn. Tap dice to keep them, then score one unused category. Score 63 in Ones through Sixes to earn a 35 point bonus.', create: diceScoring },
];

function mount(root, connection) {
  let current = null, changing = false;
  const lobby = element('div', undefined, 'game-lobby');
  lobby.tabIndex = -1;
  const hint = element('p');
  const resume = button('', () => showCurrent());
  const network = mountNetwork(connection, games, connectionChanged, (game) => open(game, 'lora'));
  const connectionPanel = connection.closest('details') ?? connection;
  const defaultMode = () => network.connected ? 'lora' : 'manual';
  const hasMatch = () => current?.mode === 'local' || Boolean(current?.view?.hasMatch?.());

  function updateLobby() {
    hint.textContent = network.connected
      ? 'Choose a game to invite a Companion contact over LoRa.'
      : 'Choose a game to play by copying invitation and turn codes into your chat.';
    resume.hidden = !hasMatch();
    if (!resume.hidden) {
      resume.textContent = `Resume ${current.game.name}`;
      resume.setAttribute('aria-label', resume.textContent);
    }
  }

  function connectionChanged() {
    updateLobby();
    if (!current || changing) return;
    current.radioOption.disabled = !network.connected;
    if (root.contains(current.screen) && !hasMatch() &&
        (current.automatic || current.mode === 'lora' && !network.connected) && current.mode !== defaultMode())
      void open(current.game, defaultMode(), { automatic: true });
  }

  function setHash(slug) {
    const url = new URL(location.href);
    url.hash = slug;
    history.replaceState(history.state, '', url);
  }

  function showCurrent() {
    root.replaceChildren(current.screen);
    current.title.focus({ preventScroll: true });
    root.scrollIntoView({ block: 'nearest' });
    setHash(current.game.id + (current.mode === 'room' ? '-room' : ''));
  }

  async function closeCurrent() {
    const previous = current;
    current = null;
    if (previous?.mode === 'lora') await network.close();
    if (previous?.view?.dispose) await previous.view.dispose();
    connectionPanel.hidden = false;
  }

  async function showLobby() {
    if (changing) return;
    const previous = current?.game.id;
    if (!hasMatch()) {
      changing = true;
      try { await closeCurrent(); } finally { changing = false; }
    }
    updateLobby();
    root.replaceChildren(lobby);
    setHash('');
    (resume.hidden ? lobby.querySelector(`[data-game-id="${previous}"]`) ?? lobby : resume).focus({ preventScroll: true });
  }

  async function open(game, mode, { invitation, restart = false, automatic = !mode } = {}) {
    if (changing) return;
    if (current?.game === game && (!mode || mode === current.mode) && !restart &&
        (!invitation || current.view?.matchesInvitation?.(invitation))) {
      showCurrent();
      return;
    }
    if (hasMatch()) {
      const next = invitation ? 'join this invitation' : restart ? 'start a new match' :
        current.game === game ? 'switch play modes' : `open ${game.name}`;
      if (!confirm(`Leave your ${current.game.name} match to ${next}?`)) {
        if (root.contains(current.screen)) showCurrent();
        else setHash('');
        return;
      }
    }
    changing = true;
    try {
      const loading = element('p', `Opening ${game.name}...`, 'game-score');
      loading.setAttribute('role', 'status');
      root.replaceChildren(loading);
      await closeCurrent();
      if (!mode || mode === 'lora' && !network.connected) mode = defaultMode();
      if (mode === 'room') {
        await network.disconnect();
        connectionPanel.hidden = true;
      }
      const screen = element('section', undefined, 'game-screen');
      const title = element('h2', game.name);
      title.tabIndex = -1;
      const picker = element('select');
      const modes = [['manual', 'Copy and paste messages'], ['lora', 'Companion over LoRa'], ['local', 'Play on this screen']];
      if (game.room) modes.push(['room', 'Room Server dealer']);
      for (const [value, text] of modes) {
        const option = element('option', text);
        option.value = value;
        picker.append(option);
      }
      const radioOption = picker.querySelector('option[value="lora"]');
      radioOption.disabled = !network.connected;
      picker.value = mode;
      picker.onchange = () => {
        const next = picker.value;
        picker.value = mode;
        void open(game, next);
      };
      const field = element('div', undefined, 'game-field');
      const label = element('label', 'Play mode');
      picker.id = 'game-play-mode';
      label.htmlFor = picker.id;
      field.append(label, picker);
      const toolbar = actions(button('All games', showLobby), field);
      toolbar.classList.add('game-toolbar');
      if (mode === 'local') toolbar.append(button('New game', () => open(game, mode, { restart: true })));
      const rules = mode === 'room' ? 'Connect a Companion and sign in with your room writer password for private hands.' : game.rules;
      screen.append(toolbar, title, element('p', rules, 'game-rules'), loading);
      current = { game, mode, automatic, screen, title, radioOption, view: null };
      showCurrent();
      switch (mode) {
        case 'manual': current.view = manualGame(game, invitation); break;
        case 'lora': current.view = network.open(game); break;
        case 'room': current.view = game.room(); break;
        case 'local': current.view = await game.create(); break;
      }
      loading.replaceWith(current.view);
    } catch (error) {
      await closeCurrent();
      updateLobby();
      root.replaceChildren(lobby);
      setHash('');
      joinStatus.textContent = `Could not open ${game.name}. Try again.`;
      console.error('Game failed to start', error);
    } finally { changing = false; }
  }

  const join = element('details');
  const code = element('textarea');
  code.placeholder = 'Paste invitation code';
  code.setAttribute('aria-label', 'Invitation code');
  code.autocapitalize = 'off';
  code.spellcheck = false;
  const joinStatus = element('p', '', 'game-score');
  joinStatus.setAttribute('role', 'status');
  const joinButton = button('Open invitation', async () => {
    try {
      const invitation = readInvitation(code.value, games);
      await open(invitation.game, 'manual', { invitation });
      if (current?.view?.matchesInvitation?.(invitation) && !root.contains(lobby)) {
        code.value = joinStatus.textContent = '';
        join.open = false;
      }
    } catch (error) { joinStatus.textContent = error.message; }
  });
  join.className = 'game-join';
  join.append(element('summary', 'Join with an invitation code'), code, actions(joinButton));
  lobby.append(element('h2', 'Choose a game'), hint, resume, join, joinStatus);
  for (const group of new Set(games.map((game) => game.group))) {
    const section = element('section', undefined, 'game-shelf');
    const tiles = element('div', undefined, 'game-tiles');
    for (const game of games.filter((item) => item.group === group)) {
      const tile = button('', () => open(game), { className: 'game-tile', label: game.name });
      tile.dataset.gameId = game.id;
      const preview = element('img', undefined, 'game-preview');
      preview.src = new URL(`../../_assets/browser-games/${game.id}.jpg`, import.meta.url).href;
      preview.alt = '';
      preview.width = 384;
      preview.height = 240;
      preview.loading = 'lazy';
      preview.decoding = 'async';
      const label = element('span', undefined, 'game-tile-text');
      label.append(element('strong', game.name), element('span', game.players));
      tile.append(preview, label);
      tiles.append(tile);
    }
    section.append(element('h2', group), tiles);
    lobby.append(section);
  }
  updateLobby();
  root.replaceChildren(lobby);
  function openLinkedGame() {
    const slug = location.hash.slice(1);
    if (!slug && current) { void showLobby(); return; }
    const useRoom = slug.endsWith('-room');
    const id = useRoom ? slug.slice(0, -5) : slug;
    const game = games.find((item) => item.id === id && (!useRoom || item.room));
    if (game) void open(game, useRoom ? 'room' : undefined);
  }
  window.addEventListener('hashchange', openLinkedGame);
  openLinkedGame();
}

const root = document.getElementById('games-local');
const connection = document.getElementById('games-connection');
if (root && connection) mount(root, connection);
