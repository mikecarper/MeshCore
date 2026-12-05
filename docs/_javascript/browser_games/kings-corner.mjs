import { actions, button, element, grid, playable, range, shuffle, startPrompt } from './ui.mjs?v=3';

const ranks = ['2', '3', '4', '5', '6', '7', '8', '9', '10', 'J', 'Q', 'K', 'A'];
const suits = ['\u2663', '\u2666', '\u2665', '\u2660'];
const suitNames = ['clubs', 'diamonds', 'hearts', 'spades'];
const pileNames = ['North pile', 'West pile', 'East pile', 'South pile',
  'Top left corner', 'Top right corner', 'Bottom left corner', 'Bottom right corner'];
const layout = [4, 0, 5, 1, -1, 2, 6, 3, 7];
const rank = (card) => (card % 13 + 1) % 13;
const red = (card) => card >= 13 && card < 39;
const suit = (card) => Math.floor(card / 13);
const cardText = (card) => ranks[card % 13] + suits[suit(card)];
const cardName = (card) => `${ranks[card % 13]} of ${suitNames[suit(card)]}`;

function fits(card, pile, index) {
  if (!pile.length) return index < 4 || rank(card) === 12;
  const top = pile.at(-1);
  return rank(top) === rank(card) + 1 && red(top) !== red(card);
}

export function kingsTable({ piles, hand, counts, stock, visibleHand, canPlay, ended, selection }, { choose, play, end }) {
  const board = grid(3, 'kings-board');
  const movingCard = selection?.kind === 'pile' ? piles[selection.source][0] : selection?.source;
  let destinations = 0;
  for (const i of layout) {
    if (i === -1) {
      const deck = element('div', undefined, 'kings-stock');
      deck.append(element('strong', 'Stock'), element('span', `${stock} left`));
      board.append(deck);
      continue;
    }
    const pile = piles[i];
    const top = pile.at(-1), bottom = pile[0];
    const selected = selection?.kind === 'pile' && selection.source === i;
    const destination = selection && !selected && fits(movingCard, pile, i);
    if (destination) destinations++;
    const detail = !pile.length ? (i >= 4 ? 'King only' : 'Empty')
      : top === bottom ? cardName(top) : `${cardName(bottom)} to ${cardName(top)}`;
    const cell = button('', () => destination ? play(i) : choose('pile', i), {
      label: `${pileNames[i]}: ${detail}`, key: `pile-${i}`, className: 'kings-pile',
      disabled: !canPlay || !(selection ? destination || selected : pile.length), pressed: selected,
    });
    cell.append(element('span', pileNames[i], 'kings-position'));
    if (pile.length) {
      const endpoints = element('span', undefined, 'kings-pile-cards');
      for (const card of top === bottom ? [top] : [bottom, top])
        endpoints.append(element('span', cardText(card), red(card) ? 'kings-red' : ''));
      cell.append(endpoints);
    } else cell.append(element('span', detail));
    if (i >= 4) cell.classList.add('kings-corner');
    if (destination && visibleHand) cell.classList.add('kings-destination');
    board.append(cell);
  }
  const table = element('div', undefined, 'kings-table');
  table.append(board, element('p', counts.join(' / '), 'game-score'));
  if (!ended) {
    // Both peers register the acting hand in the same order for turn replay.
    // Only its owner sees card names and faces.
    const handRow = element('div', undefined, 'kings-hand');
    handRow.hidden = !visibleHand;
    handRow.setAttribute('role', 'group');
    handRow.setAttribute('aria-label', 'Your cards');
    const sorted = [...hand].sort((a, b) => rank(a) - rank(b) || a - b);
    for (const card of sorted) {
      handRow.append(button(visibleHand ? cardText(card) : '', () => choose('card', card), {
        label: visibleHand ? cardName(card) : 'Hidden card',
        disabled: !canPlay, className: `kings-card${visibleHand && red(card) ? ' kings-red' : ''}`,
        pressed: visibleHand && selection?.kind === 'card' && selection.source === card,
      }));
    }
    if (visibleHand) {
      const text = selection ? (destinations ? 'Choose a highlighted destination pile.'
        : 'There is no legal destination for that move.') : 'Choose a card or a pile to move.';
      table.append(element('strong', 'Your cards'), handRow);
      if (canPlay) table.append(element('p', text, 'game-score'));
    } else table.append(handRow);
  }
  const commands = ended ? [] : [actions(button('End turn', end, { disabled: !canPlay }))];
  return [table, ...commands];
}

export function kingsCorner(online) {
  let stock, piles, hands, selection, winner;
  let turn = 0, passes = 0, played = false, handoff = false;
  const player = (seat) => seat === online?.seat ? 'You' : `Player ${seat + 1}`;

  function start(count) {
    stock = shuffle(range(52), online?.random);
    hands = Array.from({ length: count }, () => []);
    for (let i = 0; i < 7; i++) for (const hand of hands) hand.push(stock.pop());
    piles = Array.from({ length: 8 }, (_, i) => i < 4 ? [stock.pop()] : []);
    hands[turn].push(stock.pop());
    handoff = !online;
  }
  if (online) start(online.players);

  function endTurn(draw) {
    selection = null;
    passes = stock.length || played ? 0 : passes + 1;
    played = false;
    if (passes === hands.length) winner = -1;
    else {
      turn = (turn + 1) % hands.length;
      if (stock.length) hands[turn].push(stock.pop());
      handoff = !online;
    }
    draw();
  }

  function choose(kind, source, draw) {
    selection = selection?.kind === kind && selection.source === source ? null : { kind, source };
    draw();
  }

  function play(dest, draw) {
    const { kind, source } = selection;
    if (kind === 'pile') piles[dest].push(...piles[source].splice(0));
    else {
      const hand = hands[turn];
      hand.splice(hand.indexOf(source), 1);
      piles[dest].push(source);
      if (!hand.length) winner = turn;
    }
    selection = null;
    played = true;
    draw();
  }

  return playable((draw) => {
    if (!hands) return { status: 'Choose how many players will share the screen.',
      body: [startPrompt(draw, [2, 3, 4], start)] };
    if (handoff) return { status: `Pass the screen to ${player(turn)}.`, body: [
      actions(button('Show my cards', () => { handoff = false; draw(); })),
    ] };

    const ended = winner !== undefined;
    const visibleHand = !online || online.seat === turn;
    const status = ended ? (winner === -1 ? 'Draw. The stock ran out and everyone passed.'
      : winner === online?.seat ? 'You won.' : `${player(winner)} wins.`)
      : online && visibleHand ? 'Your turn.' : `${player(turn)} to play.`;
    const counts = hands.map((hand, seat) => `${player(seat)}: ${hand.length} cards`);
    const body = kingsTable({ piles, hand: hands[turn], counts, stock: stock.length, visibleHand,
      canPlay: !ended, ended, selection }, {
      choose: (kind, source) => choose(kind, source, draw),
      play: (dest) => play(dest, draw),
      end: () => endTurn(draw),
    });
    return { actor: ended ? -1 : turn, status, body };
  }, online);
}
