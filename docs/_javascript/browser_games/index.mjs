import { button, element, actions } from './ui.mjs?v=3';
import { checkers, lineGame, reversi, seaBattle, territory } from './boards.mjs?v=3';
import { artillery, chess, expedition } from './strategy.mjs?v=3';
import { diceScoring, trivia, wordGrid, wordGuess } from './party.mjs?v=3';
import { mountNetwork } from './network.mjs?v=5';
import { holdem } from './holdem.mjs?v=7';
import { kingsCorner } from './kings-corner.mjs?v=1';
import { kingsCornerRoom } from './kings-corner-room.mjs?v=2';
import { mountManual } from './manual.mjs?v=2';

const holdemGame = {
  id: 'holdem', wireId: 20, name: 'Texas Hold\u2019em', players: '2-4 players', group: 'Card games',
  rules: 'Make the best five-card hand from your two cards and the community cards. Play with virtual chips.',
  create: async (online) => (await import('./holdem-local.mjs?v=2')).holdemLocal(online),
  room: holdem,
};
const games = [
  { id: 'kings-corner', wireId: 8, name: 'Kings Corner', players: '2-4 players', group: 'Card games',
    rules: 'Build descending piles in alternating colors. Kings open the corners. Move a card or a whole pile, then end your turn. Empty your hand to win.',
    create: kingsCorner, room: kingsCornerRoom },
  holdemGame,
  { id: 'artillery', wireId: 1, name: 'Scorched Earth-style Artillery', players: 'Solo or 2-4 players', group: 'Strategy',
    rules: 'Set an angle and power, then fire. Wind changes between shots. The last tank standing wins.', create: artillery },
  { id: 'sea-battle', wireId: 12, name: 'Battleship-style', players: '2 players', group: 'Strategy',
    rules: 'Shuffle and lock each secret fleet. Pass the screen between turns. Sink all three opposing ships to win.', create: seaBattle },
  { id: 'hex-territory', wireId: 13, name: 'Hex Territory', players: '2-4 players', group: 'Strategy',
    rules: 'Claim empty hexes next to your own. Each hex and each shared edge between your hexes scores one point. Play until the board fills.', create: territory },
  { id: 'expedition', wireId: 14, name: 'Expedition', players: '2-4 players, co-op', group: 'Strategy',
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
  { id: 'word-grid', wireId: 16, name: 'Boggle-style Word Grid', players: '1-4 players', group: 'Words and party',
    rules: 'Link adjacent letters to make words from the puzzle dictionary. Each letter scores one point. Finish to hand off the board.', create: wordGrid },
  { id: 'word-guess', wireId: 17, name: 'Hangman', players: 'Solo', group: 'Words and party',
    rules: 'Use the category as your hint. Pick letters to reveal the word before your seventh miss.', create: wordGuess },
  { id: 'trivia', wireId: 18, name: 'Trivia', players: '1-4 players', group: 'Words and party',
    rules: 'Take turns answering eight questions. The answer appears after everyone has chosen.', create: trivia },
  { id: 'dice', wireId: 19, name: 'Yahtzee-style Dice', players: '1-4 players', group: 'Words and party',
    rules: 'Roll up to three times per turn. Tap dice to keep them, then score one unused category. Score 63 in Ones through Sixes to earn a 35 point bonus.', create: diceScoring },
];

function mount(root) {
  const sessions = new Map();
  const manualSessions = new Map();
  let selected = '';
  let inRoom = false;
  let activeView;
  const lobby = element('div', undefined, 'game-lobby');
  lobby.tabIndex = -1;

  function showLobby() {
    const previous = selected;
    selected = '';
    activeView?.dispose?.();
    activeView = null;
    root.replaceChildren(lobby);
    (lobby.querySelector(`[data-game-id="${previous}"]`) ?? lobby).focus({ preventScroll: true });
  }

  async function open(game, restart = false, useRoom = false, useManual = false) {
    const closing = activeView?.dispose?.();
    activeView = null;
    selected = game.id;
    inRoom = useRoom;
    const title = element('h2', game.name);
    title.tabIndex = -1;
    const rules = element('p', useRoom ? 'Connect a Companion and sign in with your room writer password. The room deals the private cards.' : game.rules, 'game-rules');
    const screen = element('section', undefined, 'game-screen');
    const loading = element('p', 'Starting game...', 'game-score');
    loading.setAttribute('role', 'status');
    const toolbar = actions(button('All games', showLobby));
    if (useRoom || useManual) toolbar.append(button('Play on this screen', () => open(game)));
    else {
      toolbar.append(button('New game', () => open(game, true)));
      toolbar.append(button('Play by copying messages', () => open(game, false, false, true)));
      if (game.room) toolbar.append(button('Use a Room Server as dealer', () => open(game, false, true)));
    }
    toolbar.classList.add('game-toolbar');
    screen.append(toolbar, title, rules, loading);
    root.replaceChildren(screen);
    title.focus({ preventScroll: true });
    root.scrollIntoView({ block: 'nearest' });
    try {
      if (closing) await closing;
      if (!root.contains(screen)) return;
      let pending;
      if (useManual) {
        pending = manualSessions.get(game.id);
        if (!pending) {
          pending = element('section', undefined, 'game-manual-panel');
          mountManual(pending, [game]);
          manualSessions.set(game.id, pending);
        }
      } else {
        pending = useRoom ? game.room() : restart ? game.create() : sessions.get(game.id) ?? game.create();
        if (!useRoom) sessions.set(game.id, pending);
      }
      const view = await pending;
      if (root.contains(screen)) {
        activeView = view;
        loading.replaceWith(view);
      } else view.dispose?.();
    } catch (error) {
      if (root.contains(screen)) {
        sessions.delete(game.id);
        loading.textContent = 'This game could not start. Go back to the games list to try again.';
      }
      console.error('Game failed to start', error);
    }
  }

  const choices = games;
  lobby.append(element('h2', 'Play on this screen'),
    element('p', 'Share one screen for multiplayer, or choose a solo game.'));
  for (const group of new Set(choices.map((game) => game.group))) {
    const section = element('section', undefined, 'game-shelf');
    const tiles = element('div', undefined, 'game-tiles');
    for (const game of choices.filter((item) => item.group === group)) {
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
  root.replaceChildren(lobby);
  function openLinkedGame() {
    const slug = location.hash.slice(1);
    const useRoom = slug.endsWith('-room');
    const id = useRoom ? slug.slice(0, -5) : slug;
    const linkedGame = choices.find((game) => game.id === id && (!useRoom || game.room));
    if (linkedGame && (linkedGame.id !== selected || inRoom !== useRoom))
      open(linkedGame, false, useRoom);
  }
  window.addEventListener('hashchange', openLinkedGame);
  openLinkedGame();
}

const root = document.getElementById('games-local');
if (root) mount(root);
const connection = document.getElementById('games-connection');
if (connection) mountNetwork(connection, games);
const manual = document.getElementById('games-manual');
if (manual) mountManual(manual, games);
