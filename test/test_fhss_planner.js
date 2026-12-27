'use strict';

const { test } = require('node:test');
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const { mkdtempSync, rmSync } = require('node:fs');
const { tmpdir } = require('node:os');
const { join } = require('node:path');
const { parsePlan, schedule, airtime, screen } = require('../docs/_javascript/fhss_planner');

const base = '50,122525,902,928,125,7,5';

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
    std::cout << plan.tag() << ' ' << unsigned(hop.syncSlot());
    for (unsigned slot = 0; slot < plan.count; ++slot)
      std::cout << ' ' << hop.frequencyHz(slot);
    std::cout << std::endl;
  }
}`
  });
  const inputs = [base, base + ',48', base + ',auto', '64,902,928,125,7,5',
    '50,,,7,902,928,125,7,8', '50,0,default,7,1,902,906,125,7,8,8',
    '128,4294967295,4294967295,127,1,902,908,125,7,5,65528',
    '33,17,987,0,1,902.123,926.725,203.125,8,6,16',
    '2,0,902,928,62.5,10,5,0', '51,,42,902,928,125,7,5,default'];
  const results = execFileSync(exe, inputs, {encoding:'utf8'}).trim().split('\n');
  for (const [i, input] of inputs.entries()) {
    const p = parsePlan(input), s = schedule(p);
    assert.deepEqual([s.tag, s.channels[p.sync].slot, ...s.slots.map(row => row.hz)],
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

test('screen configured frequencies including sync and sum airtime within the window', () => {
  for (const [end, expected] of [['',239], [',48',229]]) {
    const p = parsePlan(base + end), plan = schedule(p);
    const report = screen(p, plan, null, 1, 0);
    assert.deepEqual(report.flags, []);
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
  assert.equal(screen(dense, schedule(dense), null, 1, 0).flags.length, 2);
  assert.equal(screen(parsePlan('64,863,870,62.5,7,5')), null);
});
