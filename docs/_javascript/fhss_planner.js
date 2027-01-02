// Mirror HopPlan and FrequencyHopping in src/FrequencyHopping.h.
// test_fhss_planner.js compares this implementation to the firmware.
(function () {
  'use strict';

  const defaultPlan = '64,1,902,928,125,7,5';
  const usaPlan = '51,122525,0,16,0,902.275,927.775,125/62.5,7,5';
  const maxSkips = 8;
  const slotMs = 400;
  // MeshCore App API config.suggested_radio_settings.entries, checked 2026-12-31.
  // Keep the planner offline. Combine entries only when center AND width match.
  const northAmerica = [
    reservation('910.525', '62.5', 'USA / Canada'),
    reservation('927.875', '62.5', 'Southern California'),
    reservation('910.525', '125', 'Costa Rica')
  ];
  const meshCore = [...northAmerica, reservation(911.15, 250, 'MediaMesh'),
    reservation(911.15, 125, 'MediaMesh Range')];
  // US public channel defaults from src/helpers/MeshtextChat.cpp.
  const meshtastic = [
    ['LongFast', 250], ['LongMod', 125], ['LongSlow', 125], ['LongTurbo', 500],
    ['MediumFast', 250], ['MediumSlow', 250], ['MediumTurbo', 500],
    ['ShortFast', 250], ['ShortSlow', 250], ['ShortTurbo', 500]
  ].map(([name, width]) => {
    let hash = 5381;
    for (const c of name) hash = (hash * 33 + c.charCodeAt(0)) >>> 0;
    const index = hash % (26000 / width);
    return reservation(902 + (index + 0.5) * width / 1000, width, name);
  });
  // Individual 12.5 kHz channel choices in the ARRL repeater segments.
  // Keep the 75-125 kHz gap between the two segments on each side.
  const repeaters = [902, 927].map((start, side) => {
    const channels = [];
    for (let i = 1; i < 80; i++) {
      if (i > 6 && i < 10) continue;
      channels.push(reservation((start * 80 + i) / 80, 12.5, side ? '33 cm output' : '33 cm input'));
    }
    return channels;
  });
  const presetsUS = [...meshCore, ...meshtastic, ...repeaters.flat()];

  function powerMeters(center, spacing, halfWidth, omitWide = false) {
    const base = reservation(center, halfWidth, 'Power meter');
    check(base.hz >= 902e6 && base.hz <= 928e6, 'Use a power meter center in 902-928 MHz.');
    const step = scaled(spacing);
    check(step > 0, 'Power meter spacing must be positive.');
    const first = Math.ceil((902e6 - base.hz) / step), last = Math.floor((928e6 - base.hz) / step);
    check(last - first < 2048, 'Increase spacing to generate at most 2048 power meter centers.');
    const result = [];
    for (let i = first; i <= last; i++) {
      const hz = base.hz + i * step;
      if (!omitWide || hz !== 910100000) result.push({...base, hz, bwHz: 2 * base.bwHz});
    }
    return result;
  }

  function noiseExample(wide = false, dataKHz = 125, hops = dataKHz === 250 ? 25 : 50) {
    check([62.5, 125, 250].includes(dataKHz), 'Unsupported noise example width.');
    check(hops === 50 || (hops === 25 && dataKHz === 250), 'Choose a supported hop count.');
    const bands = [meshCore[3], ...powerMeters(911, 300, 12.5, wide), ...repeaters.flat()];
    // A 250 kHz hop must be centered in the 275 kHz opening. Pin USA
    // sync independently, 25 kHz below that grid position.
    const large = dataKHz === 250;
    const edges = wide ? (hops === 25 ? '905.6,914' : '905.6,921.5') :
      (large ? (hops === 25 ? '905.6,913.7' : '905.6,921.2') : '905.575,921.175');
    const sync = wide ? '14+' : large ? '16@910.525' : '16';
    const width = dataKHz + (wide ? '/500' : dataKHz === 62.5 ? '' : '/62.5');
    const command = [hops + 1 + ':18', 122525, 0, sync, 0, edges, width, large ? '8/7' : 7, 5].join(',');
    return {command: 'set fhss ' + command, bands, guardKHz: large ? 12.5 : 25};
  }
  const bandwidths = [7.8, 10.4, 15.6, 20.8, 31.25, 41.7, 62.5, 125, 250, 500,
    41.67, 83.34, 101.56, 203.125, 406.25, 812.5, 1000, 1625];

  function check(ok, message) {
    if (!ok) throw new Error(message);
  }

  function integer(text, min, max, name) {
    check(/^\d+$/.test(text) && +text >= min && +text <= max,
      name + ' must be a whole number from ' + min + ' to ' + max + '.');
    return +text;
  }

  function scaled(text) {
    check(/^\d+(\.\d{1,3})?$/.test(text), 'Use up to three decimal places for frequencies and bandwidth.');
    return Math.round(+text * 1000);
  }

  // A final 8 can be either CR or preamble. A supported bandwidth never
  // looks like an integer spreading factor from 5 to 12.
  const hasPreamble = fields => fields.length > 5 && fields.at(-3).split('/').every(
    v => /^\d+$/.test(v) && +v >= 5 && +v <= 12);
  const sfField = (sf, syncSf) => +sf === +syncSf ? String(sf) : sf + '/' + syncSf;

  function withSpreadingFactor(input, sf, syncSf) {
    const plan = parsePlan(input);
    const fields = plan.command.split(',');
    fields[fields.length - (hasPreamble(fields) ? 3 : 2)] = sfField(sf, syncSf ?? plan.syncSf);
    return parsePlan(fields.join(',')).command;
  }

  function parsePlan(input) {
    let csv = input.trim().replace(/^>\s*/, '').replace(/^set fhss /, '');
    csv = csv.replace(/\s+(off|leader|auto|follow)(\s.*)?$/, '');
    if (csv === 'default') csv = defaultPlan;
    if (csv === 'usa') csv = usaPlan;
    const fields = csv.split(',');
    check(fields.length >= 6 && fields.length <= 11, 'Enter a plan ending in lowMHz,highMHz,bwKHz,sf,cr[,preamble].');
    const head = fields.shift().split('@');
    check(head.length <= 2, 'Use count[:skip...][@network] for the first field.');
    const network = head.length === 2 ? integer(head[1], 0, 0xffffffff, 'Network ID') : 0;
    const grid = head[0].split(':');
    const count = integer(grid.shift(), 2, 128, 'Channel count');
    const skips = grid.map(v => integer(v, 1, 127, 'Skipped grid position'));
    check(skips.length <= maxSkips && skips.every((n,i) => !i || n > skips[i - 1]),
      'Enter up to eight skipped positions in increasing order.');
    const skip = skips[0] || 0;
    let preamble;
    if (hasPreamble(fields)) {
      const last = fields.pop();
      if (!['auto', '0', 'default'].includes(last)) preamble = integer(last, 8, 65528, 'Preamble');
    }
    const [low, high, bw, spreading, coding] = fields.splice(-5);
    const widths = bw.split('/').map(scaled);
    check(widths.length <= 2, 'Use one bandwidth or data/sync in kHz.');
    const [bwHz, syncBwHz = bwHz] = widths;
    const lowKHz = scaled(low), highKHz = scaled(high);
    check(lowKHz >= 137000 && highKHz <= 2500000 && lowKHz < highKHz, 'Use increasing band edges within 137-2500 MHz.');
    check(widths.every(w => bandwidths.some(k => Math.abs(Math.fround(Math.fround(w / 1000) - Math.fround(k))) < Math.fround(0.01))),
      'Unsupported LoRa bandwidth. Check the bandwidth and the order of the last fields.');
    const factors = spreading.split('/');
    check(factors.length <= 2, 'Use one SF or data/sync SF.');
    const sf = integer(factors[0], 5, 12, 'Data SF');
    const syncSf = factors.length === 1 ? sf : integer(factors[1], 5, 12, 'Sync SF');
    // Match HopPlan::automaticDataPreamble. Keep sync fixed for stock traffic.
    preamble ??= Math.max(32, 8 * Math.ceil(1024 * bwHz / (1000000 * 2 ** sf)));
    const cr = integer(coding, 4, 8, 'CR');
    check(fields.length <= 4, 'Use at most two seeds, a sync channel and an overlap flag before the band edges.');
    const option = (i, fallback, max, name) => !fields[i] || fields[i] === 'default'
      ? fallback : integer(fields[i], 0, max, name);
    const seed = option(0, 1, 0xffffffff, 'Order seed');
    const spacing = option(1, 0, 0xffffffff, 'Spacing seed');
    const paired = /^\d+\+$/.test(fields[2]);
    if (paired) fields[2] = fields[2].slice(0, -1);
    let syncKHz = 0;
    if (fields[2] && fields[2].includes('@')) {
      const fixed = fields[2].split('@');
      check(fixed.length === 2 && !paired && /^\d+$/.test(fixed[0]), 'Use syncChannel@MHz to pin the sync center.');
      syncKHz = scaled(fixed[1]);
      check(syncKHz >= lowKHz && syncKHz <= highKHz, 'The pinned sync center is outside the band.');
      fields[2] = fixed[0];
    }
    const sync = option(2, 0, count - 1, 'Sync channel');
    const overlap = option(3, 0, 1, 'Overlap');
    const bins = count + Number(paired) + skips.length;
    const syncBin = binFor(sync, skips);
    check(bins <= 128 && skips.every(n => n < bins - 1) && !(paired && skips.includes(syncBin + 1)),
      'Use up to 128 grid positions. Skip an interior position outside the sync pair.');
    const span = (highKHz - lowKHz) * 1000;
    const margin = Math.ceil(bwHz / 2);
    const dense = bins * bwHz > span;
    check(!dense || (!skip && !paired), 'Widen the band to fit the extra grid positions.');
    check(!dense || overlap, 'These channels overlap. Widen the band, reduce the count or explicitly enable overlap.');
    check(!dense || span - 2 * margin >= count - 1, 'The band has too little room for distinct channel centers.');
    const width = Math.floor(dense ? (span - 2 * margin) / (count - 1) : span / bins);
    const limit = Math.max(0, Math.floor((width - 1000 - (overlap ? 0 : bwHz)) / 2000));
    check(!spacing || limit, 'No room for randomized spacing. Use spacing seed 0 or widen the band.');
    for (const [factor, bandwidth, symbols] of [[sf, bwHz, preamble], [syncSf, syncBwHz, 32]]) {
      const symbolUs = 1e6 * 2 ** factor / bandwidth;
      const blocks = Math.ceil((510 - factor + (factor <= 6 ? 9 : 11)) / (factor - (symbolUs >= 16000 ? 2 : 0)));
      check((symbols + (factor <= 6 ? 6.25 : 4.25) + 8 + 8 * blocks) * symbolUs * 4 <= 0xffffffff,
        'This preamble and modulation exceed the firmware airtime limit.');
    }
    const p = { count, seed, spacing, sync, overlap, lowKHz, highKHz, bwHz, syncBwHz, sf, syncSf, cr, preamble,
      bins, skip, skips, network, paired, syncKHz, span, margin, dense, limit, command: 'set fhss ' + csv };
    if (syncBwHz !== bwHz || syncKHz) {
      const center = centerHz(p, sync), separation = overlap ? 1 : (syncBwHz + bwHz) / 2;
      check(center - syncBwHz / 2 >= lowKHz * 1000 && center + syncBwHz / 2 <= highKHz * 1000,
        'Sync extends outside the selected band. Move it inward or widen the band.');
      check(((!sync || center - centerHz(p, sync - 1) >= separation) &&
        (sync + 1 === count || centerHz(p, sync + 1) - center >= separation)),
        'Sync overlaps an adjacent data channel. Increase spacing or choose a different sync channel.');
    }
    return p;
  }

  function binFor(bin, skips) {
    for (const n of skips) if (bin >= n) bin++;
    return bin;
  }

  function countField(count, skips, network) {
    return [count, ...skips].join(':') + (network ? '@' + network : '');
  }

  // Position in half-bin units. Channel and slot numbers stay contiguous.
  function position(p, i) {
    const bin = binFor(i + Number(p.paired && i > p.sync), p.skips);
    return bin * 2 + 1 + Number(p.paired && i === p.sync);
  }

  function centerHz(p, i) {
    if (p.syncKHz && i === p.sync) return p.syncKHz * 1000;
    const steps = p.count - 1;
    const center = p.lowKHz * 1000 + (p.dense
      ? p.margin + Math.round((p.span - 2 * p.margin) * i / steps)
      : Math.round(p.span * position(p, i) / (2 * p.bins)));
    if (!p.spacing || !i) return center;
    let v = (p.spacing + Math.imul(0x9e3779b9, i)) >>> 0;
    v = Math.imul(v ^ (v >>> 16), 0x85ebca6b);
    v = Math.imul(v ^ (v >>> 13), 0xc2b2ae35);
    v = (v ^ (v >>> 16)) >>> 0;
    const shifted = center + (v % (2 * p.limit + 1) - p.limit) * 1000;
    return p.overlap ? Math.min(shifted, p.highKHz * 1000 - p.margin) : shifted;
  }

  function schedule(p) {
    const channels = [];
    let state = p.seed;
    for (let i = 0; i < p.count; i++) {
      const hz = centerHz(p, i);
      const step = i ? hz - channels[i - 1].hz : null;
      check(!i || Math.fround(Math.fround(hz) / 1e6) > Math.fround(Math.fround(channels[i - 1].hz) / 1e6),
        'Two channel centers round to the same radio frequency.');
      const bwHz = i === p.sync ? p.syncBwHz : p.bwHz;
      const gap = i ? step - (bwHz + channels[i - 1].bwHz) / 2 : null;
      channels.push({ channel: i, hz, step, gap, sync: i === p.sync, bwHz, sf: i === p.sync ? p.syncSf : p.sf });
    }
    const slots = channels.slice();
    for (let i = p.count - 1; i; i--) {
      state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
      const j = Math.floor(state * (i + 1) / 4294967296);
      [slots[i], slots[j]] = [slots[j], slots[i]];
    }
    const zero = slots.indexOf(channels[0]);
    [slots[0], slots[zero]] = [slots[zero], slots[0]];
    slots.forEach((row, slot) => Object.assign(row, { slot, start: slotMs * slot }));
    const packedSF = p.sf | (p.syncSf === p.sf ? 0 : p.syncSf << 4);
    const words = [p.seed, p.spacing, p.lowKHz, p.highKHz, p.bwHz, p.count, packedSF, p.cr];
    if (p.sync || p.overlap) words.push(p.sync | (p.overlap << 7));
    if (p.preamble !== 32) words.push(0x10000 | p.preamble);
    if (p.syncBwHz !== p.bwHz) words.push(0x80000000 | p.syncBwHz);
    if (p.skip || p.paired) words.push(0x40000000 | p.skip | (p.paired ? 128 : 0));
    if (p.syncKHz) words.push(0x20000000 | p.syncKHz);
    for (const pos of p.skips.slice(1)) words.push(0x10000000 | pos);
    if (p.network) words.push(0x08000000, p.network);
    const tag = words.reduce((h, word) => Math.imul(h ^ word, 16777619) >>> 0, 2166136261);
    const steps = channels.slice(1).map(row => row.step);
    return { slots, channels, tag, min: Math.min(...steps), max: Math.max(...steps) };
  }

  // Explain the fitted command in its actual field order. Keep the literal
  // text visible even if leading zeroes or default placeholders were used.
  function explainPlan(p, plan) {
    const fields = p.command.slice('set fhss '.length).split(',');
    const count = fields.shift();
    const preamble = hasPreamble(fields) ? fields.pop() : undefined;
    const [low, high, bw, sf, cr] = fields.splice(-5);
    const sync = plan.channels[p.sync];
    let channels = `${p.count - 1} data hops and one sync channel.`;
    if (p.skips.length) {
      const label = p.skips.length === 1 ? 'position' : 'positions';
      channels += ` Skip grid ${label} ${p.skips.join(', ')} before numbering channels.`;
    }
    if (count.includes('@')) channels += ` Network ID ${p.network} separates timing from other networks.`;
    const rows = [[count, 'Channels', channels]];
    const options = [
      ['Order seed', `Seed ${p.seed} sets the order in which the radio visits the channels.`],
      ['Spacing seed', p.spacing ? `Seed ${p.spacing} shifts centers within their grid positions.` :
        'Zero keeps the grid evenly spaced.'],
      ['Sync channel', `Channel ${p.sync} uses ${sync.hz / 1e6} MHz in slot ${sync.slot}. Numbering starts at zero.` +
        (p.paired ? ' The + centers sync across two grid positions.' : p.syncKHz ? ' The @ pins the frequency.' : '')],
      ['Overlap', p.overlap ? 'Adjacent signals may overlap.' : 'Keep adjacent signals separate.']
    ];
    fields.forEach((value, i) => rows.push([value || '(blank)', ...options[i]]));
    rows.push([low, 'Lower edge', `The band starts at ${p.lowKHz / 1000} MHz.`],
      [high, 'Upper edge', `The band ends at ${p.highKHz / 1000} MHz.`],
      [bw, 'Bandwidth', `Data uses ${p.bwHz / 1000} kHz and sync uses ${p.syncBwHz / 1000} kHz.`],
      [sf, 'Spreading factor', `Data uses SF${p.sf} and sync uses SF${p.syncSf}.`],
      [cr, 'Coding rate', `Both use CR 4/${p.cr}.`],
      [preamble ?? '(omitted)', 'Preamble', `Data uses ${p.preamble} chirps. Sync always uses 32 chirps. Strict mode can shorten jumbo data packets.`]);
    return rows;
  }

  function reservation(mhz, khz, name = 'Custom') {
    check(/^\d+(\.\d{1,6})?$/.test(mhz) && +mhz >= 137 && +mhz <= 2500,
      'Enter a center from 137 to 2500 MHz with up to six decimal places.');
    check(/^\d+(\.\d{1,3})?$/.test(khz) && +khz > 0 && +khz <= 2500000,
      'Enter a positive bandwidth in kHz with up to three decimal places.');
    return { name, hz: Math.round(+mhz * 1e6), bwHz: Math.round(+khz * 1000) };
  }

  // Validate a paste as a unit. Keep wider signals at the same center distinct.
  function parseReservations(text, defaultKHz, existing = [], columns = false) {
    const key = b => b.hz + '/' + b.bwHz;
    const seen = new Set(existing.map(key));
    const additions = [];
    const entries = columns ? text.split(/[\r\n]+/).map(row => row.trim()).filter(Boolean) :
      text.split(/[,;\s]+/).filter(Boolean);
    check(entries.length, 'Enter at least one center frequency in MHz.');
    entries.forEach((entry, i) => {
      let band;
      try {
        const fields = columns ? entry.split(/\s*,\s*|\s+/) : entry.split('/');
        if (columns) check(fields.length === 2, 'Enter one center and one width per row.');
        else check(fields.length <= 2, 'Use MHz or MHz/kHz for each entry.');
        const [center, width = defaultKHz] = fields;
        band = reservation(center, width);
      } catch (err) {
        throw new Error('Entry ' + (i + 1) + ' (' + entry + ') is invalid. ' + err.message);
      }
      if (seen.has(key(band))) return;
      seen.add(key(band));
      additions.push(presetsUS.find(b => key(b) === key(band)) || band);
    });
    check(additions.length, 'These frequencies and bandwidths are already on the list.');
    return additions;
  }

  function gapHz(row, band) {
    return Math.abs(row.hz - band.hz) - (row.bwHz + band.bwHz) / 2;
  }

  function nearest(plan, band) {
    return plan.channels.reduce((best, row) => gapHz(row, band) < gapHz(best, band) ? row : best);
  }

  // A plan has no per-hop override table. Fit the actual command fields, then
  // round-trip through the same parser and schedule used for copy and CSV.
  // The first next() runs the quick pass. Later calls resume bounded batches
  // and yield the number of extra trials, so the UI can pause between them.
  function* searchReservations(p, bands, guardHz = 25000, lockSync = false, autoSkip = true) {
    if (!bands.length) return p;
    check(Number.isSafeInteger(guardHz) && guardHz >= 0 && guardHz <= 2500000000,
      'Enter a nonnegative guard in kHz with up to three decimal places.');
    const original = schedule(p), sync = original.channels[p.sync];
    if (p.syncKHz) lockSync = true;
    const clear = plan => bands.every(b => gapHz(nearest(plan, b), b) >= guardHz);
    if (clear(original) && original.channels.every(row => row.gap >= 0)) return p;
    const conflict = bands.find(b => gapHz(sync, b) < guardHz);
    const blockedSync = Boolean(conflict);
    check(!lockSync || !blockedSync, conflict && 'Not physically possible. The locked sync frequency conflicts with ' +
      conflict.name + ' at ' + conflict.hz / 1e6 + ' MHz. Change the sync setting or edit the reservation.');
    const width = p.bwHz / 1000 + (p.bwHz === p.syncBwHz ? '' : '/' + p.syncBwHz / 1000);
    const syncField = p.syncKHz ? p.sync + '@' + p.syncKHz / 1000 : p.paired ? p.sync + '+' : p.sync;
    const fields = p.command.split(',');
    const preambleField = hasPreamble(fields) ? fields.at(-1) : undefined;
    function candidate(low, span, spacing, skips = p.skips) {
      const csv = [countField(p.count, skips, p.network), p.seed, spacing, syncField,
        0, low / 1000, (low + span) / 1000,
        width, sfField(p.sf, p.syncSf), p.cr];
      if (preambleField !== undefined) csv.push(preambleField);
      const fitted = parsePlan(csv.join(','));
      const plan = schedule(fitted);
      if (lockSync && plan.channels[p.sync].hz !== sync.hz) return null;
      return clear(plan) && plan.channels.every(row => row.gap >= 0) ? fitted : null;
    }

    // Search nested, evenly spaced grids from widest to narrowest. When a
    // channel hits a reserved interval, jump the lower band edge past that
    // conflict. Smaller shifts would leave the same pair in conflict.
    const spanKHz = p.highKHz - p.lowKHz;
    const minStep = Math.max(p.bwHz, (p.bwHz + p.syncBwHz) / (p.paired ? 3 : 2),
      p.sync === 0 || p.sync === p.count - 1 ? p.syncBwHz / (p.paired ? 2 : 1) : 0);
    const minSpan = Math.ceil(minStep * p.bins / 1000);
    const sorted = bands.map(b => ({ lo: b.hz - b.bwHz / 2 - guardHz, hi: b.hz + b.bwHz / 2 + guardHz }))
      .sort((a, b) => a.lo - b.lo);
    // Even freely placed channels must fit in frequency order. Pack each
    // signal as far left as possible before spending time on firmware grids.
    let edge = p.lowKHz * 1000, next = 0;
    for (let i = 0; i < p.count; i++) {
      const widthHz = i === p.sync ? p.syncBwHz : p.bwHz;
      if (lockSync && i === p.sync) {
        check(edge <= sync.hz - widthHz / 2, 'Not physically possible. No clear plan fits below the locked sync frequency.');
        edge = sync.hz + widthHz / 2;
      } else {
        while (next < sorted.length && sorted[next].lo < edge + widthHz)
          edge = Math.max(edge, sorted[next++].hi);
        edge += widthHz;
      }
      check(edge <= p.highKHz * 1000, 'Not physically possible. No clear plan fits the available spectrum. Even with free placement, only ' +
        i + ' of ' + p.count + ' channels fit in order at the selected widths and gap.');
    }

    function shift(low, span, seeded = null) {
      let j = 0;
      for (let i = 0; i < p.count; i++) {
        const center = p.syncKHz && i === p.sync ? sync.hz : seeded ? centerHz(seeded, i) :
          low * 1000 + Math.round(span * 1000 * position(p, i) / (2 * p.bins));
        const half = (i === p.sync ? p.syncBwHz : p.bwHz) / 2;
        while (j < sorted.length && sorted[j].hi <= center - half) j++;
        if (j === sorted.length) break;
        if (sorted[j].lo < center + half) return Math.ceil((sorted[j].hi - center + half) / 1000);
      }
      return 0;
    }
    const batch = 256;
    const unfinished = [];
    function* uniform(fixed, wholeSteps) {
      const stride = wholeSteps ? p.bins : spanKHz <= 52000 ? 1 : 2 * p.bins;
      const first = wholeSteps ? spanKHz - spanKHz % p.bins : spanKHz;
      let remaining = 60000;
      for (let span = first; span >= minSpan; span -= stride) {
        const end = p.highKHz - span;
        let low = fixed ? (sync.hz - Math.round(span * 1000 * position(p, p.sync) / (2 * p.bins))) / 1000 : p.lowKHz;
        let last = end;
        if (p.syncKHz) {
          // A pinned sync must fit between its neighbors as the grid slides.
          const offset = i => Math.round(span * 1000 * position(p, i) / (2 * p.bins));
          const half = (p.syncBwHz + p.bwHz) / 2;
          const right = p.sync + 1 < p.count ? offset(p.sync + 1) - half : span * 1000 - p.syncBwHz / 2;
          const left = p.sync ? offset(p.sync - 1) + half : p.syncBwHz / 2;
          low = Math.max(p.lowKHz, Math.ceil((sync.hz - right) / 1000));
          last = Math.min(end, Math.floor((sync.hz - left) / 1000));
        }
        if (!Number.isInteger(low) || low < p.lowKHz) continue;
        while (low <= last) {
          if (!remaining) {
            yield;
            remaining = batch;
          }
          remaining--;
          const delta = shift(low, span);
          if (!delta) return candidate(low, span, 0);
          if (fixed && !p.syncKHz) break;
          low += delta;
        }
      }
      return null;
    }
    function quickGrid(fixed, wholeSteps = false) {
      const grid = uniform(fixed, wholeSteps);
      const result = grid.next();
      if (!result.done) unfinished.push(grid);
      return result.value;
    }
    if (minSpan <= spanKHz) {
      // A crowded list can exhaust the fine search near the widest spans.
      // Also try whole-kHz channel spacings across the full range.
      const even = (!blockedSync && quickGrid(true)) || (!lockSync && (quickGrid(false) || quickGrid(false, true)));
      if (even) return even;
    }
    // Varied spacing can clear multiple bands that no uniform grid can
    // straddle. The spacing seed leaves the transmission order untouched.
    const trial = {...p, overlap: 0};
    const minVaried = Math.ceil((p.bwHz + 3000) * p.bins / 1000);
    function varied(seed, span, low) {
      trial.spacing = seed;
      trial.lowKHz = low;
      trial.span = span * 1000;
      trial.limit = Math.floor((Math.floor(trial.span / p.bins) - p.bwHz - 1000) / 2000);
      let hz = centerHz(trial, p.sync);
      if (lockSync) {
        low += (sync.hz - hz) / 1000;
        if (!Number.isInteger(low) || low < p.lowKHz || low + span > p.highKHz) return null;
        trial.lowKHz = low;
        hz = sync.hz;
      }
      trial.highKHz = low + span;
      const half = p.syncBwHz / 2;
      if (hz - half < low * 1000 || hz + half > trial.highKHz * 1000) return null;
      if ((p.sync && hz - centerHz(trial, p.sync - 1) < half + p.bwHz / 2) ||
          (p.sync + 1 < p.count && centerHz(trial, p.sync + 1) - hz < half + p.bwHz / 2)) return null;
      return shift(low, span, trial) ? null : candidate(low, span, seed);
    }
    const quickSeeds = 4096;
    if (spanKHz >= minVaried) {
      for (let seed = 1; seed <= quickSeeds; seed++) {
        const fitted = varied(seed, spanKHz, p.lowKHz);
        if (fitted) return fitted;
      }
    }

    // On a uniform grid, the raw sync index fixes the number of holes
    // on each side. Skip every conflict, then fill any surplus holes with
    // clear interior bins. This avoids enumerating combinations of holes.
    function* withSkips() {
      const pair = Number(p.paired);
      const reserved = [];
      for (const band of sorted) {
        const last = reserved.at(-1);
        if (last && last.hi >= band.lo) last.hi = Math.max(last.hi, band.hi);
        else reserved.push({...band});
      }
      function blocked(hz, half) {
        let left = 0, right = reserved.length;
        while (left < right) {
          const mid = (left + right) >> 1;
          if (reserved[mid].hi <= hz - half) left = mid + 1;
          else right = mid;
        }
        return left < reserved.length && reserved[left].lo < hz + half;
      }
      const minWidth = p.bwHz / 1000;
      function fit(low, span, bins, rawSync) {
        if (!Number.isInteger(low) || low < p.lowKHz || low + span > p.highKHz) return null;
        const hz = pos => low * 1000 + Math.round(span * 1000 * pos / (2 * bins));
        const center = p.syncKHz ? sync.hz : hz(2 * rawSync + 1 + pair);
        const half = p.syncBwHz / 2, sep = half + p.bwHz / 2;
        if ((lockSync && center !== sync.hz) || center - half < low * 1000 ||
            center + half > (low + span) * 1000 || blocked(center, half)) return null;
        const skips = [];
        function side(first, end, need) {
          if (need > end - first) return false;
          const spare = [];
          let holes = end - first - need;
          for (let i = first; i < end; i++) {
            const data = hz(2 * i + 1);
            const edge = i === 0 || i === bins - 1;
            if (p.skips.includes(i) || (i < rawSync ? center - data : data - center) < sep ||
                blocked(data, p.bwHz / 2)) {
              if (edge || !holes) return false;
              skips.push(i);
              holes--;
            } else if (!edge && spare.length < maxSkips) spare.push(i);
          }
          if (spare.length < holes) return false;
          skips.push(...spare.slice(0, holes));
          return true;
        }
        if (p.skips.includes(rawSync) || (pair && p.skips.includes(rawSync + 1)) ||
            !side(0, rawSync, p.sync) || !side(rawSync + 1 + pair, bins, p.count - p.sync - 1)) return null;
        return candidate(low, span, 0, skips.sort((a,b) => a - b));
      }
      let remaining = 12000;
      // Anchor on the requested sync, then try the original band edges.
      // Sweep other integer-kHz origins in resumable batches.
      for (const slide of [false, true]) {
        if (slide && lockSync && !p.syncKHz) break;
        for (let n = p.skips.length + 1; n <= Math.min(maxSkips, 128 - p.count - pair); n++) {
          const bins = p.count + pair + n;
          const step = Math.max(1, Math.ceil(spanKHz / 52000));
          for (let span = spanKHz; span >= minWidth * bins;
               span -= span % bins || bins * step) {
            const end = p.highKHz - span;
            for (let raw = p.sync; raw <= p.sync + n; raw++) {
              if ((!p.sync && raw) || (p.sync === p.count - 1 && raw !== p.sync + n)) continue;
              const anchor = (sync.hz - Math.round(span * 1000 * (2 * raw + 1 + pair) / (2 * bins))) / 1000;
              const edges = lockSync && !p.syncKHz ? [anchor] : [anchor, p.lowKHz, end];
              const last = slide ? end - 1 : edges.length - 1;
              for (let i = slide ? p.lowKHz + 1 : 0; i <= last; i++) {
                if (!remaining--) { yield; remaining = batch - 1; }
                const result = fit(slide ? i : edges[i], span, bins, raw);
                if (result) return result;
              }
            }
          }
        }
      }
      return null;
    }
    if (autoSkip) {
      const grid = withSkips(), result = grid.next();
      if (result.done && result.value) return result.value;
      if (!result.done) unfinished.unshift(grid);
    }

    // Seed offsets are whole kHz. With sync pinned, change the span by a
    // multiple that also moves its unshifted center by whole kHz.
    let stride = 1;
    if (lockSync && !p.syncKHz) while (stride * position(p, p.sync) % (2 * p.bins)) stride++;
    const spans = Math.floor((spanKHz - minVaried) / stride);
    // Channel zero never moves with the seed. Skip the full-band seed
    // sweep if that center is blocked.
    const full = spans >= 0 && !bands.some(b => gapHz(original.channels[0], b) < guardHz);
    // After a full 32-bit seed sweep, rotate the span and lower edge
    // assigned to each seed. Never repeat a sweep just to keep a timer alive.
    const fixedEdge = lockSync && !p.syncKHz;
    const sweeps = spans > 0 ? spans * (fixedEdge ? 1 : stride * spans + 1) : 0;
    let seed = 1, sweep = 0, trials = 0;
    while (unfinished.length || (full && !sweep) || sweep < sweeps) {
      yield trials;
      if (unfinished.length) {
        const result = unfinished[0].next();
        if (result.done) unfinished.shift();
        else trials += batch;
        if (result.value) return result.value;
      }
      // Interleave new full-band seeds with searches that vary the band
      // edges too. Two different strides distribute samples over both axes.
      if ((full && !sweep) || sweep < sweeps) {
        const end = Math.min(seed + batch, 0x100000000);
        for (; seed < end; seed++) {
          if (full && !sweep && seed + quickSeeds <= 0xffffffff) {
            trials++;
            const fitted = varied(seed + quickSeeds, spanKHz, p.lowKHz);
            if (fitted) return fitted;
          }
          if (sweep < sweeps) {
            const sample = Math.floor((Math.imul(seed, 0x9e3779b9) >>> 0) * spans / 0x100000000);
            const cut = stride * (1 + (sample + sweep) % spans);
            const origin = Math.floor((Math.imul(seed, 0x6a09e667) >>> 0) * (cut + 1) / 0x100000000);
            const offset = fixedEdge ? 0 : (origin + Math.floor(sweep / spans)) % (cut + 1);
            trials++;
            const fitted = varied(seed, spanKHz - cut, p.lowKHz + offset);
            if (fitted) return fitted;
          }
        }
        if (seed === 0x100000000) {
          seed = 1;
          sweep++;
        }
      }
    }
    throw new Error('No clear plan found inside these band edges. Try a wider range, fewer reservations, a smaller guard or an unlocked sync frequency.');
  }

  function fitReservations(...args) {
    const result = searchReservations(...args).next();
    check(result.done, 'No clear plan found in the quick search.');
    return result.value;
  }

  // Explicit header and CRC. Use the packet duration, excluding driver timeouts.
  function airtime(p, bytes, sync = false, preamble = p.preamble) {
    const sf = sync ? p.syncSf : p.sf;
    const symbolMs = 1000 * 2 ** sf / (sync ? p.syncBwHz : p.bwHz);
    const de = symbolMs >= 16 || (p.lowKHz > 1000000 && sf > 10) ? 1 : 0;
    const coded = Math.floor((2 * bytes + (sf <= 6 ? 8 : 10) - 2 * de) / (sf - 2 * de));
    return ((sync ? 32 : preamble) + (sf <= 6 ? 6.25 : 4.25) + 8 + coded * p.cr) * symbolMs;
  }

  // Always try the configured length first. Only an otherwise oversized
  // packet in an empty slot can borrow preamble symbols.
  function dataPacket(p, bytes, strict) {
    const normal = airtime(p, bytes);
    if (!strict || normal <= 400) return {normal, duration: normal, preamble: p.preamble};
    for (let n = Math.min(32, p.preamble - 1); n >= 8; n--) {
      const duration = airtime(p, bytes, false, n);
      if (duration <= 400) return {normal, duration, preamble: n};
    }
    return {normal, duration: airtime(p, bytes, false, 8), preamble: 0};
  }

  // Best case for equal tagged frames. Match the firmware's 10 ms opening,
  // 5 ms rearm gap and 16 ms retune margin. A lone frame can run long.
  function slotCapacity(duration) {
    const gap = 5;
    return Math.max(1, Math.floor((400 - 10 - 16 + gap) / (Math.ceil(duration) + gap)));
  }

  // US 902-928 MHz FHSS only, 47 CFR 15.247(a)(1)(i).
  function screen(p, plan, measured, repeats, used, strict = false) {
    if (p.lowKHz < 902000 || p.highKHz > 928000) return null;
    const width = measured === null ? p.bwHz : measured * 1000;
    check(Number.isFinite(width) && width > 0, 'Enter a positive measured bandwidth or leave it blank.');
    check(Number.isInteger(repeats) && repeats >= 1, 'Enter at least one transmission per frequency.');
    check(Number.isFinite(used) && used >= 0 && used <= 400, 'Other airtime must be between 0 and 400 ms.');
    const [minimum, seconds] = width < 250000 ? [50, 20] : [25, 10];
    const separation = Math.max(25000, width);
    const flags = [];
    if (width > 500000) flags.push('The 20 dB width exceeds 500 kHz.');
    const data = plan.channels.filter(row => !row.sync);
    const minStep = data.length > 1 ? Math.min(...data.slice(1).map((row, i) => row.hz - data[i].hz)) : null;
    if (data.length < minimum) flags.push('Too few data hops. This width requires at least ' + minimum + ' excluding sync.');
    if (minStep !== null && minStep < separation) flags.push('Minimum data spacing is below the required ' + separation / 1000 + ' kHz.');
    if (data[0].hz - width / 2 < 902e6 || data.at(-1).hz + width / 2 > 928e6)
      flags.push('Estimated signal extends outside 902-928 MHz.');
    if (data.some(row => Math.abs(row.hz - plan.channels[p.sync].hz) < (p.syncBwHz + width) / 2))
      flags.push('The estimated data signal overlaps nominal sync bandwidth.');
    let max = 255;
    while (max >= 2) {
      const packet = dataPacket(p, max, strict);
      if (packet.preamble && (packet.normal <= 400 || (repeats === 1 && !used))
          && packet.duration * repeats + used <= 400) break;
      max--;
    }
    if (max < 2) max = 0;
    // US FHSS peak conducted power, before antenna-gain reductions.
    const powerMW = width > 500000 || data.length < minimum ? null : data.length >= 50 ? 1000 : 250;
    return { width, minimum, seconds, separation, flags, max, minStep, dataCount: data.length, powerMW };
  }

  // The preset order is part of file format 1. Keep a selection bit per
  // preset, even when two presets describe the same radio frequencies.
  function saveConfig(command, bands, options) {
    const active = new Set(bands);
    const meters = new Set(bands.filter(b => b.name === 'Power meter').map(b => b.hz));
    const missing = options.meters ? powerMeters(...options.pattern, options.omit)
      .filter(b => !meters.has(b.hz)).map(b => b.hz) : [];
    const state = {v: 1, command: parsePlan(command).command, ...options,
      presets: presetsUS.map(b => +active.has(b)).join(''), missing,
      custom: bands.filter(b => b.name === 'Custom').map(b => [b.hz, b.bwHz])};
    readConfig(state);
    return JSON.stringify(state);
  }

  function readConfig(state) {
    const bad = 'Invalid planner settings. Choose a version 1 FHSS planner file.';
    check(state && state.v === 1 && typeof state.command === 'string' && state.command.length <= 256 &&
      (state.strict === undefined || typeof state.strict === 'boolean') &&
      ['lock','skip','meters','omit'].every(k => typeof state[k] === 'boolean') &&
      ['usa','wide'].includes(state.sync) && [62.5,125,250].includes(state.width) &&
      (state.hops === undefined || state.hops === 50 || (state.width === 250 && state.hops === 25)) &&
      typeof state.presets === 'string' && state.presets.length === presetsUS.length && /^[01]+$/.test(state.presets) &&
      Array.isArray(state.custom) && state.custom.length <= 8192 &&
      Array.isArray(state.missing) && state.missing.length <= 2048 &&
      Array.isArray(state.pattern) && state.pattern.length === 3 &&
      [...state.pattern, state.guard].every(v => typeof v === 'string' && v.length <= 20), bad);
    parsePlan(state.command);
    check(scaled(state.guard) <= 2500000000, bad);
    const bands = presetsUS.filter((b,i) => state.presets[i] === '1');
    const missing = new Set(state.missing);
    if (state.meters) {
      for (const b of powerMeters(...state.pattern, state.omit))
        if (!missing.delete(b.hz)) bands.push(b);
    }
    check(!missing.size, bad);
    for (const pair of state.custom) {
      check(Array.isArray(pair) && pair.length === 2 && pair.every(Number.isSafeInteger), bad);
      bands.push(reservation(pair[0] / 1e6, pair[1] / 1000));
    }
    return bands;
  }

  if (typeof module !== 'undefined' && module.exports) {
    module.exports = {saveConfig, readConfig, parsePlan, withSpreadingFactor, explainPlan, schedule, airtime, dataPacket, slotCapacity, screen, reservation, parseReservations, northAmerica,
      noiseExample, powerMeters, meshCore, meshtastic, repeaters, gapHz, nearest, fitReservations, searchReservations};
  }
  if (typeof document === 'undefined') return;
  if (typeof document$ !== 'undefined') document$.subscribe(mount);
  else if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', mount);
  else mount();

  function mount() {
    const root = document.getElementById('fhss-planner');
    if (!root || root.dataset.ready) return;
    root.dataset.ready = 'true';
    const $ = selector => root.querySelector(selector);
    const presets = ['50,122525,902,928,125,7,5', defaultPlan, '50,122525,42,7,0,902,928,125,7,5,48',
      '51,122525,0,25,0,904.925,925.325,125/500,7,5', usaPlan];
    const bands = [...repeaters.flat(), ...powerMeters(911, 300, 12.5)];
    const sfOptions = [5,6,7,8,9,10,11,12].map(sf => `<option value="${sf}">SF${sf}</option>`).join('');
    const choices = (group, compact = false) => group.map(b => {
      const freq = (b.hz / 1e6).toFixed(compact || b.hz % 1000 ? 4 : 3);
      const title = compact ? freq : `${b.name}<small>${freq} MHz / ${b.bwHz / 1000} kHz</small>`;
      return `<label><input type="checkbox" data-reserve="${presetsUS.indexOf(b)}"><span>${title}</span></label>`;
    }).join('');
    root.innerHTML = `
      <section>
        <div class="fh-head"><label for="fh-command">Starting plan</label>
          <label>Data SF <select id="fh-sf">${sfOptions}</select></label>
          <label>Sync SF <select id="fh-sync-sf">${sfOptions}</select></label>
          <label>Network ID <input id="fh-network" inputmode="numeric" value="0"></label>
        </div>
        <input id="fh-command" spellcheck="false" autocapitalize="none" autocomplete="off" value="set fhss ${usaPlan}">
        <div id="fh-low-sf" class="fh-warn" hidden>SF5 and SF6 require compatible FHSS radios such as the SX1262. SX127x nodes require SF7 or higher on both data and sync.</div>
        <div class="fh-actions"><button data-example="0">49 data hops + sync (125 kHz)</button><button data-example="1">Default \u00b7 64</button>
          <button data-example="2">Varied spacing \u00b7 48 symbols</button>
          <button data-example="3">US 50 hops + sync (125/500)</button>
          <button data-example="4">USA sync + 50 data hops (125/62.5)</button></div>
        <div class="fh-note">After the channel count and any options, enter low MHz, high MHz, bandwidth in kHz, SF, CR and optional data preamble. Sync always uses 32 chirps. For bandwidth and SF, enter one value for both or use data/sync. For example, 250/62.5,8/7,5 keeps SF7 on sync.</div>
        <details class="fh-group" id="fh-config">
          <summary>Save, load or share settings</summary>
          <div class="fh-note">Include the starting command, exclusions, meter pattern, gap and search options. Shared links contain these settings.</div>
          <div class="fh-actions">
            <input id="fh-name" aria-label="Settings name" placeholder="Settings name" maxlength="60">
            <button id="fh-save">Save in browser</button>
            <select id="fh-saved" aria-label="Saved settings"></select>
            <button id="fh-load">Load</button><button id="fh-delete">Delete</button>
          </div>
          <div class="fh-actions">
            <button id="fh-export">Export JSON</button><button id="fh-import">Import JSON</button>
            <input type="file" accept=".json,application/json" id="fh-file" hidden>
            <button id="fh-share">Copy link</button>
          </div>
          <input id="fh-link" aria-label="Share link" readonly hidden>
          <div class="fh-note" role="status" id="fh-saved-status"></div>
        </details>
        <div class="fh-noise">
          <strong>Power meter examples</strong>
          <div class="fh-note">Load a plan with MediaMesh, 33 cm repeaters and a 300 kHz power meter pattern around 911 MHz. This replaces the current plan and exclusions.</div>
          <div class="fh-actions">
            <label>Sync<select id="fh-noise-sync">
              <option value="usa">USA 910.525 MHz / 62.5 kHz</option>
              <option value="wide">910.100 MHz / 500 kHz</option>
            </select></label>
            <div id="fh-noise-data" role="radiogroup" aria-label="Data bandwidth and hop count">
              ${[[62.5,50],[125,50],[250,50],[250,25]].map(([w,n]) =>
                `<label><input type="radio" name="fh-data" value="${w}" data-hops="${n}" ${w === 125 ? 'checked' : ''}> ${w} kHz / ${n} hops${n === 25 ? '*' : ''}</label>`).join('')}
            </div>
            <button id="fh-load-noise">Load example</button>
          </div>
          <div class="fh-note" id="fh-noise-note"></div>
          <div class="fh-note">* US peak conducted power for 25 hops at 250 kHz is limited to <strong>250 mW</strong>.
            With 50 hops, both 250 kHz and 125 kHz allow up to <strong>1 W</strong>.
            The 25-hop option requires at least 250 kHz measured 20 dB bandwidth.
            Antenna gain and equipment authorization may lower these limits.
            <a href="https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247">47 CFR &sect;15.247</a></div>
        </div>
      </section>
      <section>
        <div class="fh-head"><strong>Frequencies to avoid</strong><button id="fh-clear" hidden>Clear all</button></div>
        <div class="fh-note">Select presets or add your own. The planner automatically searches for settings that keep both data and sync clear.</div>
        <div class="fh-group">
          <label><input id="fh-meters" type="checkbox" checked> <strong>Power meters</strong></label>
          <span class="fh-note" id="fh-meter-count"></span>
          <div class="fh-inputs">
            <label>Center (MHz)<input id="fh-meter-center" value="911" inputmode="decimal"></label>
            <label>Spacing (kHz)<input id="fh-meter-spacing" value="300" inputmode="decimal"></label>
            <label>Half-width (kHz)<input id="fh-meter-half" value="12.5" inputmode="decimal"></label>
          </div>
          <label><input id="fh-omit" type="checkbox"> Omit the 910.100 MHz meter center for wide sync</label>
        </div>
        <div class="fh-group"><strong>MeshCore</strong>
          <div class="fh-presets">${choices(meshCore)}</div>
        </div>
        <details class="fh-group"><summary>Meshtastic US <span id="fh-mt-count"></span></summary>
          <div class="fh-note">Default public frequencies. Use custom input for other slots.</div>
          <div class="fh-presets">${choices(meshtastic)}</div>
        </details>
        <details class="fh-group"><summary>33 cm ham repeaters <span id="fh-ham-count"></span></summary>
          <div class="fh-note">US repeater centers in MHz, 12.5 kHz per channel. Select each side independently.</div>
          ${repeaters.map((side, i) => `<label><input type="checkbox" data-side="${i}"> All ${i ? 'outputs' : 'inputs'}</label>
            <div class="fh-presets fh-ham">${choices(side, true)}</div>`).join('')}
        </details>
        <div class="fh-group"><strong>Custom frequencies</strong></div>
        <div class="fh-note" id="fh-paste"></div>
        <label class="fh-columns"><input type="checkbox" id="fh-columns"> Paste two columns (MHz, kHz) from a spreadsheet or CSV</label>
        <form id="fh-add" novalidate>
          <label><span id="fh-entry-label"></span><textarea id="fh-center" rows="2" spellcheck="false" aria-describedby="fh-paste" required></textarea></label>
          <label id="fh-default">Default width (kHz)<input id="fh-bandwidth" type="text" inputmode="decimal" value="62.5" required></label>
          <button type="submit">Add to list</button>
        </form>
        <div id="fh-entry-error" role="alert"></div>
        <div class="fh-settings">
          <label>Extra gap per side (kHz) <input id="fh-guard" type="text" inputmode="decimal" value="25"></label>
          <label><input type="checkbox" id="fh-skip" checked> Find skipped positions</label>
          <label><input type="checkbox" id="fh-lock" checked> Lock sync <span id="fh-lock-hz"></span></label>
        </div>
        <div id="fh-count" role="status"></div>
        <div id="fh-reservations"></div>
        <div class="fh-note">The search stays inside the starting band and keeps the hop count, order and sync slot. Lock sync to keep its exact frequency too.</div>
      </section>
      <section id="fh-result">
        <div class="fh-head"><strong>Radio command</strong><button id="fh-copy">Copy command</button></div>
        <output id="fh-fitted" aria-label="Fitted MeshCore command" tabindex="0"><span></span></output>
        <details id="fh-explain" class="fh-group">
          <summary>Read this command</summary>
          <div class="fh-note">Read left to right. In a pair separated by /, data comes first and sync comes second.</div>
          <dl></dl>
        </details>
        <div id="fh-grid" class="fh-note" hidden></div>
        <div id="fh-summary" class="fh-note" role="status"></div>
        <div id="fh-extended" class="fh-actions" hidden>
          <span id="fh-progress" class="fh-note"></span>
          <button id="fh-stop">Stop search</button>
          <button id="fh-more">Resume search</button>
        </div>
        <div id="fh-error" role="alert"></div>
      </section>
      <div id="fh-output">
        <div id="fh-stats"></div>
        <section>
          <div class="fh-head"><select id="fh-sort" aria-label="Chart and row order"><option value="channels">Frequency order</option><option value="slots">Hop order</option></select><span class="fh-note" id="fh-cycle"></span></div>
          <div id="fh-chart"></div>
          <div class="fh-head"><button id="fh-prev" aria-label="Previous slot">&larr;</button><output id="fh-point"></output>
            <button id="fh-next" aria-label="Next slot">&rarr;</button></div>
          <input type="range" id="fh-slide" aria-label="Inspect frequency and slot" min="0" value="0">
          <div class="fh-note" id="fh-radio"></div>
          <div class="fh-note" id="fh-legend" hidden>Red bands show frequencies to avoid at their specified widths. Orange marks sync.</div>
        </section>
        <section>
          <div class="fh-head"><strong>FCC screening</strong><a href="https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247">47 CFR &sect;15.247</a></div>
          <div id="fh-us">
            <label><input type="checkbox" id="fh-strict"> Strict 400 ms data limit</label>
            <div class="fh-note" id="fh-strict-command"></div>
            <div class="fh-inputs">
              <label>Data 20 dB width (kHz)<input id="fh-width" type="number" min="0" step="any" placeholder="Use nominal"></label>
              <label>TX per frequency<input id="fh-tx" type="number" min="1" value="1"></label>
              <label>Other airtime (ms)<input id="fh-used" type="number" min="0" max="400" step="any" value="0"></label>
              <label>Packet (bytes)<input id="fh-bytes" type="number" min="2" max="255" value="37"></label>
            </div>
            <div class="fh-note">Count packets from one transmitter on one data frequency within the window below. Include retries and other transmissions on that frequency. Evaluate the fixed sync channel separately.</div>
          </div>
          <div id="fh-report" aria-live="polite"></div>
          <div class="fh-note">Engineering estimate only. Check actual RF bandwidth, synchronized operation, power, antenna gain, emissions and equipment authorization separately.</div>
        </section>
        <section>
          <div class="fh-head"><strong>Frequency list</strong>
            <div class="fh-actions">
            <button id="fh-csv">Save CSV</button></div></div>
          <div class="fh-note">Spacing and gap use the next lower frequency. A negative gap indicates overlap.</div>
          <div class="fh-scroll"><table aria-label="Hop plan"><thead><tr><th>Slot</th><th>Start (s)</th><th>Channel</th><th>MHz</th><th>BW (kHz)</th><th>SF</th><th>Spacing (kHz)</th><th>Gap (kHz)</th></tr></thead>
          <tbody></tbody></table></div>
          <div class="fh-note"><a href="#jumbo-packet-airtime">Jumbo packet airtime at 125 kHz, SF7, CR 4/5</a>
            &middot; <a href="#maximum-packet-sizes-in-strict-mode">Maximum packet sizes in strict mode</a></div>
        </section>
      </div>`;
    const command = $('#fh-command'), fitted = $('#fh-fitted'), slider = $('#fh-slide'), chart = $('#fh-chart');
    const mhz = hz => (hz / 1e6).toFixed(6);
    const khz = hz => hz == null ? '-' : String(hz / 1000);
    const time = ms => (ms / 1000).toFixed(1);
    const ms = duration => Number(duration.toFixed(3)) + ' ms';
    const metric = (name, value) => `<div><small>${name}</small><strong>${value}</strong></div>`;
    let p, plan, search, meterError;
    const dataWidth = () => +$('#fh-noise-data input:checked').value;
    const dataHops = () => +$('#fh-noise-data input:checked').dataset.hops;
    const storageKey = 'meshcore.fhss.1.';
    const saved = $('#fh-saved'), message = $('#fh-saved-status');
    function savedList(selected) {
      saved.replaceChildren();
      try {
        for (const key of Object.keys(localStorage).sort()) {
          if (!key.startsWith(storageKey)) continue;
          const name = key.slice(storageKey.length);
          saved.add(new Option(name, name, false, name === selected));
        }
      } catch { message.textContent = 'Browser storage unavailable. Use JSON files instead.'; }
      saved.disabled = $('#fh-load').disabled = $('#fh-delete').disabled = !saved.length;
    }
    function snapshot() {
      check(!meterError, meterError);
      return saveConfig(command.value, bands, {
        pattern: ['center','spacing','half'].map(id => $('#fh-meter-' + id).value.trim()),
        meters: $('#fh-meters').checked, omit: $('#fh-omit').checked, guard: $('#fh-guard').value.trim(),
        skip: $('#fh-skip').checked, lock: $('#fh-lock').checked, strict: $('#fh-strict').checked,
        sync: $('#fh-noise-sync').value, width: dataWidth(), hops: dataHops()
      });
    }
    function restore(json) {
      check(typeof json === 'string' && json.length <= 512000, 'Invalid settings size.');
      const state = JSON.parse(json), restored = readConfig(state);
      command.value = state.command;
      bands.splice(0, bands.length, ...restored);
      for (const id of ['lock','skip','meters','omit']) $('#fh-' + id).checked = state[id];
      $('#fh-strict').checked = !!state.strict;
      ['center','spacing','half'].forEach((id,i) => { $('#fh-meter-' + id).value = state.pattern[i]; });
      $('#fh-guard').value = state.guard;
      $('#fh-noise-sync').value = state.sync;
      const hops = state.hops ?? (state.width === 250 ? 25 : 50);
      $(`#fh-noise-data input[value="${state.width}"][data-hops="${hops}"]`).checked = true;
      describeNoise();
      meterError = null;
      $('#fh-entry-error').textContent = '';
      refresh();
      message.textContent = 'Settings loaded. Check the resulting command before applying it.';
    }
    function action(id, fn) {
      $('#fh-' + id).onclick = async () => {
        $('#fh-link').hidden = true;
        try { await fn(); } catch (error) { message.textContent = error.message; }
      };
    }
    savedList();
    action('save', () => {
      const name = $('#fh-name').value.trim();
      check(name, 'Enter a name for these settings.');
      localStorage.setItem(storageKey + name, snapshot());
      savedList(name);
      message.textContent = 'Saved in this browser as ' + name + '.';
    });
    action('load', () => {
      restore(localStorage.getItem(storageKey + saved.value));
      $('#fh-name').value = saved.value;
    });
    action('delete', () => {
      localStorage.removeItem(storageKey + saved.value);
      savedList();
      message.textContent = 'Removed the saved copy. Current settings are unchanged.';
    });
    action('export', () => {
      download(snapshot(), 'application/json', 'fhss-settings.json');
      message.textContent = 'Exported planner settings.';
    });
    action('import', () => $('#fh-file').click());
    $('#fh-file').onchange = async event => {
      const file = event.target.files[0];
      if (!file) return;
      try {
        check(file.size <= 512000, 'Choose a settings file under 512 KB.');
        restore(await file.text());
      } catch (error) { message.textContent = error.message; }
      finally { event.target.value = ''; }
    };
    action('share', async () => {
      const url = new URL(location.href);
      url.hash = 'fhss=' + encodeURIComponent(snapshot());
      check(url.href.length <= 16000, 'This list is too long for a link. Use Export JSON.');
      const link = $('#fh-link');
      link.hidden = false;
      link.value = url.href;
      try {
        await navigator.clipboard.writeText(link.value);
        message.textContent = 'Link copied.';
      } catch {
        link.select();
        message.textContent = 'Copy the selected link.';
      }
      if (url.protocol === 'file:') message.textContent += ' This link is local. Use JSON to share across devices.';
    });
    function describeNoise() {
      $('#fh-noise-note').textContent = ($('#fh-noise-sync').value === 'wide' ?
        'Omit only the 910.100 MHz noise center for wide sync. Keep 86 noise bands.' :
        'Keep all 87 noise bands and lock sync to the USA preset.') +
        ' ' + dataHops() + ' data hops' + (dataWidth() === 250 ?
          ' with SF8 data, SF7 sync and a 12.5 kHz gap per side.' : ' with SF7 and a 25 kHz gap per side.');
    }
    $('#fh-noise-sync').onchange = $('#fh-noise-data').onchange = describeNoise;
    describeNoise();
    $('#fh-load-noise').onclick = () => {
      const wide = $('#fh-noise-sync').value === 'wide';
      const example = noiseExample(wide, dataWidth(), dataHops());
      command.value = example.command;
      bands.splice(0, bands.length, ...example.bands);
      $('#fh-meters').checked = true;
      $('#fh-meter-center').value = '911';
      $('#fh-meter-spacing').value = '300';
      $('#fh-meter-half').value = '12.5';
      $('#fh-omit').checked = wide;
      meterError = null;
      $('#fh-guard').value = example.guardKHz;
      $('#fh-lock').checked = true;
      $('#fh-entry-error').textContent = '';
      refresh();
    };
    function updateMeters() {
      meterError = null;
      for (let i = bands.length - 1; i >= 0; i--) {
        if (bands[i].name === 'Power meter') bands.splice(i, 1);
      }
      if ($('#fh-meters').checked) {
        try {
          const values = ['center','spacing','half'].map(id => $('#fh-meter-' + id).value.trim());
          bands.push(...powerMeters(...values, $('#fh-omit').checked));
        } catch (err) { meterError = err.message; }
      }
      refresh();
    }
    $('#fh-meters').onchange = $('#fh-omit').onchange = updateMeters;
    for (const id of ['center','spacing','half']) {
      $('#fh-meter-' + id).oninput = () => {
        $('#fh-meters').checked = true;
        updateMeters();
      };
    }
    function showReservations(result) {
      $('#fh-clear').hidden = !bands.length && !$('#fh-meters').checked;
      $('#fh-count').textContent = bands.length ? bands.length + (bands.length === 1 ? ' reservation' : ' reservations') : '';
      $('#fh-legend').hidden = !bands.length;
      const active = new Set(bands);
      const meters = bands.filter(b => b.name === 'Power meter');
      $('#fh-meter-count').textContent = meters.length ? meters.length + ' centers, ' + khz(meters[0].bwHz) + ' kHz wide' : '';
      $('#fh-mt-count').textContent = '(' + meshtastic.filter(b => active.has(b)).length + ' selected)';
      $('#fh-ham-count').textContent = '(' + repeaters.flat().filter(b => active.has(b)).length + ' selected)';
      root.querySelectorAll('[data-reserve]').forEach(box => {
        box.checked = active.has(presetsUS[box.dataset.reserve]);
      });
      root.querySelectorAll('[data-side]').forEach(box => {
        const group = repeaters[box.dataset.side];
        const n = group.filter(b => active.has(b)).length;
        box.checked = n === group.length;
        box.indeterminate = n > 0 && n !== group.length;
      });
      const list = $('#fh-reservations');
      list.replaceChildren();
      for (const band of bands) {
        const item = document.createElement('div');
        const label = document.createElement('span');
        label.textContent = band.name + ' - ' + Number(mhz(band.hz)) + ' MHz / ' + khz(band.bwHz) + ' kHz';
        if (result) {
          const closest = nearest(result, band);
          const detail = document.createElement('small');
          detail.textContent = 'Nearest ' + (closest.sync ? 'sync' : 'data') + ' at ' + mhz(closest.hz) +
            ' MHz, ' + khz(gapHz(closest, band)) + ' kHz clear';
          label.append(detail);
        }
        const remove = document.createElement('button');
        remove.textContent = 'Remove';
        remove.setAttribute('aria-label', 'Remove ' + label.firstChild.textContent);
        remove.onclick = () => toggleBand(band);
        item.append(label, remove);
        list.append(item);
      }
    }
    function toggleBand(band) {
      const i = bands.indexOf(band);
      if (i >= 0) bands.splice(i, 1);
      else bands.push(band);
      $('#fh-entry-error').textContent = '';
      refresh();
    }
    root.querySelectorAll('[data-reserve]').forEach(box => {
      box.onchange = () => toggleBand(presetsUS[box.dataset.reserve]);
    });
    root.querySelectorAll('[data-side]').forEach(box => {
      box.onchange = () => {
        for (const b of repeaters[box.dataset.side]) {
          const i = bands.indexOf(b);
          if (box.checked && i < 0) bands.push(b);
          if (!box.checked && i >= 0) bands.splice(i, 1);
        }
        refresh();
      };
    });
    $('#fh-clear').onclick = () => {
      bands.length = 0;
      meterError = null;
      $('#fh-meters').checked = $('#fh-omit').checked = false;
      $('#fh-entry-error').textContent = '';
      refresh();
    };
    function entryMode() {
      const columns = $('#fh-columns').checked;
      $('#fh-default').hidden = columns;
      $('#fh-add').classList.toggle('fh-pairs', columns);
      $('#fh-entry-label').textContent = columns ? 'Center (MHz), width (kHz)' : 'Centers (MHz)';
      $('#fh-center').placeholder = columns ? '910.525, 62.5\n911.1, 12.5' : '910.525, 911.1/12.5';
      $('#fh-paste').textContent = columns ? 'Paste one center and width per line, without a header. Separate columns with a comma or tab.' :
        'Separate centers with commas, spaces or new lines. Enter a width for any center as MHz/kHz, for example 911.1/12.5.';
      $('#fh-entry-error').textContent = '';
    }
    $('#fh-columns').onchange = entryMode;
    entryMode();
    $('#fh-add').onsubmit = event => {
      event.preventDefault();
      try {
        const additions = parseReservations($('#fh-center').value, $('#fh-bandwidth').value.trim(), bands, $('#fh-columns').checked);
        for (const band of additions) bands.push(band);
        $('#fh-entry-error').textContent = '';
        $('#fh-center').value = '';
        $('#fh-center').focus();
        refresh();
      } catch (err) { $('#fh-entry-error').textContent = err.message; }
    };
    $('#fh-guard').oninput = refresh;
    $('#fh-skip').onchange = $('#fh-lock').onchange = refresh;
    function report() {
      const out = $('#fh-report');
      const width = $('#fh-width');
      $('#fh-us').hidden = p.lowKHz < 902000 || p.highKHz > 928000;
      if ($('#fh-us').hidden) {
        out.textContent = 'Outside the 902-928 MHz band. This planner does not evaluate FCC limits for this plan.';
        return;
      }
      try {
        const measured = width.value === '' ? null : width.valueAsNumber;
        const repeats = $('#fh-tx').valueAsNumber, used = $('#fh-used').valueAsNumber;
        check(!width.validity.badInput, 'Enter the measured bandwidth in kHz.');
        const strict = $('#fh-strict').checked;
        $('#fh-strict-command').textContent = 'Apply separately on each radio with set fhss.strict ' + (strict ? 'on' : 'off');
        const s = screen(p, plan, measured, repeats, used, strict);
        const bytes = integer($('#fh-bytes').value, 2, 255, 'On-air packet size');
        const {normal, duration, preamble} = dataPacket(p, bytes, strict);
        const adapted = strict && normal > 400;
        const total = (preamble ? duration * repeats : 0) + used;
        const capacity = adapted ? 1 : slotCapacity(duration);
        const slot = !preamble
          ? '<div class="fh-warn">Blocked. Even 8 preamble symbols would take ' + ms(duration) + '.</div>'
          : adapted
          ? 'Sent alone in a fresh slot with ' + preamble + ' preamble symbols instead of ' + p.preamble +
            ' (' + ms(normal) + ' at the configured length). Shorter preambles can be harder to detect.' +
            (repeats > 1 || used ? '<div class="fh-warn">Requires an unused airtime window on this frequency.</div>' : '')
          : duration > 400
          ? '<div class="fh-warn">The firmware can send this packet alone across slot boundaries. It exceeds the 400 ms FCC screening threshold.</div>'
          : capacity === 1 ? 'One packet of this size can start per data slot.'
          : 'Up to ' + capacity + ' tagged packets of this size can share a data slot. Channel checks and radio delays can reduce this number.';
        const warning = s.flags.length ? `<div class="fh-warn">${s.flags.join(' ')}</div>`
          : '<div>Data hop count, spacing and width meet the screening thresholds.</div>';
        out.innerHTML = `
          <div class="fh-budget">
            <strong>${s.max ? 'Up to ' + s.max + ' bytes per packet within budget' : 'No packet fits this budget'}</strong>
            <span>400 ms per frequency in ${s.seconds} s</span>
          </div>
          <div class="fh-meter${total > 400 ? ' fh-over' : ''}"><div style="width:${Math.min(100, total / 4)}%"></div></div>
          <div>${bytes} bytes ${preamble ? 'take ' + ms(duration) : 'will not transmit'}. Total ${ms(total)} \u00b7 <b>${total > 400 ? 'over budget' : ms(400 - total) + ' left'}</b></div>
          <div>${slot}</div>
          <div class="fh-note">Count the whole LoRa packet, including the 5-byte FHSS tag for routed packets up to 250 bytes, 2-byte MeshCore header, path, any 4-byte scope and payload. The payload itself is capped at 184 bytes. At ${khz(p.syncBwHz)} kHz and SF${p.syncSf} a 10-byte sync request takes ${ms(airtime(p, 10, true))} and a 16-byte reply takes ${ms(airtime(p, 16, true))}.</div>
          <div>${measured === null ? 'Using nominal bandwidth as an estimate. Enter a measured 20 dB width to refine this check.' : 'Using the measured 20 dB width.'}</div>
          <div class="fh-checks">
            ${metric('Data hops only', s.dataCount + ' / ' + s.minimum + ' minimum')}
            ${metric('Min. data spacing', khz(s.minStep) + ' / ' + khz(s.separation) + ' kHz required')}
            ${metric('20 dB width', khz(s.width) + ' / 500 kHz max')}
            ${s.powerMW ? metric('Peak conducted power before antenna adjustment', s.powerMW === 1000 ? '1 W' : '250 mW') : ''}
          </div>
          ${warning}
          <div class="fh-note">Checks exclude sync from the hop count. Verify sync authorization, actual emissions and traffic distribution separately.</div>`;
      } catch (err) { out.textContent = err.message; }
    }

    const ordered = () => plan[$('#fh-sort').value];
    function select(index) {
      const row = ordered()[(index + p.count) % p.count];
      slider.value = ordered().indexOf(row);
      $('#fh-point').textContent = `Slot ${row.slot} \u00b7 ${time(row.start)} s \u00b7 Ch ${row.channel}${row.sync ? ' (sync)' : ''} \u00b7 ${mhz(row.hz)} MHz`;
      root.querySelectorAll('.fh-picked').forEach(node => node.classList.remove('fh-picked'));
      root.querySelectorAll(`[data-slot="${row.slot}"]`).forEach(node => node.classList.add('fh-picked'));
    }

    function graph() {
      const x = slot => 84 + 616 * slot / (p.count - 1);
      const y = hz => 18 + 186 * (1 - (hz - p.lowKHz * 1000) / p.span);
      const byFrequency = $('#fh-sort').value === 'channels';
      const unit = byFrequency ? 'Channel' : 'Slot';
      const coords = ordered().map((r, i) => `${x(i)},${y(r.hz)}`);
      const exclusions = bands.map(b => {
        const top = Math.max(18, y(b.hz + b.bwHz / 2)), bottom = Math.min(204, y(b.hz - b.bwHz / 2));
        if (top >= bottom) return '';
        return `<rect class="fh-excluded" x="84" width="616" y="${top}" height="${Math.max(1, bottom - top)}"><title>Reserved ${mhz(b.hz)} MHz / ${khz(b.bwHz)} kHz</title></rect>`;
      });
      const ticks = [0, 0.25, 0.5, 0.75, 1].map(f => {
        const hz = p.lowKHz * 1000 + f * p.span;
        return `<line x1="84" y1="${y(hz)}" x2="700" y2="${y(hz)}"/>
          <text x="75" y="${y(hz) + 5}" text-anchor="end">${Number((hz / 1e6).toFixed(4))}</text>`;
      });
      const points = ordered().map((r,i) => `<circle data-slot="${r.slot}" class="${r.sync ? 'fh-sync' : ''}" cx="${x(i)}" cy="${y(r.hz)}" r="${r.sync ? 6 : 3.3}"><title>Slot ${r.slot} \u00b7 Ch ${r.channel} \u00b7 ${mhz(r.hz)} MHz</title></circle>`);
      chart.innerHTML = `<svg viewBox="0 0 720 244" role="img" aria-label="Center frequency in MHz by ${unit.toLowerCase()}. Orange marks the sync slot.">
        ${ticks.join('')}${exclusions.join('')}<polyline points="${coords.join(' ')}"/>${points.join('')}
        <text x="84" y="230">${unit} 0</text><text x="392" y="230" text-anchor="middle">${byFrequency ? "Frequency order" : "400 ms / slot"}</text>
        <text x="700" y="230" text-anchor="end">${unit} ${p.count - 1}</text></svg>`;
    }

    function rows() {
      $('tbody').innerHTML = plan[$('#fh-sort').value].map(row =>
        `<tr data-slot="${row.slot}" class="${row.sync ? 'fh-sync' : ''}">
          <td><button aria-label="Inspect slot ${row.slot}">${row.slot}</button></td><td>${time(row.start)}</td>
          <td>${row.channel}${row.sync ? ' \u00b7 Sync' : ''}</td><td>${mhz(row.hz)}</td>
          <td>${khz(row.bwHz)}</td><td>${row.sf}</td><td>${khz(row.step)}</td><td class="${row.gap < 0 ? 'fh-negative' : ''}">${khz(row.gap)}</td></tr>`).join('');
      select(+slider.value);
    }

    function showPlan(input, result, extended = false) {
      const startHz = centerHz(input, input.sync);
      p = result;
      plan = schedule(p);
      // Break at field boundaries without adding whitespace to copied text.
      const text = fitted.firstElementChild;
      text.replaceChildren();
      p.command.split(',').forEach((field, i) => {
        if (i) text.append(',', document.createElement('wbr'));
        text.append(field);
      });
      fitted.hidden = false;
      $('#fh-explain').hidden = false;
      const list = $('#fh-explain dl');
      list.replaceChildren();
      for (const [value, label, description] of explainPlan(p, plan)) {
        const term = document.createElement('dt'), code = document.createElement('code');
        code.textContent = value;
        term.append(code, ' ', label);
        const definition = document.createElement('dd');
        definition.textContent = description;
        list.append(term, definition);
      }
      const grid = $('#fh-grid');
      grid.hidden = !p.skip && !p.paired && !p.syncKHz;
      grid.textContent = 'Requires grid support on every radio. ' +
        (p.skip ? 'Skip ' + (p.skips.length > 1 ? 'positions ' : 'position ') + p.skips.join(', ') + ' of ' + p.bins + ' (zero-based). ' : '') +
        (p.paired ? 'Sync uses two grid positions in one slot.' : p.syncKHz ? 'Sync center pinned by the command.' : '');
      showReservations(plan);
      const range = plan.min === plan.max ? khz(plan.min) : khz(plan.min) + '-' + khz(plan.max);
      const sync = plan.channels[p.sync];
      const summary = $('#fh-summary');
      summary.classList.toggle('fh-warn', startHz !== sync.hz);
      if (bands.length) {
        summary.textContent = (p === input ? 'The starting plan already clears all reservations. ' :
          (extended ? 'Extended search found a clear plan at ' : 'Found a clear plan at ') + p.lowKHz / 1000 + '-' + p.highKHz / 1000 + ' MHz with spacing seed ' + p.spacing + '. ') +
          (sync.hz === startHz ? 'Sync frequency unchanged.' : 'Sync moved from ' + mhz(startHz) + ' to ' + mhz(sync.hz) + ' MHz.') +
          (p === input ? '' : ' Apply the new command to every radio.');
      }
      $('#fh-stats').innerHTML = metric('Channels', p.count) + metric('Spacing \u00b7 kHz', range)
        + metric('Sync \u00b7 MHz', mhz(sync.hz)) + metric('Data / sync chirps', p.preamble + ' / 32');
      $('#fh-cycle').textContent = time(p.count * slotMs) + ' s cycle \u00b7 Sync in slot ' + sync.slot;
      $('#fh-radio').textContent = `Data ${khz(p.bwHz)} kHz SF${p.sf} \u00b7 Sync ${khz(p.syncBwHz)} kHz SF${p.syncSf} \u00b7 CR 4/${p.cr} \u00b7 Order ${p.seed} \u00b7 Spacing seed ${p.spacing} \u00b7 Network ${p.network} / Plan tag ${plan.tag.toString(16).padStart(8, '0').toUpperCase()}`;
      if (sync.hz === 910525000 && (p.syncSf !== 7 || p.syncBwHz !== 62500 || p.cr !== 5))
        $('#fh-radio').textContent += ' Stock USA sync needs 62.5 kHz, SF7 and CR 4/5.';
      slider.max = p.count - 1;
      slider.value = ordered().indexOf(sync);
      graph();
      rows();
      report();
      $('#fh-output').hidden = false;
      $('#fh-copy').disabled = false;
      $('#fh-csv').disabled = false;
    }

    function hidePlan() {
      p = plan = null;
      fitted.firstElementChild.replaceChildren();
      fitted.hidden = true;
      $('#fh-explain').hidden = true;
      $('#fh-grid').hidden = true;
      showReservations(null);
      $('#fh-output').hidden = true;
      $('#fh-copy').disabled = true;
      $('#fh-csv').disabled = true;
    }

    function discardSearch() {
      if (search) clearTimeout(search.timer);
      search = null;
      $('#fh-extended').hidden = true;
      $('#fh-summary').textContent = '';
    }

    function searchError(err) {
      discardSearch();
      hidePlan();
      $('#fh-error').textContent = err.message;
    }

    function pauseSearch() {
      clearTimeout(search.timer);
      $('#fh-summary').textContent = 'Search paused. No clear plan found yet.';
      $('#fh-progress').textContent = search.trials.toLocaleString() + ' extra trials';
      $('#fh-stop').hidden = true;
      $('#fh-more').hidden = false;
    }

    function extendSearch() {
      const job = search;
      $('#fh-summary').textContent = 'Searching more band edges and spacing seeds...';
      $('#fh-extended').hidden = false;
      $('#fh-stop').hidden = false;
      $('#fh-more').hidden = true;
      function progress() {
        $('#fh-progress').textContent = job.trials.toLocaleString() + ' extra trials';
      }
      progress();
      let updateAt = 0;
      function advance() {
        if (job !== search || !root.isConnected) return;
        try {
          // Release the browser thread between slices for edits and Stop.
          const until = performance.now() + 8;
          while (performance.now() < until) {
            const result = job.iterator.next();
            if (result.done) {
              discardSearch();
              showPlan(job.input, result.value, true);
              return;
            }
            job.trials = result.value;
          }
          if (performance.now() >= updateAt) {
            progress();
            updateAt = performance.now() + 100;
          }
          job.timer = setTimeout(advance, 0);
        } catch (err) { searchError(err); }
      }
      job.timer = setTimeout(advance, 0);
    }

    $('#fh-stop').onclick = pauseSearch;
    $('#fh-more').onclick = extendSearch;

    function refresh() {
      discardSearch();
      $('#fh-error').textContent = '';
      $('#fh-summary').classList.remove('fh-warn');
      $('#fh-lock-hz').textContent = '';
      $('#fh-lock').disabled = false;
      $('#fh-copy').textContent = 'Copy command';
      try {
        check(!meterError, meterError);
        const input = parsePlan(command.value);
        $('#fh-sf').value = input.sf;
        $('#fh-sync-sf').value = input.syncSf;
        $('#fh-low-sf').hidden = input.sf >= 7 && input.syncSf >= 7;
        $('#fh-network').value = input.network;
        if (input.syncKHz) {
          $('#fh-lock').checked = true;
          $('#fh-lock').disabled = true;
        }
        const startHz = centerHz(input, input.sync);
        $('#fh-lock-hz').textContent = 'at ' + mhz(startHz) + ' MHz';
        const guard = $('#fh-guard').value.trim();
        check(!bands.length || /^\d+(\.\d{1,3})?$/.test(guard), 'Enter an extra gap in kHz with up to three decimal places.');
        const iterator = searchReservations(input, bands, Math.round(+guard * 1000), $('#fh-lock').checked, $('#fh-skip').checked);
        const result = iterator.next();
        if (result.done) return showPlan(input, result.value);
        hidePlan();
        search = {input, iterator, trials: 0};
        extendSearch();
      } catch (err) { searchError(err); }
    }

    command.oninput = refresh;
    $('#fh-sf').onchange = $('#fh-sync-sf').onchange = () => {
      try {
        command.value = withSpreadingFactor(command.value, $('#fh-sf').value, $('#fh-sync-sf').value);
        refresh();
      } catch (error) { searchError(error); }
    };
    $('#fh-network').oninput = () => {
      try {
        const id = integer($('#fh-network').value, 0, 0xffffffff, 'Network ID');
        const input = parsePlan(command.value);
        command.value = input.command.replace(/^set fhss [^,]+/, 'set fhss ' + countField(input.count, input.skips, id));
        refresh();
      } catch (error) { searchError(error); }
    };
    root.querySelectorAll('[data-example]').forEach(button => {
      button.onclick = () => {
        command.value = 'set fhss ' + presets[button.dataset.example];
        $('#fh-lock').checked = presets[button.dataset.example] === usaPlan;
        refresh();
      };
    });
    $('#fh-copy').onclick = async () => {
      try {
        await navigator.clipboard.writeText(p.command);
        $('#fh-copy').textContent = 'Copied';
      } catch {
        const selection = window.getSelection(), range = document.createRange();
        range.selectNodeContents(fitted.firstElementChild);
        selection.removeAllRanges();
        selection.addRange(range);
        $('#fh-copy').textContent = 'Copy selected text';
      }
    };
    $('#fh-us').oninput = report;
    $('#fh-sort').onchange = () => {
      const slot = +$('tbody .fh-picked').dataset.slot;
      slider.value = ordered().indexOf(plan.slots[slot]);
      graph();
      rows();
    };
    $('#fh-prev').onclick = () => select(+slider.value - 1);
    $('#fh-next').onclick = () => select(+slider.value + 1);
    slider.oninput = () => select(+slider.value);
    chart.onclick = event => {
      const fraction = ((event.clientX - chart.getBoundingClientRect().left) / chart.clientWidth * 720 - 84) / 616;
      select(Math.round(Math.min(1, Math.max(0, fraction)) * (p.count - 1)));
    };
    $('tbody').onclick = event => {
      const tr = event.target.closest('tr');
      if (tr) select(ordered().indexOf(plan.slots[+tr.dataset.slot]));
    };
    $('#fh-csv').onclick = () => {
      const lines = plan[$('#fh-sort').value].map(r => [r.slot, r.start, r.channel, r.hz, r.step, r.gap, r.sync ? 'sync' : 'data', r.bwHz, r.sf].join(','));
      lines.unshift('slot,start_ms,channel,frequency_hz,spacing_hz,gap_hz,role,bandwidth_hz,sf');
      download(lines.join('\r\n') + '\r\n', 'text/csv', 'fhss-' + plan.tag.toString(16) + '.csv');
    };
    function download(content, type, name) {
      const a = document.createElement('a');
      a.href = URL.createObjectURL(new Blob([content], {type}));
      a.download = name;
      a.click();
      setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    }
    function loadLink() {
      if (!location.hash.startsWith('#fhss=')) return;
      try { restore(decodeURIComponent(location.hash.slice(6))); }
      catch (err) {
        $('#fh-config').open = true;
        message.textContent = 'Could not load link. ' + err.message;
      }
    }
    refresh();
    loadLink();
    window.addEventListener('hashchange', function changed() {
      if (root.isConnected) loadLink();
      else window.removeEventListener('hashchange', changed);
    });
  }
})();
