const assert = require('node:assert/strict');
const {test} = require('node:test');
const radio = require('../docs/_javascript/lora_ota_radio_setup.js');

const settings = {frequency: 869.525, bandwidth: 234.3, sf: 0, cr: 0, minutes: 20, preamble: 32};

test('Automatically suggests GFSK only for recognized mesh presets with a matching profile', () => {
  assert.equal(radio.recommendGfsk([910.525, 62.5, 7, 5]).id, 'gfsk-915');
  assert.equal(radio.recommendGfsk([869.618, 62.5, 8, 8]).id, 'eu-gfsk');
  assert.equal(radio.recommendGfsk([433.650, 250, 11, 5]).id, 'gfsk-433');
  for (const tuple of [[923.125, 62.5, 8, 8], [910.525, 125, 11, 5], [910, 62.5, 7, 5], null])
    assert.equal(radio.recommendGfsk(tuple), undefined);
});

test('EU GFSK uses the fixed primary lease and can be verified from either radio', () => {
  assert.equal(radio.commands(settings).target, 'tempradio 869.525,234.3,0,0,20,32');
  assert.throws(() => radio.commands(settings, {targetProfile: 1}), /primary/);
  assert.equal(radio.commands({...settings, frequency: 864.1}).target, 'tempradio 864.100,234.3,0,0,20,32');
  assert.throws(() => radio.commands({...settings, frequency: 864.1, bandwidth: 467}), /outside/);
  assert.throws(() => radio.commands({...settings, frequency: 433.175, bandwidth: 467}), /outside/);
  assert.equal(radio.commands({...settings, frequency: 915, bandwidth: 467}).target, 'tempradio 915.000,467,0,0,20,32');
  assert.throws(() => radio.commands({...settings, minutes: 121}), /120 minutes/);
  for (const reply of ['> 869.525,234.300,0,0,32', 'TempRadio active: 869.525,234.30,0,0 58s left,preamble=32']) {
    assert.deepEqual(radio.temporary(reply), {state: 'active', tuple: [869.525, 234.3, 0, 0], preamble: 32});
  }
  assert.throws(() => radio.primary('869.525,234.300,0,0'), /saved primary/);
});

test('EU GFSK rejects mismatched rates before sending a setting command', async () => {
  const sourceKey = 'a'.repeat(64), targetKey = 'b'.repeat(64), reads = [];
  const link = {
    sourceKey, knownRepeater: targetKey,
    localCommand: async command => { reads.push(command); return 'GFSK EU 150000 ready'; },
    remoteCommand: async (key, password, command) => {
      assert.equal(key, targetKey);
      reads.push(command);
      if (command === 'get public.key') return targetKey;
      return 'GFSK EU 125000 ready';
    },
    verifyPeer() {}, closeRadioSession() {}, resetRemoteSession() {}, selectOtaRadio() {}
  };
  await assert.rejects(radio.prepare(link, targetKey, '', settings), /same rate/);
  assert.deepEqual(reads, ['get public.key', 'get ota.gfsk', 'get ota.gfsk']);
});

test('PR presets use the original channels and require each selected capability', async () => {
  const sourceKey = 'a'.repeat(64), targetKey = 'b'.repeat(64);
  for (const [name, frequency] of [['433', 433.175], ['864', 864.100], ['915', 915.000]]) {
    const region = {...settings, frequency, bandwidth: 187.2};
    assert.equal(radio.commands(region).target, `tempradio ${frequency.toFixed(3)},187.2,0,0,20,32`);
    const reads = [];
    const link = {
      sourceKey, knownRepeater: targetKey,
      localCommand: async command => { reads.push(command); return `GFSK ${name} 80000 ready`; },
      remoteCommand: async (key, password, command) => {
        reads.push(command);
        return command === 'get public.key' ? targetKey : 'GFSK EU 80000 ready';
      },
      verifyPeer() {}, closeRadioSession() {}, resetRemoteSession() {}, selectOtaRadio() {}
    };
    await assert.rejects(radio.prepare(link, targetKey, '', region), /selected GFSK profile/);
    assert.deepEqual(reads, ['get public.key', `get ota.gfsk ${name}`, `get ota.gfsk ${name}`]);
  }
});

async function prepareFixture(value, name, replies, {lose = [], error, onWait, canContinue} = {}) {
  const sourceKey = 'a'.repeat(64), targetKey = 'b'.repeat(64), writes = [], probes = [];
  const active = {source: false, target: false};
  let now = 3000;
  const current = endpoint => active[endpoint]?.expires > now ? active[endpoint].tuple : null;
  const read = async (endpoint, command, options) => {
    if (endpoint === 'target') assert.equal(current('source')?.slice(0, 4).join(','), current('target')?.slice(0, 4).join(','));
    if (endpoint === 'target' && options?.singleAttempt) {
      const rate = Number(current(endpoint)[1]);
      probes.push([rate, command]);
      if (lose.includes(rate) && command === 'get tempradio')
        throw error || Object.assign(Error('No reply on trial channel'), {loraReplyTimeout: true});
    }
    if (command === 'get public.key') return targetKey;
    if (command === (name === 'EU' ? 'get ota.gfsk' : `get ota.gfsk ${name}`)) return replies[endpoint];
    if (command === 'get radio') return '869.618,62.5,8,5';
    if (command === 'get fhss.strict') return 'unknown config';
    if (command === 'get tempradio') return current(endpoint)?.join(',') || 'off';
    if (command === 'ota config') return 'autofetch=off autoinstall=off hops=0';
    if (command === 'ota status') return 'OTA hw=board | no download';
    if (command === 'ota stats') return 'OTA | fetch idle';
    if (command === 'ota folder') return 'folder=off';
    if (command === 'get radio2') return 'Error: profiles unsupported';
    if (['get tempradio2', 'get radio2.cross'].includes(command)) return 'off';
    if (/^get (?:temp)?radioat2?$/.test(command)) return '-none-';
    if (command.startsWith('tempradio ')) {
      writes.push([endpoint, command]);
      const [freq, bw, sf, cr, minutes, preamble] = command.slice(10).split(',');
      active[endpoint] = {expires: now + Number(minutes) * 60000, tuple: [freq, bw, sf, cr, preamble]};
      return 'OK - temporary';
    }
    assert.fail('Unexpected command ' + command);
  };
  const link = {
    sourceKey, knownRepeater: targetKey, supportsOtaRadio2: true,
    localCommand: command => read('source', command),
    remoteCommand: (key, password, command, options) => read('target', command, options),
    verifyPeer() {}, closeRadioSession() {}, resetRemoteSession() {},
    selectOtaRadio(profile) { assert.equal(profile, 0); }
  };
  const result = await radio.prepare(link, targetKey, '', value,
    {wait: async delay => { now += delay; onWait?.(now); }, now: () => now, stagedOffset: true, canContinue});
  return {result, writes, probes, elapsed: now - 3000};
}

async function verifyLease(value, name, replies, wantedBandwidth) {
  const {result, writes, probes} = await prepareFixture(value, name, replies);
  assert.deepEqual(result.source, [value.frequency, wantedBandwidth, 0, 0]);
  const suffix = `${value.frequency.toFixed(3)},${wantedBandwidth},0,0,`;
  assert.deepEqual(writes, [
    ['target', `tempradio ${suffix}${value.gfskLevel === 0 ? 1 : 2},32`],
    ['source', `tempradio ${suffix}${value.gfskLevel === 0 ? 1 : 2},32`],
    ['target', `tempradio ${suffix}20,32`],
    ['source', `tempradio ${suffix}20,32`]
  ]);
  assert.deepEqual(probes, value.gfskLevel === 0 ?
    ['get public.key', 'get tempradio', 'ota status'].map(command => [wantedBandwidth, command]) : []);
}

test('EU GFSK schedules a primary trial, confirms both radios and extends the lease', async () => {
  const reply = 'GFSK EU 150000 ready';
  await verifyLease(settings, 'EU', {source: reply, target: reply}, 234.3);
});

test('Auto starts at 150 kb/s even if both radios advertise 300 kb/s', async () => {
  const euA = 'GFSK 864 150000 ready levels=3', euB = 'GFSK 864 150000 ready levels=2';
  await verifyLease({...settings, frequency: 864.1, gfskLevel: 0}, '864', {source: euA, target: euB}, 234.3);
  const fast = 'GFSK 915 300000 ready levels=7', mid = 'GFSK 915 150000 ready levels=3';
  const us = {...settings, frequency: 915, bandwidth: 467, gfskLevel: 0};
  await verifyLease(us, '915', {source: fast, target: fast}, 234.3);
  await verifyLease(us, '915', {source: fast, target: mid}, 234.3);
  await verifyLease({...us, gfskLevel: 3}, '915', {source: fast, target: fast}, 467);
  await assert.rejects(verifyLease({...us, gfskLevel: 3}, '915', {source: fast, target: mid}, 467), /same rate/);
  await assert.rejects(verifyLease({...settings, frequency: 864.1, gfskLevel: 2}, '864',
    {source: 'GFSK 864 300000 ready levels=7', target: euB}, 234.3), /same rate/);
});

const auto = {...settings, frequency: 915, gfskLevel: 0};
const qualified = {source: 'GFSK 915 150000 ready levels=3', target: 'GFSK 915 150000 ready levels=3'};
test('Auto lets an unstable 150 kb/s trial expire before extending a passing 80 kb/s trial', async () => {
  const {result, writes, probes, elapsed} = await prepareFixture(auto, '915', qualified, {lose: [234.3]});
  assert.deepEqual(result.source, [915, 187.2, 0, 0]);
  assert.ok(elapsed >= 65000);
  assert.deepEqual(writes.filter(([endpoint]) => endpoint === 'target').map(([, command]) => command), [
    'tempradio 915.000,234.3,0,0,1,32', 'tempradio 915.000,187.2,0,0,1,32', 'tempradio 915.000,187.2,0,0,20,32'
  ]);
  assert.deepEqual(probes.map(([rate]) => rate), [234.3, 234.3, 187.2, 187.2, 187.2]);
});

test('Two unstable rates fall back to LoRa; LoRa-only skips all GFSK probes', async () => {
  const {result, writes} = await prepareFixture(auto, '915', qualified, {lose: [234.3, 187.2]});
  assert.equal(result.gfskFallback, true);
  assert.deepEqual(result.source, [869.618, 250, 8, 5]);
  assert.deepEqual(writes.filter(([endpoint]) => endpoint === 'target').map(([, command]) => command), [
    'tempradio 915.000,234.3,0,0,1,32', 'tempradio 915.000,187.2,0,0,1,32',
    'tempradio 869.618,250,8,5,2,128', 'tempradio 869.618,250,8,5,20,128'
  ]);
  const lora = await prepareFixture({...settings, frequency: 869.618, bandwidth: 62.5, sf: 8, cr: 5, preamble: 128}, '915', {});
  assert.deepEqual(lora.result.source, result.source);
  assert.equal(lora.probes.length, 0);
  assert.equal(lora.writes.length, 4);
});

test('An unsupported rate is skipped and a local transport error stops the probe', async () => {
  const slow = 'GFSK 915 80000 ready levels=1';
  const result = await prepareFixture(auto, '915', {...qualified, target: slow});
  assert.equal(result.result.source[1], 187.2);
  assert.equal(result.writes.length, 4);
  assert.ok(result.elapsed < 65000);
  await assert.rejects(prepareFixture(auto, '915', qualified, {lose: [234.3],
    error: Object.assign(Error('Lost USB reply'), {loraReplyTimeout: true, otaEndpoint: 'USB Companion'}),
    onWait: time => assert.ok(time < 65000)}), /Lost USB reply/);
});

test('Stopping while a failed trial expires prevents the next probe', async () => {
  let cancelled = false;
  await assert.rejects(prepareFixture(auto, '915', qualified, {lose: [234.3], canContinue: () => !cancelled,
    onWait: time => { if (time > 10000) cancelled = true; }}), /probe stopped/);
});
