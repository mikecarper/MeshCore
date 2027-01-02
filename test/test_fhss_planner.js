'use strict';

const { test } = require('node:test');
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { mkdtempSync, rmSync } = require('node:fs');
const { tmpdir } = require('node:os');
const { join } = require('node:path');
const { saveConfig, readConfig, parsePlan, withSpreadingFactor, explainPlan, schedule, airtime, dataPacket, slotCapacity, screen, reservation, parseReservations,
  northAmerica, gapHz, nearest, fitReservations, searchReservations, noiseExample,
  meshtastic, repeaters, powerMeters } = require('../docs/_javascript/fhss_planner');

const base = '50,122525,902,928,125,7,5';
const mixed = '51,122525,0,25,0,904.8,925.2,125/500,7,5';
const us50 = '51,122525,0,25,0,904.925,925.325,125/500,7,5';
const fullBand = '51,122525,0,25,0,902,928,125/500,7,5';
const crowded = Array.from({length: 60}, (_, i) =>
  (902.1 + 0.4 * i + (i >= 30 ? 1.6 : 0)).toFixed(3) + '/' + [6.25,12.5,25,62.5][i % 4]);
const varied = '910/125,921/125,920/62.5,914/62.5';
const examples = [false, true].flatMap(wide => [[125,50], [250,25], [250,50], [62.5,50]].map(
  ([bw,hops]) => ({wide, bw, hops, ...noiseExample(wide, bw, hops)})));
const clustered = [905.4125,905.6625,907.4125,907.825,908.575,914.025,914.325,915.6125,
  919.8,919.9875,920.3,920.9].flatMap(base => Array.from({length: 5}, (_, i) =>
    reservation((base + i * 0.0125).toFixed(4), 12.5)));

function extendedFit(locked) {
  const iterator = searchReservations(parsePlan(fullBand), clustered, 25000, locked, false);
  assert.deepEqual(iterator.next(), {done: false, value: 0});
  let previous = 0;
  for (let i = 0; i < 500; i++) {
    const trial = iterator.next();
    if (trial.done) return trial.value;
    assert.ok(trial.value > previous);
    previous = trial.value;
  }
  assert.fail('No extended search result in 500 batches');
}

test('each slot, frequency, sync slot and tag match the embedded implementation', t => {
  const dir = mkdtempSync(join(tmpdir(), 'meshcore-fhss-'));
  t.after(() => rmSync(dir, {recursive: true, force: true}));
  const exe = join(dir, 'plan');
  execFileSync('g++', ['-std=c++17', '-I', join(__dirname, '../src'), '-x', 'c++', '-', '-o', exe], {
    input: `
#include <FrequencyHopping.h>
#include <iostream>
int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    mesh::HopPlan plan;
    if (!mesh::HopPlan::parse(argv[i], plan)) return i;
    mesh::FrequencyHopping hop;
    hop.start(plan, mesh::FrequencyHopping::Mode::Auto, 0);
    std::cout << plan.tag() << ' ' << unsigned(hop.syncSlot()) << ' '
              << plan.preambleSymbols(false) << ' ' << plan.preambleSymbols(true);
    for (unsigned slot = 0; slot < plan.count; ++slot)
      std::cout << ' ' << hop.frequencyHz(slot);
    std::cout << std::endl;
  }
}`
  });
  const fitted = [
    extendedFit(false), extendedFit(true),
    fitReservations(parsePlan(mixed), [northAmerica[0]], 25000, true),
    fitReservations(parsePlan(mixed + ',48'), northAmerica),
    fitReservations(parsePlan(fullBand), parseReservations(crowded.join('\n'))),
    fitReservations(parsePlan('default'), parseReservations(varied), 25000, true)
  ];
  const inputs = [base, base + ',48', base + ',auto', '64,902,928,125,7,5', mixed, us50,
    '51,122525,0,16,0,902.275,927.775,250/62.5,5/7,5',
    '26,902,928,250/62.5,5/7,5,32', '26,902,928,500,5,5,auto',
    '26,902,928,500,6,5', '8,902,928,1625,5,5',
    '51,902,928,125,6/7,5', '51,902,928,125,12/10,8,48', '51,902,928,125,7/7,5',
    '51:18@42,122525,0,16,0,905.575,921.175,125/62.5,5/7,5,32',
    ...examples.map(example => example.command.slice('set fhss '.length)),
    '51:18:25@42,122525,0,16,0,905.575,921.475,125/62.5,7,5',
    '51:1:2:3:4:5:6:7:8@4294967295,1,0,14+,0,902,928,125/500,7,5',
    '51:18:25@123,122525,0,16@910.525,0,905.575,921.475,125/62.5,7,5',
    '51:3,123,100,16,0,902,928,125,7,5', '26:2,1,0,14+,0,905.6,914,250/500,7,5',
    '26,1,0,16@910.525,0,905.6,913.4,250,7,5',
    ...fitted.map(p => p.command.slice('set fhss '.length)),
    mixed + ',48', mixed.replace('125/500', '125/125'), '51,122525,0,16,0,902.275,927.775,125/62.5,7,5',
    '50,,,7,902,928,125,7,8', '50,0,default,7,1,902,906,125,7,8,8',
    '128,4294967295,4294967295,127,1,902,908,125,7,5,65528',
    '33,17,987,0,1,902.123,926.725,203.125,8,6,16',
    '2,0,902,928,62.5,10,5,0', '51,,42,902,928,125,7,5,default'];
  const results = execFileSync(exe, inputs, {encoding:'utf8'}).trim().split('\n');
  for (const [i, input] of inputs.entries()) {
    const p = parsePlan(input), s = schedule(p);
    assert.deepEqual([s.tag, s.channels[p.sync].slot, p.preamble, 32, ...s.slots.map(row => row.hz)],
      results[i].split(' ').map(Number), input);
  }
});

test('CLI paste, legacy field positions and malformed plans', () => {
  const plan = parsePlan('> ' + base + ' follow locked slot=5 hz=907460000 radio2=off');
  assert.deepEqual(plan, parsePlan('set fhss ' + base));
  assert.equal(schedule(plan).tag, 0xd03cd472);
  assert.equal(schedule(plan).min, 520000);
  assert.equal(parsePlan('set fhss default').count, 64);
  assert.equal(parsePlan('50,902,928,125,7,8').cr, 8);
  for (const bad of [base + ',7', base + ',48,32', base + ',65529', base + ',',
    '50,902,906,125,7,5', '50,1,2,50,902,928,125,7,5', '50,902,928,7.8,12,5,65528',
    '50,4294967296,902,928,125,7,5', '50,902,928,125,7,5<script>']) {
    assert.throws(() => parsePlan(bad), Error, bad);
  }
});

test('estimate a burst separately from the per-frequency screen', () => {
  const p = parsePlan(us50);
  assert.equal(slotCapacity(airtime(p, 37)), 3);
  assert.equal(slotCapacity(184), 2);
  assert.equal(slotCapacity(184.1), 1);
  assert.equal(slotCapacity(airtime(p, 240)), 1);
  assert.equal(screen(p, schedule(p), null, 1, 0).max, 239);
});

test('SF5 and SF6 in the command and the selector preserve bandwidth, CR and preamble', () => {
  const narrow = us50.replace('125/500','62.5/500');
  for (const end of ['', ',8', ',32', ',auto']) {
    const input = narrow + end;
    const p = parsePlan(withSpreadingFactor(input,5));
    assert.equal(p.sf,5);
    assert.equal(p.cr,5);
    assert.equal(p.preamble,parsePlan(input).preamble);
    assert.equal(withSpreadingFactor(p.command,7),'set fhss ' + input);
  }
  const five = parsePlan(withSpreadingFactor(narrow,5));
  const six = parsePlan(withSpreadingFactor(narrow,6));
  assert.equal(airtime(five,255),287.36);
  assert.equal(dataPacket(five,255,true).preamble,32);
  assert.equal(airtime(six,255),487.68);
  assert.equal(dataPacket(six,255,true).preamble,0);
  assert.equal(screen(six,schedule(six),null,1,0,true).max,217);
});

test('fast data preambles scale independently of fixed-channel sync airtime', () => {
  const usa = parsePlan('usa');
  for (const [bw,sf,expected] of [[250,5,64],[500,5,128],[500,6,64],[250,6,32],[125,5,32],[125,12,32]]) {
    const cmd = '26,902,928,' + bw + '/62.5,' + sf + '/7,5';
    for (const suffix of ['', ',0', ',auto', ',default', ',8', ',32', ',96']) {
      const p = parsePlan(cmd + suffix);
      const symbols = +suffix.slice(1) || expected;
      assert.equal(p.preamble,symbols);
      assert.equal(airtime(p,16,true),airtime(usa,16,true));
      assert.equal(airtime(p,16,true,8),airtime(usa,16,true));
      assert.equal(schedule(p).tag,schedule(parsePlan(cmd + ',' + symbols)).tag);
      assert.match(explainPlan(p,schedule(p)).at(-1)[2], /Sync always uses 32 chirps/);
    }
  }
  const fast = parsePlan('26,902,928,250/62.5,5/7,5');
  assert.equal(dataPacket(fast,255,true).preamble,64);
  assert.notEqual(schedule(fast).tag,schedule(parsePlan(fast.command+',32')).tag);
});

test('independent data and sync SF survive parsing, editing, fitting and airtime checks', () => {
  const usa = parsePlan('usa');
  for (const sf of [5,6,8,10,12]) {
    const split = parsePlan(withSpreadingFactor('usa', sf));
    assert.equal(split.sf,sf);
    assert.equal(split.syncSf,7);
    assert.equal(airtime(split,16,true),airtime(usa,16,true));
    assert.equal(airtime(split,10,true),airtime(usa,10,true));
    const fitted = fitReservations(split,noiseExample(false).bands,25000,true);
    assert.ok(fitted.command.includes('125/62.5,'+sf+'/7,5'));
    const plan = schedule(fitted);
    assert.equal(plan.channels[fitted.sync].hz,910525000);
    for(const row of plan.slots) assert.equal(row.sf,row.sync ? 7 : sf);
    assert.notEqual(plan.tag,schedule(parsePlan(withSpreadingFactor(fitted.command,sf,8))).tag);
    assert.equal(withSpreadingFactor(split.command,7),usa.command);
  }
  for(const tail of ['',',8',',32',',default',',auto']) {
    const input = '51,902,928,125,12/10,8'+tail;
    assert.equal(withSpreadingFactor(input,6),'set fhss 51,902,928,125,6/10,8'+tail);
    assert.equal(withSpreadingFactor(input,8,7),'set fhss 51,902,928,125,8/7,8'+tail);
  }
  assert.equal(schedule(parsePlan(base.replace(',7,5',',7/7,5'))).tag,schedule(parsePlan(base)).tag);
  assert.equal(parsePlan('51,902,928,125/62.5,5/12,5,65528').preamble,65528);
  assert.throws(()=>parsePlan('51,902,928,62.5/125,12/5,5,65528'),/airtime limit/);
  for (const sf of ['8/0','4/7','8/4','8/13','/7','8/','8//7','8/7/6','8/7.0','256/7','8/263'])
    assert.throws(()=>parsePlan('51,902,928,125,'+sf+',5'));
});

test('command explanation follows fitted fields, defaults and optional settings', () => {
  const input = parsePlan(withSpreadingFactor('usa',6));
  const p = fitReservations(input,noiseExample(false).bands,25000,true);
  const fields = explainPlan(p,schedule(p));
  assert.deepEqual(fields.map(row=>row[0]), [...p.command.slice(9).split(','),'(omitted)']);
  assert.match(fields[0][2],/50 data hops.*18/);
  assert.match(fields[3][2],/910.525 MHz.*22/);
  assert.match(fields[7][2],/125 kHz.*62.5 kHz/);
  assert.match(fields[8][2],/SF6.*SF7/);
  assert.match(fields[9][2],/4\/5/);
  assert.match(fields[10][2],/32 chirps/);
  const simple = parsePlan('51,902,928,125,7,5,48');
  assert.deepEqual(explainPlan(simple,schedule(simple)).map(row=>row[0]),simple.command.slice(9).split(','));
  for (const wide of [true,false]) {
    const example = parsePlan(noiseExample(wide,250,50).command.replace('51:18','51:18@42'));
    const rows = explainPlan(example,schedule(example));
    assert.match(rows[0][2],/Network ID 42/);
    assert.match(rows[3][2],wide ? /\+ centers/ : /@ pins/);
  }
});

test('strict data uses the longest viable jumbo preamble only in a fresh slot', () => {
  const p = parsePlan(us50);
  const plan = schedule(p);
  assert.equal(dataPacket(p, 255, false).duration, 424.192);
  for (const [bytes, pre] of [[37,32],[239,32],[240,28],[246,23],[250,18],[255,8]]) {
    const tx = dataPacket(p, bytes, true);
    assert.equal(tx.preamble, pre);
    assert.ok(tx.duration <= 400);
    if (pre < 32) assert.ok(airtime(p, bytes, false, pre + 1) > 400);
  }
  assert.equal(dataPacket(p, 255, true).duration, 399.616);
  assert.equal(airtime(p, 255, false, 9), 400.64);
  assert.equal(screen(p, plan, null, 1, 0, true).max, 255);
  assert.equal(screen(p, plan, null, 1, 0.1, true).max, 239);
  assert.equal(screen(p, plan, null, 2, 0, true).max, screen(p, plan, null, 2, 0).max);
  const narrow = parsePlan(us50.replace('125/500', '62.5/500'));
  assert.equal(dataPacket(narrow, 255, true).preamble, 0);
  assert.equal(screen(narrow, schedule(narrow), null, 1, 0, true).max, 120);
  assert.equal(p.preamble, 32);
  assert.equal(airtime(p, 16, true), 19.008);
});

test('screen data hops separately and sum airtime within the window', () => {
  for (const [end, expected] of [['',239], [',48',229]]) {
    const p = parsePlan(base + end), plan = schedule(p);
    const report = screen(p, plan, null, 1, 0);
    assert.equal(report.dataCount, 49);
    assert.match(report.flags[0], /Too few data hops/);
    assert.equal(report.minimum, 50);
    assert.equal(report.seconds, 20);
    assert.equal(report.max, expected);
    assert.ok(airtime(p, expected) <= 400 && airtime(p, expected + 1) > 400);
    const two = screen(p, plan, 250, 2, 45);
    assert.equal(two.minimum, 25);
    assert.equal(two.seconds, 10);
    assert.ok(airtime(p, two.max) * 2 <= 355 && airtime(p, two.max + 1) * 2 > 355);
    assert.equal(screen(p, plan, null, 1, 400).max, 0);
    assert.ok(screen(p, plan, 501, 1, 0).flags.length);
  }
  const slow = parsePlan('50,902,928,125,12,5');
  assert.equal(screen(slow, schedule(slow), null, 1, 0).max, 0);
  const dense = parsePlan('24,1,0,0,1,902,904,125,7,5');
  assert.equal(screen(dense, schedule(dense), null, 1, 0).flags.length, 3);
  assert.equal(screen(parsePlan('64,863,870,62.5,7,5')), null);
});

test('US 50 data hops and separate sync width, including both neighboring gaps', () => {
  const p = parsePlan(mixed), plan = schedule(p), report = screen(p, plan, null, 1, 0);
  assert.equal(plan.tag, 0xf17f3b64);
  assert.deepEqual(report.flags, []);
  assert.equal(report.dataCount, 50);
  assert.equal(report.seconds, 20);
  assert.equal(plan.channels[25].hz, 915000000);
  assert.equal(plan.channels[25].slot, 18);
  for (const row of plan.channels) {
    assert.equal(row.bwHz, row.sync ? 500000 : 125000);
    assert.equal(row.hz, 905000000 + row.channel * 400000);
    if (row.channel) assert.equal(row.gap, [25,26].includes(row.channel) ? 87500 : 275000);
  }
  assert.equal(airtime(p, 16, true), 19.008);
  assert.equal(airtime(p, 37), 106.752);
  assert.equal(screen(p, plan, 301, 1, 0).flags.length, 1);
  for (const str of [mixed.replace('25,0,904.8','0,0,904.8'), mixed.replace('904.8,925.2','910,920'),
      mixed.replace('/500','/200'), mixed.replace('/500','/'), mixed.replace('/500','/125/500')])
    assert.throws(() => parsePlan(str));
});

test('North American presets include both widths at 910.525 and clear the US example', () => {
  assert.deepEqual(northAmerica.map(b => [b.hz, b.bwHz]), [
    [910525000, 62500], [927875000, 62500], [910525000, 125000]
  ]);
  const p = parsePlan(us50), plan = schedule(p);
  assert.equal(fitReservations(p, northAmerica), p);
  assert.equal(plan.tag, 0x319d237a);
  assert.equal(plan.channels[25].hz, 915125000);
  assert.equal(plan.channels[25].slot, 18);
  assert.deepEqual([plan.min, plan.max], [400000, 400000]);
  assert.deepEqual(northAmerica.map(b => gapHz(nearest(plan, b), b)), [106250, 2656250, 75000]);
  assert.deepEqual(plan.channels.filter(r => gapHz(r, northAmerica[0]) === 106250).map(r => r.hz),
    [910325000, 910725000]);
  assert.deepEqual(screen(p, plan, null, 1, 0).flags, []);
});

test('bulk entry validates the entire paste, preserves narrow widths and merges exact duplicates', () => {
  const bands = parseReservations('910.525, 910.525/125 911.1/6.25\n911.100/6.250; 912.123456/0.001', '62.5');
  assert.deepEqual(bands, [northAmerica[0], northAmerica[2], reservation(911.1, 6.25), reservation(912.123456, 0.001)]);
  assert.equal(bands[0], northAmerica[0]);
  assert.deepEqual(parseReservations('910.525, 915.0', '62.5', bands), [reservation(915, 62.5)]);
  assert.throws(() => parseReservations('910.525', '62.5', bands), /already/);
  assert.throws(() => parseReservations('910.1, 99/12.5, 915', '12.5', bands), /Entry 2/);
  assert.equal(bands.length, 4);
  for (const bad of ['', 'abc', '910.0000001', '910/0', '910/-1', '910/12.5123', '910/', '910/12/2'])
    assert.throws(() => parseReservations(bad, '12.5'));
  for (const bad of ['910', '910,', '910,12,3', 'MHz,kHz', '910,12.5\n911'])
    assert.throws(() => parseReservations(bad, '12.5', [], true));
});

test('60 centers with individual widths fit in one command and clear every data and sync edge', () => {
  const bands = parseReservations(crowded.join(', '));
  assert.equal(bands.length, 60);
  for (const separator of [', ', '\t']) {
    const paste = crowded.map(row => row.replace('/', separator)).join('\r\n');
    assert.deepEqual(parseReservations(paste, '', [], true), bands);
  }
  const initial = parsePlan(fullBand), p = fitReservations(initial, bands);
  assert.notEqual(p.command, initial.command);
  assert.ok(p.lowKHz >= initial.lowKHz && p.highKHz <= initial.highKHz);
  const plan = schedule(parsePlan(p.command));
  assert.deepEqual(plan.slots.map(r => r.channel), schedule(initial).slots.map(r => r.channel));
  assert.equal(plan.channels[25].slot, 18);
  for (const row of plan.channels) {
    assert.ok(row.gap === null || row.gap >= 0);
    for (const b of bands)
      assert.ok(Math.abs(row.hz - b.hz) >= (row.bwHz + b.bwHz) / 2 + 25000);
  }
  assert.equal(fitReservations(p, bands), p);
});

test('search keeps sync where possible and rejects a locked conflict or a full band', () => {
  const p = parsePlan(mixed + ',48'), usa = northAmerica[0];
  assert.equal(fitReservations(p, []), p);
  assert.equal(gapHz(nearest(schedule(p), usa), usa), -18750);
  const fitted = fitReservations(p, [usa], 25000, true);
  assert.equal(fitted.command, 'set fhss 51,122525,0,25,0,904.902,925.098,125/500,7,5,48');
  const plan = schedule(fitted);
  assert.equal(plan.channels[25].hz, 915000000);
  assert.equal(gapHz(nearest(plan, usa), usa), 25250);
  const conflict = [usa, reservation(915, 125)];
  assert.throws(() => fitReservations(p, conflict, 25000, true), /locked sync/);
  const moved = schedule(fitReservations(p, conflict));
  assert.notEqual(moved.channels[25].hz, 915000000);
  for (const band of conflict) assert.ok(gapHz(nearest(moved, band), band) >= 25000);
  assert.throws(() => fitReservations(p, [reservation(915, 26000)]), /No clear plan/);
  for (const bad of [-1, 0.1, NaN]) assert.throws(() => fitReservations(p, [usa], bad), /guard/);
  const justFits = reservation(915.28125, 62.5);
  assert.equal(fitReservations(p, [justFits], 0, true), p);
  assert.throws(() => fitReservations(p, [justFits], 1, true), /locked sync/);
});

test('spacing seed search clears multiple signals without changing a locked sync or slot order', () => {
  const p = parsePlan('default'), bands = parseReservations(varied);
  const fitted = fitReservations(p, bands, 25000, true);
  assert.ok(fitted.spacing > 0);
  const result = schedule(fitted), original = schedule(p);
  assert.equal(result.channels[0].hz, original.channels[0].hz);
  assert.deepEqual(result.slots.map(r => r.channel), original.slots.map(r => r.channel));
  for (const b of bands) assert.ok(gapHz(nearest(result, b), b) >= 25000);
});

test('extended search continues past 4096 seeds and can refit edges with sync locked', () => {
  for (const locked of [false, true]) {
    const fitted = extendedFit(locked), result = schedule(fitted);
    assert.equal(clustered.length, 60);
    assert.ok(fitted.spacing > 4096);
    assert.ok(fitted.lowKHz >= 902000 && fitted.highKHz <= 928000);
    assert.equal(result.channels[25].slot, 18);
    if (locked) {
      assert.equal(result.channels[25].hz, 915000000);
      assert.ok(fitted.lowKHz > 902000 && fitted.highKHz < 928000);
    }
    for (const b of clustered) assert.ok(gapHz(nearest(result, b), b) >= 25000);
  }
  const impossible = searchReservations(parsePlan(fullBand), [reservation(915, 26000)]);
  assert.throws(() => impossible.next(), /available spectrum/);
});

test('all eight noise examples keep sync, avoid every exclusion and skip only the MediaMesh bin', () => {
  for (const {wide, bw, hops, command, bands, guardKHz} of examples) {
    const p = parsePlan(command), s = schedule(p);
    const noise = bands.filter(b => b.name === 'Power meter');
    assert.equal(noise.length, wide ? 86 : 87);
    for (let i = -30; i <= 56; i++) {
      const b = noise.find(entry => entry.hz === 911000000 + 300000 * i);
      if (wide && i === -3) assert.equal(b, undefined);
      else assert.equal(b.bwHz, 25000);
    }
    assert.equal(bands[0].hz, 911150000);
    assert.equal(bands[0].bwHz, 250000);
    assert.deepEqual(bands.slice(noise.length + 1), repeaters.flat());
    assert.equal(p.skip, 18);
    assert.equal(p.span / p.bins, 300000);
    assert.equal(s.channels[p.sync].hz, wide ? 910100000 : 910525000);
    assert.equal(p.syncBwHz, wide ? 500000 : 62500);
    assert.equal(s.channels.filter(r => !r.sync).length, hops);
    assert.equal(p.sf,bw===250 ? 8 : 7);
    assert.equal(p.syncSf,7);
    assert.equal(screen(p,s,null,1,0).powerMW,hops===25 ? 250 : 1000);
    if (bw===250) {
      assert.equal(screen(p,s,249.99,1,0).powerMW,hops===25 ? null : 1000);
      assert.equal(dataPacket(p,255,true).duration,378.112);
      assert.equal(dataPacket(p,255,true).preamble,32);
    }
    assert.equal(guardKHz, bw === 250 ? 12.5 : 25);
    assert.equal(fitReservations(p, bands, guardKHz * 1000, true), p);
    assert.equal(s.channels.filter(r => r.step === 600000).length, 1);
    assert.deepEqual(screen(p, s, null, 1, 0).flags, []);
    for (const row of s.slots) {
      if (!row.sync) assert.equal(row.bwHz, bw * 1000);
      assert.ok(row.gap === null || row.gap > 0);
      for (const band of bands) {
        const clear = Math.abs(row.hz - band.hz) - (row.bwHz + band.bwHz) / 2;
        assert.ok(clear >= guardKHz * 1000, command);
      }
    }
    if (bw === 250) assert.throws(() => fitReservations(p, bands, 25000, true), /Not physically possible/);
    if (wide) assert.throws(() => fitReservations(p, noiseExample(false).bands, 12500, true), /locked sync/);
  }
});

test('configurable power meters, 33 cm repeater pairs and US Meshtastic public defaults', () => {
  const meters = powerMeters('912.25', '500', '7.5');
  assert.equal(meters.length, 52);
  assert.equal(meters[0].hz, 902250000);
  assert.equal(meters.at(-1).hz, 927750000);
  assert.ok(meters.every(b => b.bwHz === 15000));
  assert.deepEqual(meters, powerMeters(912.25, 500, 7.5, true));
  for (const args of [[911,0,12.5],[911,-1,10],[900,300,12.5],[911,300,0],[911,0.001,1]])
    assert.throws(() => powerMeters(...args));
  assert.equal(repeaters[0].length, 76);
  for (const [i,b] of repeaters[0].entries()) {
    assert.equal(repeaters[1][i].hz, b.hz + 25000000);
    assert.ok(b.hz <= 902075000 || (b.hz >= 902125000 && b.hz < 903000000));
    assert.equal(b.bwHz, 12500);
  }
  assert.deepEqual(meshtastic.map(b => b.hz), [906875000,902687500,905312500,908750000,
    913125000,914875000,925250000,918875000,920625000,926750000]);
});

test('skip and sync options reject bad bins, out-of-order sync and invalid centers', () => {
  const base = noiseExample(true).command;
  for (const field of ['51:0','51:15','51:52','51:127','51:3:2','51:2:2','51:1:16','51:1:2:3:4:5:6:7:8:9','127:18'])
    assert.throws(() => parsePlan(base.replace('51:18',field)));
  for (const field of ['14++','14@0','14@910.1000','14@913','14@902','14@911+'])
    assert.throws(() => parsePlan(base.replace('14+',field)));
});

test('automatic holes preserve USA sync, network and all 50 data slots', () => {
  const usa = parsePlan('set fhss usa');
  const input = parsePlan(usa.command.replace('51,','51@42,'));
  assert.notEqual(schedule(input).tag, schedule(usa).tag);
  const bands = noiseExample(false).bands;
  for (const skips of [[18],[18,25]]) {
    if (skips.length === 2) bands.push(reservation(913.225,20));
    const result = fitReservations(input, bands, 25000, true);
    const plan = schedule(result);
    assert.equal(result.network,42);
    assert.deepEqual(result.skips,skips);
    assert.equal(result.count,51);
    assert.equal(plan.channels[16].hz,910525000);
    assert.equal(plan.channels[16].slot,22);
    assert.deepEqual(plan.slots.map(r=>r.channel),schedule(usa).slots.map(r=>r.channel));
    for (const b of bands) assert.ok(gapHz(nearest(plan,b),b)>=25000);
  }
  for (const n of ['-1','4294967296','1.2','3@4',''])
    assert.throws(() => parsePlan(usa.command.replace('51,','51@'+n+',')));
});

test('saved settings keep exact selections, custom widths and removed meter centers', () => {
  const options = {meters:true, pattern:['911','300','12.5'], omit:false, skip:true,
    guard:'25', lock:true, sync:'usa', width:125};
  const selected = [...repeaters.flat(), meshtastic[1], meshtastic[3], northAmerica[2],
    ...powerMeters(911,300,12.5).filter(b => b.hz !== 911000000),
    ...parseReservations(crowded.join(' '), undefined, repeaters.flat())];
  const state = JSON.parse(saveConfig('usa', selected, options));
  const restored = readConfig(state);
  for(const hops of [25,50]) {
    const ex=noiseExample(false,250,hops);
    const saved=JSON.parse(saveConfig(ex.command,ex.bands,{...options,hops,width:250}));
    assert.equal(saved.hops,hops);
    assert.equal(saved.command,ex.command);
    assert.equal(readConfig(saved).length,ex.bands.length);
  }
  assert.throws(()=>readConfig({...state,hops:25}));
  assert.throws(()=>readConfig({...state,width:250,hops:26}));
  assert.equal(JSON.parse(saveConfig('usa', selected, {...options, strict:true})).strict,true);
  assert.throws(() => readConfig({...state,strict:'yes'}));
  const keys = list => list.map(b => [b.name,b.hz,b.bwHz].join('/')).sort();
  assert.deepEqual(keys(restored),keys(selected));
  assert.ok(restored.includes(meshtastic[1]) && restored.includes(repeaters[1][12]));
  assert.deepEqual(state.missing,[911000000]);
  for (const invalid of [{v:2},{custom:[[902000000,-1]]},{missing:[900000000]},
      {presets:'1'}, {guard:'-1'}, {width:200}, {command:'not a command'}])
    assert.throws(() => readConfig({...state,...invalid}));
});
