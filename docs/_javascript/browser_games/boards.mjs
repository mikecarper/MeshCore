import { actions, button, element, grid, playable, range, shuffle, startPrompt } from './ui.mjs?v=3';

const dirs = [[1, 0], [0, 1], [1, 1], [1, -1]];
const neighbors = [...dirs, ...dirs.map(([x, y]) => [-x, -y])];
const coord = (x, y) => `${'ABCDEFGH'[x]}${y + 1}`;

export function createLineBoard(gravity) {
  const width = gravity ? 7 : 3;
  const height = gravity ? 6 : 3;
  const goal = gravity ? 4 : 3;
  const cells = Array(width * height).fill('');
  const at = (x, y) => x >= 0 && x < width && y >= 0 && y < height ? cells[y * width + x] : undefined;
  const board = { width, height, gravity, cells, at, turn: 'X', result: '', revision: 0 };
  board.play = (x, y) => {
    if (gravity) {
      y = height - 1;
      while (y >= 0 && at(x, y)) y--;
    }
    if (board.result || at(x, y) !== '') return false;
    const turn = board.turn;
    cells[y * width + x] = turn;
    board.revision++;
    for (const [dx, dy] of dirs) {
      let count = 1;
      for (const sign of [-1, 1]) {
        for (let i = 1; at(x + i * dx * sign, y + i * dy * sign) === turn; i++) count++;
      }
      if (count >= goal) board.result = `${turn} wins.`;
    }
    if (!board.result && cells.every(Boolean)) board.result = 'Draw.';
    board.turn = turn === 'X' ? 'O' : 'X';
    return true;
  };
  return board;
}

export function lineBoardView(board, play, locked = false) {
  const { width, gravity } = board;
  const cells = grid(width, gravity ? 'line gravity' : 'line tic');
  if (gravity) {
    cells.append(...range(width).map((x) => button(String(x + 1), () => play(x, 0), {
      label: `Drop in column ${x + 1}`, disabled: Boolean(locked || board.result || board.at(x, 0)), className: 'drop',
    })));
  }
  for (const [index, piece] of board.cells.entries()) {
    const x = index % width, y = Math.floor(index / width);
    const label = `${coord(x, y)}${piece ? `, ${piece}` : ', empty'}`;
    const style = `cell ${piece === 'X' ? 'seat-1' : piece === 'O' ? 'seat-2' : ''}`;
    if (gravity) {
      const cell = element('span', piece, style);
      cell.setAttribute('aria-label', label);
      cells.append(cell);
    } else {
      cells.append(button(piece, () => play(x, y), {
        label, key: coord(x, y), className: style, disabled: Boolean(locked || board.result || piece),
      }));
    }
  }
  return cells;
}

export function lineGame(gravity, online) {
  const board = createLineBoard(gravity);
  return playable((draw) => ({ actor: board.result ? -1 : board.turn === 'X' ? 0 : 1, status: board.result || `${board.turn} to play.`, body: [lineBoardView(board, (x, y) => {
    if (board.play(x, y)) draw();
  })] }), online);
}

export function reversi(online) {
  const size = 8;
  const board = Array(size * size).fill(0);
  board[27] = board[36] = 2;
  board[28] = board[35] = 1;
  const name = ['', 'Dark', 'Light'];
  let turn = 1, message = '';
  const at = (x, y) => x >= 0 && y >= 0 && x < size && y < size ? board[y * size + x] : undefined;
  function flips(index, player) {
    if (board[index]) return [];
    const x = index % size, y = Math.floor(index / size);
    const captured = [];
    for (const [dx, dy] of neighbors) {
      const line = [];
      let cx = x + dx, cy = y + dy;
      while (at(cx, cy) === 3 - player) {
        line.push(cy * size + cx);
        cx += dx;
        cy += dy;
      }
      if (at(cx, cy) === player) captured.push(...line);
    }
    return captured;
  }
  function play(index, captured, draw) {
    board[index] = turn;
    for (const cell of captured) board[cell] = turn;
    turn = 3 - turn;
    message = '';
    if (!board.some((_, cell) => flips(cell, turn).length)) {
      if (board.some((_, cell) => flips(cell, 3 - turn).length)) {
        message = `${name[turn]} passes. `;
        turn = 3 - turn;
      } else {
        turn = 0;
      }
    }
    draw();
  }
  return playable((draw) => {
    const cells = grid(size, 'reversi');
    const counts = [1, 2].map((player) => board.filter((cell) => cell === player).length);
    board.forEach((piece, index) => {
      const captured = turn ? flips(index, turn) : [];
      const square = coord(index % size, Math.floor(index / size));
      cells.append(button(piece ? name[piece][0] : captured.length ? '.' : '', () => play(index, captured, draw), {
        label: `${square}, ${piece ? name[piece] : captured.length ? `flip ${captured.length}` : 'empty'}`,
        key: square, className: `cell ${piece ? `disc seat-${piece}` : ''} ${captured.length ? 'legal' : ''}`,
        disabled: !captured.length,
      }));
    });
    const winner = counts[0] === counts[1] ? 'Draw.' : `${name[counts[0] > counts[1] ? 1 : 2]} wins.`;
    return { actor: turn - 1, status: turn ? `${message}${name[turn]} to play.` : winner, body: [
      element('p', `Dark ${counts[0]} / Light ${counts[1]}`, 'game-score'), cells,
    ] };
  }, online);
}

export function checkers(online) {
  const size = 8, index = (x, y) => y * size + x;
  const onBoard = (x, y) => x >= 0 && y >= 0 && x < size && y < size;
  const board = range(64).map((cell) => {
    const x = cell % size, y = Math.floor(cell / size);
    return (x + y) % 2 === 0 ? 0 : y < 3 ? -1 : y > 4 ? 1 : 0;
  });
  let turn = 1, selected = null, jumping = false, quietTurns = 0;
  const player = (seat) => seat === 1 ? 'Red' : 'Blue';
  function moves(from, captureOnly) {
    const piece = board[from];
    if (piece * turn <= 0) return [];
    const x = from % size, y = Math.floor(from / size);
    const result = [];
    for (const dy of Math.abs(piece) === 2 ? [-1, 1] : [-turn]) {
      for (const dx of [-1, 1]) {
        const tx = x + dx, ty = y + dy;
        if (!onBoard(tx, ty)) continue;
        const over = index(tx, ty);
        if (board[over] * turn < 0 && onBoard(tx + dx, ty + dy) && !board[index(tx + dx, ty + dy)]) {
          result.push({ from, to: index(tx + dx, ty + dy), over });
        } else if (!captureOnly && !board[over]) {
          result.push({ from, to: over, over: null });
        }
      }
    }
    return result;
  }
  function apply({ from, to, over }, draw) {
    const piece = board[from];
    const crowns = Math.abs(piece) === 1 && Math.floor(to / size) === (turn === 1 ? 0 : 7);
    board[to] = crowns ? turn * 2 : piece;
    board[from] = 0;
    if (over !== null) board[over] = 0;
    quietTurns = over !== null || crowns ? 0 : quietTurns + 1;
    jumping = over !== null && !crowns && moves(to, true).length > 0;
    selected = jumping ? to : null;
    if (!jumping) turn = -turn;
    draw();
  }
  return playable((draw) => {
    const allMoves = jumping ? moves(selected, true) : board.flatMap((_, from) => moves(from, false));
    const capture = allMoves.some((move) => move.over !== null);
    const legal = capture ? allMoves.filter((move) => move.over !== null) : allMoves;
    const over = !legal.length || quietTurns >= 80;
    const cells = grid(size, 'draughts');
    for (const [cell, piece] of board.entries()) {
      const x = cell % size, y = Math.floor(cell / size);
      const target = legal.find((move) => move.from === selected && move.to === cell);
      const canSelect = !jumping && legal.some((move) => move.from === cell);
      const detail = piece ? `${player(Math.sign(piece))} ${Math.abs(piece) === 2 ? 'king' : 'piece'}` : 'empty';
      const square = coord(x, y);
      cells.append(button(piece ? Math.abs(piece) === 2 ? 'K' : 'O' : target ? '.' : '', () => {
        if (target) apply(target, draw);
        else { selected = cell; draw(); }
      }, {
        label: `${square}, ${detail}`, key: square, pressed: Boolean(piece && selected === cell),
        className: `cell ${((x + y) % 2) ? 'dark-square' : 'light-square'} ${piece ? `seat-${piece > 0 ? 1 : 2}` : ''} ${target ? 'legal' : ''}`,
        disabled: over || !(target || canSelect),
      }));
    }
    let status = `${player(turn)} to play.${capture ? ' A jump is required.' : ''}`;
    if (jumping) status = `${player(turn)} must finish the jump.`;
    if (over) status = !legal.length ? `${player(-turn)} wins.` : 'Draw after 80 moves without a capture or promotion.';
    return { actor: over ? -1 : turn === 1 ? 0 : 1, status, body: [cells] };
  }, online);
}

const hexDirections = [[1, 0], [-1, 0], [0, 1], [0, -1], [1, -1], [-1, 1]];
const hexSize = 6;
const hexNeighbors = (index) => hexDirections.flatMap(([dx, dy]) => {
  const x = index % hexSize + dx, y = Math.floor(index / hexSize) + dy;
  return x >= 0 && y >= 0 && x < hexSize && y < hexSize ? [y * hexSize + x] : [];
});

export function territory(online) {
  let players = 0, turn = 1, board = [];
  function start(count) {
    players = count;
    board = Array(hexSize ** 2).fill(0);
    [0, board.length - 1, hexSize - 1, board.length - hexSize].slice(0, count).forEach((cell, i) => { board[cell] = i + 1; });
  }
  if (online) start(online.players);
  function claim(picked, draw) {
    board[picked] = turn;
    turn = turn % players + 1;
    draw();
  }
  function score(player) {
    return board.reduce((points, owner, index) => {
      if (owner !== player) return points;
      return points + 1 + hexNeighbors(index).filter((other) => other < index && board[other] === player).length;
    }, 0);
  }
  return playable((draw) => {
    if (!players) return { status: 'Choose the number of players.', body: [startPrompt(draw, [2, 3, 4], start)] };
    const legal = (cell, seat) => !board[cell] && hexNeighbors(cell).some((neighbor) => board[neighbor] === seat);
    const counts = range(players).map((seat) => score(seat + 1));
    let status;
    if (board.every(Boolean)) {
      const winners = counts.flatMap((points, seat) => points === Math.max(...counts) ? [seat + 1] : []);
      status = winners.length === 1 ? `Player ${winners[0]} wins.` : `Tie between players ${winners.join(', ')}.`;
    } else {
      status = `Player ${turn} to claim an adjacent hex.`;
    }
    const field = grid(hexSize, 'hexes');
    board.forEach((owner, cell) => {
      const square = coord(cell % hexSize, Math.floor(cell / hexSize));
      const available = legal(cell, turn);
      const tile = button(owner ? String(owner) : available ? '+' : '', () => claim(cell, draw), {
        label: `${square}, ${owner ? `player ${owner}` : available ? 'claim' : 'empty'}`,
        key: square, className: `cell ${owner ? `seat-${owner}` : ''} ${available ? 'legal' : ''}`, disabled: !available,
      });
      tile.style.setProperty('--hex-row', Math.floor(cell / hexSize));
      field.append(tile);
    });
    const canPass = !board.every(Boolean) && !board.some((_, cell) => legal(cell, turn));
    const body = [element('p', counts.map((points, seat) => `P${seat + 1}: ${points}`).join(' / '), 'game-score'), field];
    if (canPass) body.push(actions(button('Pass', () => { turn = turn % players + 1; draw(); })));
    return { actor: board.every(Boolean) ? -1 : turn - 1, status: canPass ? `Player ${turn} has no adjacent hex to claim.` : status, body };
  }, online);
}

export const seaSize = 7;
export const shipLengths = [4, 3, 2];
export function deployShips() {
  const board = Array(seaSize ** 2).fill(0);
  for (const [id, length] of shipLengths.entries()) {
    const options = [];
    for (const start of range(board.length)) {
      for (const vertical of [false, true]) {
        const axis = vertical ? Math.floor(start / seaSize) : start % seaSize;
        if (axis + length > seaSize) continue;
        const line = range(length).map((offset) => start + offset * (vertical ? seaSize : 1));
        if (line.every((cell) => !board[cell])) options.push(line);
      }
    }
    const line = shuffle(options)[0];
    for (const cell of line) board[cell] = id + 1;
  }
  return board;
}

export function seaBattle() {
  const fleets = [deployShips(), deployShips()];
  const fired = [new Set(), new Set()];
  let turn = 0, phase = 'handoff-setup', winner = null, last = '';
  return playable((draw) => {
    if (phase.startsWith('handoff')) {
      return { status: `Pass the screen to player ${turn + 1}.`, body: [
        element('p', last || 'Keep each fleet secret.'),
        actions(button(`I am player ${turn + 1}`, () => {
          phase = phase === 'handoff-setup' ? 'setup' : 'fire';
          draw();
        })),
      ] };
    }
    if (phase === 'setup') {
      const fleet = grid(seaSize, 'fleet');
      fleets[turn].forEach((ship) => fleet.append(element('span', ship ? 'O' : '.', `cell ${ship ? 'seat-1' : ''}`)));
      return { status: `Player ${turn + 1}, prepare your fleet.`, body: [fleet, actions(
        button('Shuffle fleet', () => { fleets[turn] = deployShips(); draw(); }),
        button('Lock fleet', () => {
          phase = turn === 0 ? 'handoff-setup' : 'handoff-fire';
          turn = 1 - turn;
          draw();
        }),
      )] };
    }
    const opponent = fleets[1 - turn], seen = fired[turn];
    const field = grid(seaSize, 'fleet');
    opponent.forEach((ship, cell) => {
      const square = coord(cell % seaSize, Math.floor(cell / seaSize));
      const firedHere = seen.has(cell);
      field.append(button(firedHere ? ship ? 'X' : 'o' : square, () => {
        seen.add(cell);
        const sunk = ship && opponent.every((part, position) => part !== ship || seen.has(position));
        last = `Player ${turn + 1} fired at ${square}. ${sunk ? 'Ship sunk.' : ship ? 'Hit.' : 'Miss.'}`;
        if (opponent.every((part, position) => !part || seen.has(position))) winner = turn + 1;
        else { turn = 1 - turn; phase = 'handoff-fire'; }
        draw();
      }, {
        label: `${square}${firedHere ? ship ? ', hit' : ', miss' : ''}`, key: square,
        className: `cell ${firedHere && ship ? 'seat-1' : ''}`, disabled: firedHere || winner !== null,
      }));
    });
    return { status: winner ? `Player ${winner} sank the last ship and wins.` : `Player ${turn + 1}, choose a target.`,
      body: [element('p', last, 'game-score'), field] };
  });
}
