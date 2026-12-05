import { button, element, actions } from './ui.mjs?v=3';
import { checkers, lineGame, reversi, seaBattle, territory } from './boards.mjs?v=3';
import { artillery, chess, expedition } from './strategy.mjs?v=3';
import { diceScoring, trivia, wordGrid, wordGuess } from './party.mjs?v=3';
import { mountNetwork } from './network.mjs?v=3';

const games = [
  { id: 'artillery', wireId: 1, name: 'Artillery', players: 'Solo or 2-4 players', group: 'Strategy',
    rules: 'Set an angle and power, then fire. Wind changes between shots. The last tank standing wins.', create: artillery },
  { id: 'sea-battle', wireId: 12, name: 'Sea Battle', players: '2 players', group: 'Strategy',
    rules: 'Shuffle and lock each secret fleet. Pass the screen between turns. Sink all three opposing ships to win.', create: seaBattle },
  { id: 'hex-territory', wireId: 13, name: 'Hex Territory', players: '2-4 players', group: 'Strategy',
    rules: 'Claim empty hexes next to your own. Each hex and each shared edge between your hexes scores one point. Play until the board fills.', create: territory },
  { id: 'expedition', wireId: 14, name: 'Expedition', players: '2-4 players, co-op', group: 'Strategy',
    rules: 'Choose one route per player each round. Work together to reach the shelter in seven rounds with your shared supplies.', create: expedition },
  { id: 'four-in-a-row', wireId: 2, name: 'Four in a Row', players: '2 players', group: 'Board games',
    rules: 'Drop a piece into a column. Connect four pieces horizontally, vertically, or diagonally to win.', create: (online) => lineGame(true, online) },
  { id: 'tic-tac-toe', wireId: 15, name: 'Tic-tac-toe', players: '2 players', group: 'Board games',
    rules: 'Pick an empty square. Three of your marks in a straight line wins.', create: (online) => lineGame(false, online) },
  { id: 'reversi', wireId: 4, name: 'Reversi', players: '2 players', group: 'Board games',
    rules: 'Place a disc to trap and flip opposing discs. If you cannot flip anything, your turn is skipped. The most discs wins.', create: reversi },
  { id: 'checkers', wireId: 6, name: 'Checkers', players: '2 players', group: 'Board games',
    rules: 'Select a piece, then its destination. Jumps are mandatory. Reach the last row to crown a king.', create: checkers },
  // Chess rules are provided by the vendored chess.js release (see chess.LICENSE).
  { id: 'chess', wireId: 5, name: 'Chess', players: '2 players', group: 'Board games',
    rules: 'Select a piece, then its destination. Uppercase letters are White. Lowercase letters are Black. Checkmate to win.',
    create: async (online) => chess((await import('./chess-1.4.0.mjs')).Chess, online) },
  { id: 'word-grid', wireId: 16, name: 'Word Grid', players: '1-4 players', group: 'Words and party',
    rules: 'Link adjacent letters to make words from the puzzle dictionary. Each letter scores one point. Finish to hand off the board.', create: wordGrid },
  { id: 'word-guess', wireId: 17, name: 'Word Guess', players: 'Solo', group: 'Words and party',
    rules: 'Use the category as your hint. Pick letters to reveal the word before your seventh miss.', create: wordGuess },
  { id: 'trivia', wireId: 18, name: 'Trivia', players: '1-4 players', group: 'Words and party',
    rules: 'Take turns answering eight questions. The answer appears after everyone has chosen.', create: trivia },
  { id: 'dice', wireId: 19, name: 'Dice Scoring', players: '1-4 players', group: 'Words and party',
    rules: 'Roll up to three times per turn. Tap dice to keep them, then score one unused category. Score 63 in Ones through Sixes to earn a 35 point bonus.', create: diceScoring },
];

function mount(root) {
  const sessions = new Map();
  let selected = '';
  const lobby = element('div', undefined, 'game-lobby');
  lobby.tabIndex = -1;
  lobby.append(element('h2', 'Play on this screen'),
    element('p', 'Share one screen for multiplayer, or choose a solo game.'));

  function showLobby() {
    const previous = selected;
    selected = '';
    root.replaceChildren(lobby);
    (lobby.querySelector(`[data-game-id="${previous}"]`) ?? lobby).focus({ preventScroll: true });
  }

  async function open(game, restart = false) {
    selected = game.id;
    const title = element('h2', game.name);
    title.tabIndex = -1;
    const rules = element('p', game.rules, 'game-rules');
    const screen = element('section', undefined, 'game-screen');
    const loading = element('p', 'Starting game...', 'game-score');
    loading.setAttribute('role', 'status');
    const toolbar = actions(button('All games', showLobby), button('New game', () => open(game, true)));
    toolbar.classList.add('game-toolbar');
    screen.append(toolbar, title, rules, loading);
    root.replaceChildren(screen);
    title.focus({ preventScroll: true });
    root.scrollIntoView({ block: 'nearest' });
    try {
      const pending = restart ? game.create() : sessions.get(game.id) ?? game.create();
      sessions.set(game.id, pending);
      const view = await pending;
      if (root.contains(screen)) loading.replaceWith(view);
    } catch (error) {
      if (root.contains(screen)) {
        sessions.delete(game.id);
        loading.textContent = 'This game could not start. Select New game to try again.';
      }
      console.error('Game failed to start', error);
    }
  }

  for (const group of new Set(games.map((game) => game.group))) {
    const section = element('section', undefined, 'game-shelf');
    const tiles = element('div', undefined, 'game-tiles');
    for (const game of games.filter((item) => item.group === group)) {
      const tile = button('', () => open(game), { className: 'game-tile', label: game.name });
      tile.dataset.gameId = game.id;
      const label = element('span', undefined, 'game-tile-text');
      label.append(element('strong', game.name), element('span', game.players));
      tile.append(label);
      tiles.append(tile);
    }
    section.append(element('h2', group), tiles);
    lobby.append(section);
  }
  root.replaceChildren(lobby);
}

const root = document.getElementById('games-local');
if (root) mount(root);
const connection = document.getElementById('games-connection');
if (connection) mountNetwork(connection, games);
