import { actions, button, element } from './ui.mjs?v=3';
import { NoCard, Op, checkLength, hex } from './holdem-room.mjs?v=6';
import { roomGame } from './room-game.mjs?v=1';
import { kingsTable } from './kings-corner.mjs?v=1';

const gameId = 21;
const drawResult = 254;

function parseState({ bytes, match, revision }) {
  const [id, started, count, turn, stock] = bytes.subarray(11, 16);
  const at = 19 + 6 * count;
  const size = 25 + count;
  if (id !== gameId || started > 1 || !(count >= 1 && count <= 4) || bytes[18] !== size)
    throw Error('Invalid Kings Corner table state.');
  checkLength(bytes, at + size);
  const result = bytes[at + 16];
  const seat = bytes[at + 17 + count];
  if (seat >= count || stock > 52 || (result >= count && result !== NoCard && result !== drawResult) ||
      (started && result === NoCard ? turn >= count : turn !== NoCard))
    throw Error('Invalid Kings Corner turn or result.');
  const piles = Array.from({ length: 8 }, (_, i) => {
    const top = bytes[at + 2 * i], bottom = bytes[at + 2 * i + 1];
    if (top === NoCard && bottom === NoCard) return [];
    if (top >= 52 || bottom >= 52) throw Error('Invalid Kings Corner pile.');
    return top === bottom ? [top] : [bottom, top];
  });
  const players = Array.from({ length: count }, (_, i) => ({
    key: hex(bytes.subarray(19 + 6 * i, 25 + 6 * i)),
    cards: bytes[at + 17 + i],
  }));
  const bitmap = bytes.subarray(at + 18 + count, at + size);
  const hand = [];
  for (let card = 0; card < 52; card++)
    if (bitmap[card >> 3] & (1 << (card & 7))) hand.push(card);
  if (hand.length !== players[seat].cards || players.some((player) => player.cards > 52))
    throw Error('Invalid Kings Corner hand.');
  return { match, revision, started, stock, turn, result, seat, piles, players, hand };
}

export function kingsCornerRoom() {
  let selection, previous;
  function renderTable(table, { playerName, move, change, busy, uncertain, draw }) {
    if (previous?.match !== table.match || previous?.revision !== table.revision) selection = null;
    previous = table;
    const { started, turn, seat, result, players, piles, stock, hand } = table;
    const counts = players.map((player, i) => `${playerName(i)}: ${player.cards} cards`);
    if (!started) {
      const deal = button('Deal cards', () => change(Op.Start, [], 'Dealing...'),
        { disabled: busy || uncertain || players.length < 2 });
      return [element('p', 'Waiting for players.'), element('p', counts.join(' / ')),
        ...(seat === 0 ? [actions(deal)] : [])];
    }
    const ended = result !== NoCard;
    const myTurn = turn === seat;
    const status = result === drawResult ? 'Draw. The stock ran out and everyone passed.'
      : ended ? (result === seat ? 'You won.' : `${playerName(result)} won.`)
      : myTurn ? 'Your turn.' : `Waiting for ${playerName(turn)}.`;
    const content = kingsTable({ piles, hand, counts, stock, visibleHand: true,
      canPlay: myTurn && !busy && !uncertain, ended, selection }, {
      choose(kind, source) {
        selection = selection?.kind === kind && selection.source === source ? null : { kind, source };
        draw();
      },
      play: (dest) => move([selection.kind === 'card' ? 0 : 1, selection.source, dest]),
      end: () => move([2]),
    });
    return [element('p', status), ...content];
  }
  return roomGame({
    gameId, name: 'Kings Corner', slug: 'kings-corner', parseState, renderTable,
    waiting: (table) => !table.started || (table.result === NoCard && table.turn !== table.seat),
  });
}
