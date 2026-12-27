// Mirror HopPlan and FrequencyHopping in src/FrequencyHopping.h.
// test_fhss_planner.js compares this implementation to the firmware.
(function () {
  'use strict';

  const defaultPlan = '64,1,902,928,125,7,5';
  const slotMs = 400;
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

  function parsePlan(input) {
    let csv = input.trim().replace(/^>\s*/, '').replace(/^set fhss /, '');
    csv = csv.replace(/\s+(off|leader|auto|follow)(\s.*)?$/, '');
    if (csv === 'default') csv = defaultPlan;
    const fields = csv.split(',');
    check(fields.length >= 6 && fields.length <= 11, 'Enter a plan ending in lowMHz,highMHz,bwKHz,sf,cr[,preamble].');
    const count = integer(fields.shift(), 2, 128, 'Channel count');
    // A final 8 may be either CR or preamble. A supported bandwidth never
    // looks like an integer SF from 5 to 12.
    let preamble = 32;
    if (fields.length > 5 && /^\d+$/.test(fields.at(-3)) && +fields.at(-3) >= 5 && +fields.at(-3) <= 12) {
      const last = fields.pop();
      if (!['auto', '0', 'default'].includes(last)) preamble = integer(last, 8, 65528, 'Preamble');
    }
    const [low, high, bw, spreading, coding] = fields.splice(-5);
    const lowKHz = scaled(low), highKHz = scaled(high), bwHz = scaled(bw);
    check(lowKHz >= 137000 && highKHz <= 2500000 && lowKHz < highKHz, 'Use increasing band edges within 137-2500 MHz.');
    check(bandwidths.some(k => Math.abs(Math.fround(Math.fround(bwHz / 1000) - Math.fround(k))) < Math.fround(0.01)),
      'Unsupported LoRa bandwidth. Check the bandwidth and the order of the last fields.');
    const sf = integer(spreading, 5, 12, 'SF'), cr = integer(coding, 4, 8, 'CR');
    check(fields.length <= 4, 'Use at most two seeds, a sync channel and an overlap flag before the band edges.');
    const option = (i, fallback, max, name) => !fields[i] || fields[i] === 'default'
      ? fallback : integer(fields[i], 0, max, name);
    const seed = option(0, 1, 0xffffffff, 'Order seed');
    const spacing = option(1, 0, 0xffffffff, 'Spacing seed');
    const sync = option(2, 0, count - 1, 'Sync channel');
    const overlap = option(3, 0, 1, 'Overlap');
    const span = (highKHz - lowKHz) * 1000;
    const margin = Math.ceil(bwHz / 2);
    const dense = count * bwHz > span;
    check(!dense || overlap, 'These channels overlap. Widen the band, reduce the count or explicitly enable overlap.');
    check(!dense || span - 2 * margin >= count - 1, 'The band has too little room for distinct channel centers.');
    const width = Math.floor(dense ? (span - 2 * margin) / (count - 1) : span / count);
    const limit = Math.max(0, Math.floor((width - 1000 - (overlap ? 0 : bwHz)) / 2000));
    check(!spacing || limit, 'No room for randomized spacing. Use spacing seed 0 or widen the band.');
    const symbolUs = 1e6 * 2 ** sf / bwHz;
    const blocks = Math.ceil((510 - sf + (sf <= 6 ? 9 : 11)) / (sf - (symbolUs >= 16000 ? 2 : 0)));
    check((preamble + (sf <= 6 ? 6.25 : 4.25) + 8 + 8 * blocks) * symbolUs * 4 <= 0xffffffff,
      'This preamble and modulation exceed the firmware airtime limit.');
    return { count, seed, spacing, sync, overlap, lowKHz, highKHz, bwHz, sf, cr, preamble,
      span, margin, dense, limit, command: 'set fhss ' + csv };
  }

  function centerHz(p, i) {
    const steps = p.count - 1;
    const center = p.lowKHz * 1000 + (p.dense
      ? p.margin + Math.round((p.span - 2 * p.margin) * i / steps)
      : Math.round(p.span * (2 * i + 1) / (2 * p.count)));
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
      channels.push({ channel: i, hz, step, gap: i ? step - p.bwHz : null, sync: i === p.sync });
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
    const words = [p.seed, p.spacing, p.lowKHz, p.highKHz, p.bwHz, p.count, p.sf, p.cr];
    if (p.sync || p.overlap) words.push(p.sync | (p.overlap << 7));
    if (p.preamble !== 32) words.push(0x10000 | p.preamble);
    const tag = words.reduce((h, word) => Math.imul(h ^ word, 16777619) >>> 0, 2166136261);
    const steps = channels.slice(1).map(row => row.step);
    return { slots, channels, tag, min: Math.min(...steps), max: Math.max(...steps) };
  }

  // Explicit header and CRC. Use the packet duration, excluding driver timeouts.
  function airtime(p, bytes) {
    const symbolMs = 1000 * 2 ** p.sf / p.bwHz;
    const de = symbolMs >= 16 || (p.lowKHz > 1000000 && p.sf > 10) ? 1 : 0;
    const coded = Math.floor((2 * bytes + (p.sf <= 6 ? 8 : 10) - 2 * de) / (p.sf - 2 * de));
    return (p.preamble + (p.sf <= 6 ? 6.25 : 4.25) + 8 + coded * p.cr) * symbolMs;
  }

  // US 902-928 MHz FHSS only, 47 CFR 15.247(a)(1)(i).
  function screen(p, plan, measured, repeats, used) {
    if (p.lowKHz < 902000 || p.highKHz > 928000) return null;
    const width = measured === null ? p.bwHz : measured * 1000;
    check(Number.isFinite(width) && width > 0, 'Enter a positive measured bandwidth or leave it blank.');
    check(Number.isInteger(repeats) && repeats >= 1, 'Enter at least one transmission per frequency.');
    check(Number.isFinite(used) && used >= 0 && used <= 400, 'Other airtime must be between 0 and 400 ms.');
    const [minimum, seconds] = width < 250000 ? [50, 20] : [25, 10];
    const separation = Math.max(25000, width);
    const flags = [];
    if (width > 500000) flags.push('The 20 dB width exceeds 500 kHz.');
    if (p.count < minimum) flags.push('Too few hopping frequencies. This width requires at least ' + minimum + '.');
    if (plan.min < separation) flags.push('Minimum spacing is below the required ' + separation / 1000 + ' kHz.');
    if (plan.channels[0].hz - width / 2 < 902e6 || plan.channels.at(-1).hz + width / 2 > 928e6)
      flags.push('Estimated signal extends outside 902-928 MHz.');
    let max = 255;
    while (max >= 2 && airtime(p, max) * repeats + used > 400) max--;
    if (max < 2) max = 0;
    return { width, minimum, seconds, separation, flags, max };
  }

  if (typeof module !== 'undefined' && module.exports) {
    module.exports = {parsePlan, schedule, airtime, screen};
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
    const presets = ['50,122525,902,928,125,7,5', defaultPlan, '50,122525,42,7,0,902,928,125,7,5,48'];
    root.innerHTML = `
      <section>
        <div class="fh-head"><label for="fh-command">MeshCore command</label><button id="fh-copy">Copy command</button></div>
        <input id="fh-command" spellcheck="false" autocapitalize="none" autocomplete="off" value="set fhss ${presets[0]}">
        <div class="fh-actions"><button data-example="0">Mercerwood \u00b7 50</button><button data-example="1">Default \u00b7 64</button>
          <button data-example="2">Varied spacing \u00b7 48 symbols</button></div>
        <div class="fh-note">After the channel count and any options, enter low MHz, high MHz, bandwidth kHz, SF, CR and optional preamble.</div>
        <div id="fh-error" role="alert"></div>
      </section>
      <div id="fh-output">
        <div id="fh-stats"></div>
        <section>
          <div class="fh-head"><strong>Hop order</strong><span class="fh-note" id="fh-cycle"></span></div>
          <div id="fh-chart"></div>
          <div class="fh-head"><button id="fh-prev" aria-label="Previous slot">&larr;</button><output id="fh-point"></output>
            <button id="fh-next" aria-label="Next slot">&rarr;</button></div>
          <input type="range" id="fh-slide" aria-label="Inspect slot" min="0" value="0">
          <div class="fh-note" id="fh-radio"></div>
        </section>
        <section>
          <div class="fh-head"><strong>FCC screening</strong><a href="https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.247">47 CFR &sect;15.247</a></div>
          <div id="fh-us">
            <div class="fh-inputs">
              <label>20 dB width (kHz)<input id="fh-width" type="number" min="0" step="any" placeholder="Use nominal"></label>
              <label>TX per frequency<input id="fh-tx" type="number" min="1" value="1"></label>
              <label>Other airtime (ms)<input id="fh-used" type="number" min="0" max="400" step="any" value="0"></label>
              <label>Packet (bytes)<input id="fh-bytes" type="number" min="2" max="255" value="37"></label>
            </div>
            <div class="fh-note">Count equal-sized packets from one transmitter on one frequency within the window below. Add other transmissions, including retries and timing traffic, in milliseconds.</div>
          </div>
          <div id="fh-report" aria-live="polite"></div>
          <div class="fh-note">Engineering estimate only. Check actual RF bandwidth, synchronized operation, power, antenna gain, emissions and equipment authorization separately.</div>
        </section>
        <section>
          <div class="fh-head"><strong>Frequency list</strong>
            <div class="fh-actions"><select id="fh-sort" aria-label="Row order"><option value="slots">Hop order</option><option value="channels">Frequency order</option></select>
            <button id="fh-csv">Save CSV</button></div></div>
          <div class="fh-note">Spacing and gap use the next lower frequency. A negative gap indicates overlap.</div>
          <div class="fh-scroll"><table aria-label="Hop plan"><thead><tr><th>Slot</th><th>Start (s)</th><th>Channel</th><th>MHz</th><th>Spacing (kHz)</th><th>Gap (kHz)</th></tr></thead>
          <tbody></tbody></table></div>
        </section>
      </div>`;
    const command = $('#fh-command'), slider = $('#fh-slide'), chart = $('#fh-chart');
    const mhz = hz => (hz / 1e6).toFixed(6);
    const khz = hz => hz == null ? '-' : String(hz / 1000);
    const time = ms => (ms / 1000).toFixed(1);
    const ms = duration => Number(duration.toFixed(3)) + ' ms';
    const metric = (name, value) => `<div><small>${name}</small><strong>${value}</strong></div>`;
    let p, plan;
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
        const s = screen(p, plan, measured, repeats, used);
        const bytes = integer($('#fh-bytes').value, 2, 255, 'On-air packet size');
        const duration = airtime(p, bytes), total = duration * repeats + used;
        const warning = s.flags.length ? `<div class="fh-warn">${s.flags.join(' ')}</div>`
          : '<div>Configured count, spacing and width meet the screening thresholds.</div>';
        out.innerHTML = `
          <div class="fh-budget">
            <strong>${s.max ? 'Up to ' + s.max + ' bytes per packet' : 'No packet fits'}</strong>
            <span>400 ms per frequency in ${s.seconds} s</span>
          </div>
          <div class="fh-meter${total > 400 ? ' fh-over' : ''}"><div style="width:${Math.min(100, total / 4)}%"></div></div>
          <div>${bytes} bytes take ${ms(duration)}. Total ${ms(total)} \u00b7 <b>${total > 400 ? 'over budget' : ms(400 - total) + ' left'}</b></div>
          <div class="fh-note">Count the whole LoRa packet, including the 2-byte MeshCore header, path, any 4-byte scope and payload. The payload itself is capped at 184 bytes. A 10-byte sync request takes ${ms(airtime(p, 10))} and a 16-byte reply takes ${ms(airtime(p, 16))}.</div>
          <div>${measured === null ? 'Using nominal bandwidth as an estimate. Enter a measured 20 dB width to refine this check.' : 'Using the measured 20 dB width.'}</div>
          <div class="fh-checks">
            ${metric('Channels incl. sync', p.count + ' / ' + s.minimum + ' minimum')}
            ${metric('Min. spacing', khz(plan.min) + ' / ' + khz(s.separation) + ' kHz required')}
            ${metric('20 dB width', khz(s.width) + ' / 500 kHz max')}
          </div>
          ${warning}
          <div class="fh-note">Checks cover configured frequencies, spacing, width and airtime only. Traffic distribution is outside this estimate.</div>`;
      } catch (err) { out.textContent = err.message; }
    }

    function select(slot) {
      const row = plan.slots[(slot + p.count) % p.count];
      slider.value = row.slot;
      $('#fh-point').textContent = `Slot ${row.slot} \u00b7 ${time(row.start)} s \u00b7 Ch ${row.channel}${row.sync ? ' (sync)' : ''} \u00b7 ${mhz(row.hz)} MHz`;
      root.querySelectorAll('.fh-picked').forEach(node => node.classList.remove('fh-picked'));
      root.querySelectorAll(`[data-slot="${row.slot}"]`).forEach(node => node.classList.add('fh-picked'));
    }

    function graph() {
      const x = slot => 84 + 616 * slot / (p.count - 1);
      const y = hz => 18 + 186 * (1 - (hz - p.lowKHz * 1000) / p.span);
      const coords = plan.slots.map(r => `${x(r.slot)},${y(r.hz)}`);
      const ticks = [0, 0.25, 0.5, 0.75, 1].map(f => {
        const hz = p.lowKHz * 1000 + f * p.span;
        return `<line x1="84" y1="${y(hz)}" x2="700" y2="${y(hz)}"/>
          <text x="75" y="${y(hz) + 5}" text-anchor="end">${Number((hz / 1e6).toFixed(4))}</text>`;
      });
      const points = plan.slots.map(r => `<circle data-slot="${r.slot}" class="${r.sync ? 'fh-sync' : ''}" cx="${x(r.slot)}" cy="${y(r.hz)}" r="${r.sync ? 6 : 3.3}"><title>Slot ${r.slot} \u00b7 Ch ${r.channel} \u00b7 ${mhz(r.hz)} MHz</title></circle>`);
      chart.innerHTML = `<svg viewBox="0 0 720 244" role="img" aria-label="Center frequency in MHz by slot. Orange marks the sync slot.">
        ${ticks.join('')}<polyline points="${coords.join(' ')}"/>${points.join('')}
        <text x="84" y="230">Slot 0</text><text x="392" y="230" text-anchor="middle">400 ms / slot</text>
        <text x="700" y="230" text-anchor="end">Slot ${p.count - 1}</text></svg>`;
    }

    function rows() {
      $('tbody').innerHTML = plan[$('#fh-sort').value].map(row =>
        `<tr data-slot="${row.slot}" class="${row.sync ? 'fh-sync' : ''}">
          <td><button aria-label="Inspect slot ${row.slot}">${row.slot}</button></td><td>${time(row.start)}</td>
          <td>${row.channel}${row.sync ? ' \u00b7 Sync' : ''}</td><td>${mhz(row.hz)}</td>
          <td>${khz(row.step)}</td><td class="${row.gap < 0 ? 'fh-negative' : ''}">${khz(row.gap)}</td></tr>`).join('');
      select(+slider.value);
    }

    function refresh() {
      $('#fh-error').textContent = '';
      $('#fh-copy').textContent = 'Copy command';
      try {
        p = parsePlan(command.value);
        plan = schedule(p);
        const range = plan.min === plan.max ? khz(plan.min) : khz(plan.min) + '-' + khz(plan.max);
        const sync = plan.channels[p.sync];
        $('#fh-stats').innerHTML = metric('Channels', p.count) + metric('Spacing \u00b7 kHz', range)
          + metric('Sync \u00b7 MHz', mhz(sync.hz)) + metric('Preamble', p.preamble + ' symbols');
        $('#fh-cycle').textContent = time(p.count * slotMs) + ' s cycle \u00b7 Sync in slot ' + sync.slot;
        $('#fh-radio').textContent = `${khz(p.bwHz)} kHz \u00b7 SF${p.sf} \u00b7 CR 4/${p.cr} \u00b7 Order ${p.seed} \u00b7 Spacing seed ${p.spacing} \u00b7 Plan tag ${plan.tag.toString(16).padStart(8, '0').toUpperCase()}`;
        slider.max = p.count - 1;
        slider.value = sync.slot;
        graph();
        rows();
        report();
        $('#fh-output').hidden = false;
        $('#fh-copy').disabled = false;
      } catch (err) {
        $('#fh-error').textContent = err.message;
        $('#fh-output').hidden = true;
        $('#fh-copy').disabled = true;
      }
    }

    command.oninput = refresh;
    root.querySelectorAll('[data-example]').forEach(button => {
      button.onclick = () => {
        command.value = 'set fhss ' + presets[button.dataset.example];
        refresh();
      };
    });
    $('#fh-copy').onclick = async () => {
      try {
        await navigator.clipboard.writeText(p.command);
        $('#fh-copy').textContent = 'Copied';
      } catch {
        command.value = p.command;
        command.select();
        $('#fh-copy').textContent = 'Copy selected text';
      }
    };
    $('#fh-us').oninput = report;
    $('#fh-sort').onchange = rows;
    $('#fh-prev').onclick = () => select(+slider.value - 1);
    $('#fh-next').onclick = () => select(+slider.value + 1);
    slider.oninput = () => select(+slider.value);
    chart.onclick = event => {
      const fraction = ((event.clientX - chart.getBoundingClientRect().left) / chart.clientWidth * 720 - 84) / 616;
      select(Math.round(Math.min(1, Math.max(0, fraction)) * (p.count - 1)));
    };
    $('tbody').onclick = event => {
      const tr = event.target.closest('tr');
      if (tr) select(+tr.dataset.slot);
    };
    $('#fh-csv').onclick = () => {
      const lines = plan[$('#fh-sort').value].map(r => [r.slot, r.start, r.channel, r.hz, r.step, r.gap, r.sync ? 'sync' : 'data'].join(','));
      lines.unshift('slot,start_ms,channel,frequency_hz,spacing_hz,gap_hz,role');
      const a = document.createElement('a');
      a.href = URL.createObjectURL(new Blob([lines.join('\r\n') + '\r\n'], {type: 'text/csv'}));
      a.download = 'fhss-' + plan.tag.toString(16) + '.csv';
      a.click();
      setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    };
    refresh();
  }
})();
