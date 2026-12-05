import { actions, button, element, playable, startPrompt } from './ui.mjs?v=3';
import { NoCard, holdemSnapshot } from './holdem-room.mjs?v=6';
import { cards, included, phases } from './holdem.mjs?v=8';

let modulePromise;
async function rulesModule() {
  modulePromise ??= (async () => {
    const response = await fetch(new URL('../../_assets/browser-games/holdem.wasm?v=1', import.meta.url));
    if (!response.ok) throw Error('Could not load the Holdem rules.');
    return WebAssembly.compile(await response.arrayBuffer());
  })().catch((error) => { modulePromise = undefined; throw error; });
  return modulePromise;
}

export async function holdemLocal(online) {
  const random = online?.random ?? Math.random;
  const rules = await WebAssembly.instantiate(await rulesModule(), {
    env: { random_index: (limit) => Math.floor(random() * limit) },
  });
  const engine = rules.exports;
  let count, handoff = false;
  const name = (seat) => seat === online?.seat ? 'You' : `Player ${seat + 1}`;
  function deal(players) {
    count = players;
    engine.start(count);
    handoff = !online && engine.turn() !== NoCard;
  }
  if (online) deal(online.players);
  function snapshot(seat, turn) {
    return holdemSnapshot(new Uint8Array(engine.memory.buffer, engine.snapshot(count, seat), 16 + 5 * count), count, turn);
  }

  function act(turn, action, amount, draw) {
    if (!engine.move(turn, action, amount)) return;
    const next = engine.turn();
    handoff = !online && next !== NoCard && next !== turn;
    draw();
  }

  return playable((draw) => {
    if (!count) return { status: 'Choose how many players will share the screen.',
      body: [startPrompt(draw, [2, 3, 4], deal)] };
    const turn = engine.turn();
    if (handoff) return { status: `Pass the screen to ${name(turn)}.`, body: [
      actions(button('Show my cards', () => { handoff = false; draw(); })),
    ] };

    const viewer = online?.seat ?? (turn === NoCard ? 0 : turn);
    const { phase, dealer, dealt, folded, showdown, pot, price, players, hand, cards: community } = snapshot(viewer, turn);
    const first = players.findIndex((player) => player.chips);
    const funded = players.filter((player) => player.chips).length;
    const complete = turn === NoCard;
    const status = complete ? (funded === 1 ? (first === online?.seat ? 'You won the table.' : `${name(first)} wins the table.`)
      : phases[phase]) : `${phases[phase]} / ${turn === online?.seat ? 'Your turn' : name(turn) + ' to play'} / Pot ${pot}`;
    const board = element('div', undefined, 'poker-board');
    board.append(element('strong', 'Community cards'), cards(community, 'Community cards'));
    if (!complete) board.append(element('strong', 'Your cards'), cards(hand, 'Your cards'));
    const roster = element('ul', undefined, 'poker-seats');
    for (const [i, player] of players.entries()) {
      const row = element('li', undefined, i === turn ? 'poker-turn' : '');
      const info = element('div');
      const details = [`${player.chips} chips`];
      if (i === dealer) details.push('dealer');
      if (included(folded, i)) details.push('folded');
      else if (!included(dealt, i)) details.push('out');
      else if (!player.chips && !complete) details.push('all-in');
      if (player.bet) details.push(`${player.bet} bet`);
      if (player.award) details.push(`${player.award} awarded`);
      info.append(element('strong', name(i)), element('div', details.join(' / '), 'game-score'));
      row.append(info);
      if (included(showdown, i)) row.append(cards(player.cards, `${name(i)} at showdown`));
      roster.append(row);
    }
    const commands = actions();
    if (!complete) {
      const acting = players[turn];
      const call = Math.min(acting.chips, Math.max(0, price - acting.bet));
      const minRaise = snapshot(turn, turn).minRaise;
      commands.append(button('Fold', () => act(turn, 0, 0, draw)),
        button(call ? `Call ${call}` : 'Check', () => act(turn, 1, 0, draw)));
      if (minRaise) {
        const amount = element('input');
        amount.type = 'number';
        amount.inputMode = 'numeric';
        amount.min = amount.value = minRaise;
        const maximum = amount.max = acting.bet + acting.chips;
        amount.step = 1;
        amount.setAttribute('aria-label', 'Bet or raise amount');
        amount.disabled = Boolean(online && viewer !== turn);
        const verb = price ? 'Raise to' : 'Bet';
        commands.append(amount, button(verb, (value) => {
          if (value !== undefined || amount.reportValidity())
            act(turn, 2, value ?? amount.valueAsNumber, draw);
        }, {
          parameters: () => [amount.valueAsNumber, 0],
          validParameters: ([value, reserved]) => value >= minRaise && value <= maximum && reserved === 0,
        }));
      }
    } else if (funded > 1) {
      commands.append(button('Deal next hand', () => { deal(count); draw(); }));
    }
    return { status, actor: complete ? (funded > 1 ? 0 : -1) : turn, flush: true,
      body: [board, roster, commands] };
  }, online);
}
