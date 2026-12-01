const assert = require('node:assert/strict');
const {test} = require('node:test');
const radio = require('../docs/_javascript/lora_ota_radio_setup.js');

const settings = {frequency: 869.525, bandwidth: 234.3, sf: 0, cr: 0, minutes: 20, preamble: 32};

test('EU GFSK uses the fixed primary lease and can be verified from either radio', () => {
  assert.equal(radio.commands(settings).target, 'tempradio 869.525,234.3,0,0,20,32');
  assert.throws(() => radio.commands(settings, {targetProfile: 1}), /primary/);
  assert.throws(() => radio.commands({...settings, frequency: 864.1}), /outside/);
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

test('EU GFSK schedules a primary trial, confirms both radios and extends the lease', async () => {
  const sourceKey = 'a'.repeat(64), targetKey = 'b'.repeat(64), writes = [];
  const active = {source: false, target: false};
  let now = 3000;
  const read = async (endpoint, command) => {
    if (command === 'get public.key') return targetKey;
    if (command === 'get ota.gfsk') return 'GFSK EU 150000 ready';
    if (command === 'get radio') return '869.618,62.5,8,5';
    if (command === 'get tempradio') return active[endpoint] ? '869.525,234.300,0,0,32' : 'off';
    if (command === 'ota config') return 'autofetch=off autoinstall=off hops=0';
    if (command === 'ota status') return 'OTA hw=board | no download';
    if (command === 'ota stats') return 'OTA | fetch idle';
    if (command === 'ota folder') return 'folder=off';
    if (['get radio2', 'get tempradio2', 'get radio2.cross'].includes(command)) return 'off';
    if (/^get (?:temp)?radioat2?$/.test(command)) return '-none-';
    if (command.startsWith('tempradio ')) {
      writes.push([endpoint, command]);
      active[endpoint] = true;
      return 'OK - temporary';
    }
    assert.fail('Unexpected command ' + command);
  };
  const link = {
    sourceKey, knownRepeater: targetKey, supportsOtaRadio2: true,
    localCommand: command => read('source', command),
    remoteCommand: (key, password, command) => read('target', command),
    verifyPeer() {}, closeRadioSession() {}, resetRemoteSession() {},
    selectOtaRadio(profile) { assert.equal(profile, 0); }
  };
  const result = await radio.prepare(link, targetKey, '', settings,
    {wait: async delay => { now += delay; }, now: () => now, stagedOffset: true});
  assert.deepEqual(result.source, [869.525, 234.3, 0, 0]);
  assert.deepEqual(writes, [
    ['target', 'tempradio 869.525,234.3,0,0,2,32'],
    ['source', 'tempradio 869.525,234.3,0,0,2,32'],
    ['target', 'tempradio 869.525,234.3,0,0,20,32'],
    ['source', 'tempradio 869.525,234.3,0,0,20,32']
  ]);
});
