import { actions, button, choose, element, grid, playable, range, startPrompt } from './ui.mjs?v=3';

const pieceNames = { p: 'pawn', r: 'rook', n: 'knight', b: 'bishop', q: 'queen', k: 'king' };

export function chess(Chess, online) {
  const match = new Chess();
  let from = null, promotion = null;
  const side = (color) => color === 'w' ? 'White' : 'Black';
  function move(choice, draw) {
    match.move({ from: choice.from, to: choice.to, promotion: choice.promotion });
    from = promotion = null;
    draw();
  }
  return playable((draw) => {
    const board = grid(8, 'chess');
    const gameOver = match.isGameOver();
    const legal = gameOver ? [] : match.moves({ verbose: true });
    match.board().forEach((row, y) => row.forEach((piece, x) => {
      const square = `${'abcdefgh'[x]}${8 - y}`;
      const canPick = legal.some((option) => option.from === square);
      const candidates = legal.filter((option) => option.from === from && option.to === square);
      const label = `${square}, ${piece ? `${side(piece.color)} ${pieceNames[piece.type]}` : 'empty'}`;
      const marker = piece ? (piece.color === 'w' ? piece.type.toUpperCase() : piece.type) : candidates.length ? '.' : '';
      board.append(button(marker, () => {
        if (candidates.length === 1) move(candidates[0], draw);
        else if (candidates.length > 1) { promotion = candidates; draw(); }
        else { from = from === square ? null : square; draw(); }
      }, {
        label, key: square, disabled: Boolean(promotion) || !(canPick || candidates.length), pressed: square === from,
        className: `cell ${(x + y) % 2 ? 'dark-square' : 'light-square'} ${piece ? `chess-${piece.color}` : ''} ${candidates.length ? 'legal' : ''}`,
      }));
    }));
    const last = match.history().at(-1);
    const history = element('p', `Files A-H, ranks 8-1.${last ? ` Last move: ${last}.` : ''}`, 'game-score');
    let status = `${side(match.turn())} to play.${match.isCheck() ? ' Check.' : ''}`;
    if (match.isCheckmate()) status = `${side(match.turn() === 'w' ? 'b' : 'w')} wins by checkmate.`;
    else if (match.isDraw()) status = match.isStalemate() ? 'Draw by stalemate.' : 'Draw.';
    const body = [history, board];
    if (promotion) {
      status = `${side(match.turn())}, choose a promotion piece.`;
      body.unshift(actions(...promotion.map((choice) => button(pieceNames[choice.promotion], () => move(choice, draw))),
        button('Cancel promotion', () => { promotion = null; draw(); })));
    }
    return { actor: gameOver ? -1 : match.turn() === 'w' ? 0 : 1, status, body };
  }, online);
}

const landscape = { width: 480, height: 245 };
const tankColors = ['#87ecd1', '#ffab80', '#afc2ff', '#f3d27e'];

function makeTerrain(random) {
  const phase = random() * Math.PI * 2;
  return range(landscape.width).map((x) => 183 + 30 * Math.sin(x * 0.016 + phase) + 12 * Math.sin(x * 0.038 + phase * 2));
}

function trajectory(terrain, tank, angle, power, wind) {
  const radians = angle * Math.PI / 180;
  let x = tank.x + Math.cos(radians) * 10;
  let y = terrain[tank.x] - 12 - Math.sin(radians) * 10;
  let vx = Math.cos(radians) * power * 0.105;
  let vy = -Math.sin(radians) * power * 0.105;
  const path = [[x, y]];
  for (let frame = 0; frame < 240; frame++) {
    x += vx;
    y += vy;
    vx += wind * 0.013;
    vy += 0.26;
    path.push([x, y]);
    if (x < 0 || x >= landscape.width) return { path, impact: null };
    if (y >= terrain[Math.floor(x)] || y >= landscape.height) return { path, impact: [x, y] };
  }
  return { path, impact: null };
}

export function artillery(online) {
  const random = online?.random ?? Math.random;
  let count = 0, solo = false, terrain = [], tanks = [], turn = 0, wind = 0;
  let lastShot = null, result = '', note = '';
  function start(seats, cpu = false) {
    count = seats;
    solo = cpu;
    terrain = makeTerrain(random);
    tanks = range(seats).map((index) => ({ x: Math.round(47 + index * (386 / (seats - 1))), health: 100 }));
    for (const tank of tanks) {
      for (let x = tank.x - 9; x <= tank.x + 9; x++) terrain[x] = terrain[tank.x];
    }
    wind = choose([-3, -2, -1, 0, 1, 2, 3], random);
  }
  if (online) start(online.players);
  const name = (id) => solo && id === 1 ? 'CPU' : `Player ${id + 1}`;
  function fire(angle, power) {
    lastShot = trajectory(terrain, tanks[turn], angle, power, wind);
    const hit = lastShot.impact;
    note = `${name(turn)} missed.`;
    if (hit) {
      const [x, y] = hit;
      const damaged = [];
      for (const [index, tank] of tanks.entries()) {
        const distance = Math.hypot(x - tank.x, y - terrain[tank.x]);
        if (distance >= 37 || !tank.health) continue;
        const damage = Math.round(62 * (1 - distance / 37));
        if (!damage) continue;
        tank.health = Math.max(0, tank.health - damage);
        damaged.push(`${name(index)} lost ${damage} HP`);
      }
      for (let i = Math.max(0, Math.ceil(x - 24)); i < Math.min(terrain.length, x + 24); i++) {
        terrain[i] = Math.min(landscape.height - 7, terrain[i] + 14 * Math.sqrt(1 - ((i - x) / 24) ** 2));
      }
      if (damaged.length) note = damaged.join('. ') + '.';
    }
    const standing = tanks.flatMap((tank, index) => tank.health ? [index] : []);
    if (standing.length <= 1) result = standing.length ? `${name(standing[0])} wins.` : 'Draw.';
    else {
      do { turn = (turn + 1) % count; } while (!tanks[turn].health);
      wind = choose([-3, -2, -1, 0, 1, 2, 3], random);
    }
  }
  function cpuMove() {
    let best = Infinity, choice = [135, 80];
    for (let angle = 108; angle <= 170; angle += 4) {
      for (let power = 48; power <= 100; power += 3) {
        const hit = trajectory(terrain, tanks[1], angle, power, wind).impact;
        const error = hit ? Math.abs(hit[0] - tanks[0].x) + Math.random() * 18 : Infinity;
        if (error < best) { best = error; choice = [angle, power]; }
      }
    }
    fire(...choice);
  }
  function renderField(canvas, path) {
    const ctx = canvas.getContext('2d');
    const { width, height } = landscape;
    const sky = ctx.createLinearGradient(0, 0, 0, height);
    sky.addColorStop(0, '#10213c');
    sky.addColorStop(1, '#35567b');
    ctx.fillStyle = sky;
    ctx.fillRect(0, 0, width, height);
    ctx.beginPath();
    ctx.moveTo(0, height);
    terrain.forEach((y, x) => ctx.lineTo(x, y));
    ctx.lineTo(width, height);
    ctx.closePath();
    ctx.fillStyle = '#587752';
    ctx.fill();
    if (path?.length) {
      ctx.beginPath();
      path.forEach(([x, y], index) => index ? ctx.lineTo(x, y) : ctx.moveTo(x, y));
      ctx.strokeStyle = '#f9e6a1';
      ctx.lineWidth = 2;
      ctx.stroke();
    }
    tanks.forEach((tank, index) => {
      if (!tank.health) return;
      ctx.fillStyle = tankColors[index];
      const y = terrain[tank.x];
      ctx.fillRect(tank.x - 8, y - 7, 16, 7);
      ctx.fillRect(tank.x - 4, y - 11, 8, 4);
      ctx.font = '12px sans-serif';
      ctx.textAlign = 'center';
      ctx.fillText(String(index + 1), tank.x, y - 16);
    });
  }
  function slider(label, min, max, value) {
    const caption = element('label', undefined, 'game-slider');
    const input = element('input');
    input.type = 'range'; input.min = min; input.max = max; input.value = value;
    input.dataset.gameKey = label;
    const text = element('span', `${label} ${value}`);
    input.addEventListener('input', () => { text.textContent = `${label} ${input.value}`; });
    caption.append(text, input);
    return { caption, input };
  }
  return playable((draw) => {
    if (!count) return { status: 'Choose how to play.', body: [
      actions(button('Solo vs CPU', () => { start(2, true); draw(); })), startPrompt(draw, [2, 3, 4], start),
    ] };
    const field = element('canvas', undefined, 'artillery-field');
    field.width = landscape.width;
    field.height = landscape.height;
    field.setAttribute('aria-label', 'Artillery terrain, tanks, and last shot');
    renderField(field, lastShot?.path);
    const health = element('p', tanks.map((tank, seat) => `${name(seat)} ${tank.health} HP`).join(' / '), 'game-score');
    const body = [field, health, element('p', note, 'game-score')];
    if (lastShot) body.push(actions(button('Replay shot', () => {
      const path = lastShot.path;
      let frame = 0;
      const step = () => {
        if (!field.isConnected) return;
        frame += 3;
        renderField(field, path.slice(0, frame));
        if (frame < path.length) requestAnimationFrame(step);
      };
      requestAnimationFrame(step);
    }, { local: true })));
    if (!result && solo && turn === 1) body.push(actions(button('Play CPU turn', () => { cpuMove(); draw(); })));
    else if (!result) {
      const angle = slider('Angle', 5, 175, tanks[turn].x < 240 ? 45 : 135);
      const power = slider('Power', 15, 100, 65);
      body.push(angle.caption, power.caption, actions(button('Fire', (aim, strength) => {
        fire(aim ?? +angle.input.value, strength ?? +power.input.value);
        draw();
      }, { parameters: () => [+angle.input.value, +power.input.value],
        validParameters: ([aim, strength]) => aim >= 5 && aim <= 175 && strength >= 15 && strength <= 100 })));
      if (online && online.seat !== turn) angle.input.disabled = power.input.disabled = true;
    }
    return { actor: result ? -1 : turn, status: result || `${name(turn)} to fire. Wind ${wind < 0 ? 'left' : wind > 0 ? 'right' : 'calm'}${wind ? ` ${Math.abs(wind)}` : ''}.`, body };
  }, online);
}

const routes = [
  ['River bend', 'Spend 1 supply. Advance 1.'],
  ['High ridge', 'Spend 2 supplies. Advance 2.'],
  ['Supply cache', 'Gain 2 supplies. Stay in place.'],
  ['Marked trail', 'Spend nothing. Advance 1 if another player also takes this trail.'],
];

export function expedition(online) {
  const goal = 10, finalRound = 7;
  let count = 0, round = 1, supplies = 0, distance = 0, turn = 0, picks = [], summary = '', result = '';
  function start(players) { count = players; supplies = 2 * players; }
  if (online) start(online.players);
  function pick(choice, draw) {
    picks.push(choice);
    turn++;
    if (turn === count) {
      const trails = picks.filter((item) => item === 3).length;
      const cost = picks.reduce((sum, item) => sum + [1, 2, -2, 0][item], 0);
      const progress = picks.reduce((sum, item) => sum + [1, 2, 0, trails > 1 ? 1 : 0][item], 0);
      if (cost > supplies) {
        supplies = 0;
        summary = 'The team ran short of supplies and stayed put.';
      } else {
        supplies = Math.min(count * 4, supplies - cost);
        distance = Math.min(goal, distance + progress);
        summary = `The team advanced ${progress} and has ${supplies} supplies left.`;
      }
      if (distance >= goal) result = 'The team reached the shelter.';
      else if (round === finalRound) result = 'The team ran out of time before reaching the shelter.';
      else round++;
      turn = 0;
      picks = [];
    }
    draw();
  }
  return playable((draw) => {
    if (!count) return { status: 'Choose a team size.', body: [startPrompt(draw, [2, 3, 4], start)] };
    const meter = element('progress');
    meter.max = goal; meter.value = distance;
    meter.setAttribute('aria-label', 'Distance to shelter');
    const body = [element('p', `Round ${round} of ${finalRound} / Distance ${distance} of ${goal} / Supplies ${supplies}`, 'game-score'), meter];
    if (summary) body.push(element('p', summary));
    if (!result) {
      const choices = element('div', undefined, 'game-choices');
      routes.forEach(([name, hint], index) => {
        const option = button('', () => pick(index, draw), { label: `${name}. ${hint}` });
        option.append(element('strong', name), element('span', hint));
        choices.append(option);
      });
      body.push(choices);
    }
    return { actor: result ? -1 : turn, status: result || `Player ${turn + 1}, choose your route.`, body };
  }, online);
}
