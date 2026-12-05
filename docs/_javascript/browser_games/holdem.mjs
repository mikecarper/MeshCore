import { actions, button, element } from './ui.mjs?v=3';
import { HoldemGame, NoCard, Op, tableState } from './holdem-room.mjs?v=6';
import { roomGame, field } from './room-game.mjs?v=2';

export const phases = ['Waiting for players', 'Preflop', 'Flop', 'Turn', 'River', 'Hand complete'];
const ranks = ['2', '3', '4', '5', '6', '7', '8', '9', '10', 'J', 'Q', 'K', 'A'];
const suits = ['\u2663', '\u2666', '\u2665', '\u2660'];
const suitNames = ['clubs', 'diamonds', 'hearts', 'spades'];
export const included = (mask, seat) => Boolean(mask & (1 << seat));

export function cards(values, label) {
  const row = element('div', undefined, 'poker-cards');
  row.setAttribute('role', 'group');
  row.setAttribute('aria-label', label);
  for (const value of values) {
    const suit = Math.floor(value / 13);
    const rank = ranks[value % 13];
    const hidden = value === NoCard;
    const tile = element('span', hidden ? '\u2013' : rank + suits[suit],
      'poker-card' + (hidden ? ' poker-card-hidden' : suit === 1 || suit === 2 ? ' poker-card-red' : ''));
    tile.setAttribute('role', 'img');
    tile.setAttribute('aria-label', hidden ? 'Hidden card' : `${rank} of ${suitNames[suit]}`);
    row.append(tile);
  }
  return row;
}

function renderTable(table, { playerName, move, change, busy, uncertain }) {
  const { phase, dealer, dealt, folded, showdown, pot, price, minRaise, seat, hand, turn, players } = table;
  const mine = players[seat];
  const waiting = turn !== NoCard;
  const current = waiting && phase !== 5 ? (turn === seat ? 'Your turn' : `Waiting for ${playerName(turn)}`) : phases[phase];
  const round = element('p', phase > 0 && phase < 5 ? `${phases[phase]} \u00b7 ${current} \u00b7 Pot ${pot}` : current);
  const board = element('div', undefined, 'poker-board');
  board.append(element('strong', 'Community cards'), cards(table.cards, 'Community cards'),
    element('strong', 'Your cards'), cards(hand, 'Your cards'));
  const roster = element('ul', undefined, 'poker-seats');
  players.forEach((player, i) => {
    const row = element('li');
    if (i === turn) row.classList.add('poker-turn');
    const details = [`${player.chips} chips`];
    if (i === dealer) details.push('dealer');
    if (included(folded, i)) details.push('folded');
    else if (phase > 0 && !included(dealt, i)) details.push('out');
    else if (phase > 0 && phase < 5 && !player.chips) details.push('all-in');
    if (player.bet) details.push(`${player.bet} in this round`);
    if (player.award) details.push(`received ${player.award}`);
    const info = element('div');
    info.append(element('strong', playerName(i)), element('div', details.join(' \u00b7 '), 'game-score'));
    row.append(info);
    if (i !== seat && included(showdown, i)) row.append(cards(player.cards, `${playerName(i)}\u2019s cards`));
    roster.append(row);
  });
  const commands = actions();
  if (turn === seat && !uncertain) {
    const call = Math.min(mine.chips, Math.max(0, price - mine.bet));
    commands.append(button('Fold', () => move([0]), { disabled: busy }),
      button(call ? `Call ${call}${call === mine.chips ? ' (all-in)' : ''}` : 'Check',
        () => move([1]), { disabled: busy }));
    if (minRaise) {
      const amount = element('input');
      amount.type = 'number';
      amount.inputMode = 'numeric';
      amount.min = amount.value = minRaise;
      amount.max = mine.chips + mine.bet;
      amount.step = 1;
      amount.disabled = busy;
      const verb = price ? 'Raise to' : 'Bet';
      commands.append(field(`${verb} (chips)`, amount), button(verb, () => {
        if (!amount.value || !amount.reportValidity()) return;
        move([2, amount.valueAsNumber]);
      }, { disabled: busy }));
    }
  }
  const funded = players.filter((player) => player.chips > 0);
  if (seat === 0 && (phase === 0 || phase === 5) && funded.length >= 2) {
    commands.append(button(phase === 0 ? 'Deal first hand' : 'Deal next hand',
      () => change(Op.Start, [], 'Dealing\u2026'), { disabled: busy || uncertain }));
  }
  if (phase === 5 && funded.length === 1)
    round.textContent = `${playerName(players.indexOf(funded[0]))} won the table.`;
  return [round, board, roster, commands];
}

export function holdem() {
  return roomGame({
    gameId: HoldemGame, name: 'Texas Hold\u2019em', slug: 'holdem', parseState: tableState, renderTable,
    waiting: (table) => table.phase === 5
      ? table.seat !== 0 && table.players.filter((player) => player.chips).length > 1
      : table.phase === 0 || table.turn !== table.seat,
  });
}
