'use strict';
const assert = require('assert');
const checks = require('../docs/_javascript/lora_ota_checks.js');
assert.equal(checks.explicitMaxBlock('OTA | maxblk:2048 |'),2048);
assert.equal(checks.explicitMaxBlock('OTA | maxblk:1024 |'),1024);
assert.equal(checks.explicitMaxBlock('ERR unsupported; maxblk:2048'),null);
for (const missing of ['', 'Unknown command', 'maxblk:3000', 'maxblk:0', 'maxblk:2048.5', 'maxblk:2048,5', 'maxblk:2048x', 'maxblk:2048 maxblk:', 'maxblk:2048 maxblk:2048.5', 'maxblk:2048 maxblk:1024'])
  assert.equal(checks.explicitMaxBlock(missing),null);
const source = 'aa'.repeat(32), relay = 'bb'.repeat(32), target = 'cc'.repeat(32);
assert.deepStrictEqual(checks.route(target, [relay], source), ['BBBBBB']);
assert.throws(() => checks.route(target, [target], source), /prefixes/);
assert.throws(() => checks.route(target, ['bad'], source), /key/);
const d = checks.destination('OTA hw=ikoka target:E5331F02 | maxblk:2048 | bl:QSPI', 'base_hash=0123456789ABCDEF | bootloader: QSPI apply OK (abi=3 codecs=0x5)', 'v1.17.1.9');
checks.destination('OTA hw=ikoka target:E5331F02 | maxblk:2048 | bl:QSPI | no download', 'base_hash=0123456789ABCDEF | bootloader: QSPI apply OK (abi=3 codecs=0x5)', 'v1.17.1.9');
for (const bad of ['NO SD apply', 'NO QSPI apply', 'NO delta apply', 'NO QSPI mota-apply support', 'NO SD mota-apply support', 'NO mota-apply support'])
  assert.throws(() => checks.destination('hw=x target:12345678 bl:apply no download', 'base_hash=0123456789abcdef bootloader: '+bad, '1.2.3'), /not ready/);
const info = { targetId: 0xe5331f02, hwId: 'ikoka', baseHash: Uint8Array.from(Buffer.from('0123456789abcdef', 'hex')), fwVersion: checks.version('1.18.0.1'), blockSize: 1024, isFull: false, isBootloader: false, codecId: 2 };
assert(checks.validate(info, d, false));
assert.throws(() => checks.validate({ ...info, hwId: 'wrong' }, d), /match/);
assert.throws(() => checks.validate({ ...info, baseHash: new Uint8Array(8) }, d), /exact/);
assert.throws(() => checks.validate({ ...info, codecId: 1 }, d), /codec/);
assert.throws(() => checks.validate({ ...info, blockSize: 4096 }, d), /block/);
assert.throws(() => checks.validate({ ...info, fwVersion: d.version }, d), /newer/);
assert.throws(() => checks.destination('hw=x target:12345678 maxblk:1024 maxblk:2048', 'base_hash=0123456789ABCDEF', '1.2.3'), /conflicting/);
assert.throws(() => checks.validate({ ...info, isBootloader: true }, d), /Bootloader/);
checks.confirmSequentialTarget('hw=heltec', 'base_hash=0123456789abcdef', 'Error: unsupported');
assert.throws(() => checks.confirmSequentialTarget('hw=unknown', 'base_hash=0123456789abcdef', '> unknown'), /confirm/);
assert.throws(() => checks.confirmSequentialTarget('bl:QSPI', 'base_hash=0123456789abcdef', 'Error: unsupported'), /confirm/);
const internal = {...d, external:false, nrf:true, codecs:5};
assert.equal(checks.internalStage('bl:internal', 'bootloader: apply OK', internal), 0xD4000);
assert.equal(checks.internalStage('bl:apply', 'bootloader: apply OK (abi=3 codecs=0x5 stage=ED000)', internal), 0xED000);
assert.throws(() => checks.internalStage('bl:QSPI', 'bootloader: QSPI apply OK', {...internal, external:true}), /internal/);
assert.throws(() => checks.internalStage('bl:QSPI', 'internal store:256K bootloader: apply OK', internal), /internal/);
assert.throws(() => checks.validateInternalPlan({storage:'internal', app:0x26000, layoutCeiling:0xED000, layoutFlags:16, memorySize:8192}, {blob:new Uint8Array(4097)}, 'bl:internal', 'bootloader: apply OK', internal), /RAM capability/);
const hybridPlan={storage:'internal', app:0x26000, layoutCeiling:0xED000, layoutFlags:16, memorySize:8192};
const hybridInfo={blob:new Uint8Array(4097)}, proof='OTA RAM: hybrid=1 abi=1 record=72 arena=65536';
for (const valid of [proof, '> '+proof, 'ota ram: HYBRID=1 ABI=1 RECORD=72 ARENA=65536'])
  checks.validateInternalPlan(hybridPlan,hybridInfo,'bl:internal','bootloader: apply OK (stage=ED000)',internal,null,valid);
for (const invalid of ['', undefined, 'Unknown OTA command. Type `ota help`.', 'OTA RAM: hybrid=0',
  'OTA RAM: hybrid=1 abi=1 record=71 arena=65536', 'OTA RAM: hybrid=1 abi=1 record=72 arena=65535',
  proof+' hybrid=1', proof+'\n'+proof, 'prefix '+proof, proof+' trailing'])
  assert.throws(()=>checks.validateInternalPlan(hybridPlan,hybridInfo,'bl:internal','bootloader: apply OK (stage=ED000)',internal,null,invalid),/RAM capability/);
checks.validateInternalPlan(hybridPlan,{blob:new Uint8Array(4096)},'bl:internal','bootloader: apply OK (stage=ED000)',internal);
assert.throws(() => checks.validateInternalPlan({app:0x26000, layoutCeiling:0xED000, memorySize:0xAE000}, {blob:new Uint8Array(4096)}, 'bl:internal', 'bootloader: apply OK', internal), /space/);
const recovery = [
  ['storage error', /get storage\.layout and ota self/],
  ['manifest timeout', /LoRa path.*update channel/],
  ['leaves timeout', /LoRa path.*update channel/],
  ['data timeout; retry same MID', /same package.*resume from the saved blocks/],
  ['radio session changed', /temporary-radio settings/],
  ['unsupported codec', /compatible update package/],
  ['unsupported hash', /compatible update package/],
  ['invalid geometry', /compatible update package/],
  ['not a newer version', /newer compatible package/],
  ['image too large', /smaller compatible package/],
  ['invalid manifest', /package and source connection/],
  ['integrity check', /package and source connection/],
];
for (const [reason, expected] of recovery) {
  assert.match(checks.failureAdvice(`failed (${reason}) 4/32 id=12345678`), expected);
  assert.match(checks.failureAdvice(`failed:${reason} 4/32 id=12345678`), expected);
}
for (const detail of ['', 'failed 0/0 id=12345678', 'failed (none) 0/0 id=12345678',
  'failed (storage errorish) 0/0 id=12345678', 'not failed (storage error)',
  'failed:unknown 0/0 id=12345678']) assert.equal(checks.failureAdvice(detail), '');
console.log('Browser OTA safety checks passed');

// Measured RAK3401 geometry. 124 KiB flash, minus two rewrite pages,
// plus 64 KiB retained RAM and an *estimated* 20 KiB of free settings pages.
{
  const ram=proof+' spill=20480';
  const self='self body=686080 image=686136 base_hash=BD573C38CD0BE6E4 | maxblk:2048 abi=3 codecs=0x5 | internal store:188K | bootloader: delta apply OK';
  const plan={...hybridPlan,memorySize:0xaa000};
  const check=(length,reply,workspace=plan.memorySize)=>checks.validateInternalPlan(
    {...plan,memorySize:workspace},{blob:new Uint8Array(length),imageSize:686136},
    'bl:internal',self,internal,null,reply);
  assert.equal(checks.internalStage('bl:internal',self,internal,proof),0xD4000);
  assert.equal(checks.internalStage('bl:internal',self,internal,ram),0xED000);
  assert.equal(checks.internalStage('bl:internal',self+' stage=D4000',internal,ram),0xD4000);
  check(180*1024,proof+' spill=0');
  check(208*1024,proof+' spill=28672');
  check(212*1024,proof+' spill=32768');
  check(200*1024,ram);
  assert.throws(()=>check(200*1024+1,ram),/space/);
  assert.throws(()=>check(200*1024,proof+' spill=16384'),/space/);
  assert.throws(()=>check(184*1024,ram,plan.memorySize+4096),/space/);
  for(const bad of ['-1','1','001','4097','36864','4096 spill=4096','4096x'])
    assert.throws(()=>checks.confirmHybridRam(proof+' spill='+bad),/RAM capability/);
}

{
  const status='OTA | hw=Heltec_tower_v2 | target:12345678 | bl:internal';
  const prefix='self body=712648 image=712704 base_hash=0011223344556677 | maxblk:2048 abi=3 codecs=0x5 | ';
  const ram=proof+' spill=20480';
  for (const tail of ['store:internal | bootloader:apply OK','internal store:164K | bootloader: delta apply OK',
                      'bootloader: apply OK (abi=3 codecs=0x5 stage=ED000)']) {
    const self=prefix+tail;
    assert.equal(checks.destination(status,self,'1.2.3').estimatedCapacityKiB,null);
    const live=self+' | est:176K', dest=checks.destination(status,live,'1.2.3');
    assert.equal(dest.estimatedCapacityKiB,176);
    assert.equal(checks.internalStage(status,live,dest,ram),0xED000);
    if (!tail.includes('stage=')) assert.equal(checks.internalStage(status,live,dest,proof),0xD4000);
    for (const bad of ['0','0176','+176','175','64','980','1234','176K | est:176','176 K'])
      assert.throws(()=>checks.destination(status,self+' | est:'+bad+'K','1.2.3'),/estimate/);
    const plan={...hybridPlan,memorySize:704*1024};
    const verify=(size,reply)=>checks.validateInternalPlan(plan,{blob:new Uint8Array(size),imageSize:712704},
      status,live,dest,null,reply);
    verify(176*1024,ram);
    assert.throws(()=>verify(176*1024+1,ram),/space/);
    assert.throws(()=>verify(176*1024,proof+' spill=8192'),/space/);
    assert.throws(()=>verify(176*1024,ram+' preapp=98304'),/GP24/);
  }
  const geometry={minimum:704*1024,workspace:704*1024,available:92*1024};
  assert.equal(checks.stagingCapacity(16,0xED000,ram,geometry),176*1024);
  assert.equal(checks.stagedFlashBytes(176*1024+1,16,0xED000,ram,geometry),96*1024);
  assert.throws(()=>checks.gpProfile(0x5A340100,'RAK4631'),/hardware/);
  assert.equal(checks.stagingCapacity(16,0xED000,proof,geometry),156*1024);
  assert.equal(checks.stagingCapacity(16,0xED000,null,geometry),92*1024);
  assert.equal(checks.stagingCapacity(16,0xED000,ram,{...geometry,available:0}),0);
  for (const bad of [' preapp=98304',' spill=4096 preapp=98304',' spill=8192 preapp=98304 preapp=98304',
                     ' spill=8192 preapp=098304',' spill=8192 preapp=94208',' spill=8192 preapp=98305'])
    assert.throws(()=>checks.confirmHybridRam(proof+bad),/RAM capability/);
  for (const [targetId,hwId,preapp] of [
      [0x5A340100,'RAK_3401',98304],[0x5A009600,'Heltec_t096',98304],
      [0x5A340110,'RAK_3401',151552],[0x5A009610,'Heltec_t096',151552],
      [0x5A056210,'GAT562_30S_Mesh_Kit',151552],[0x5A000210,'Heltec_tower_v2',151552]]) {
    const gp={...internal,targetId,hwId};
    const ordinary=proof+' spill=24576', reply=ordinary+' preapp='+preapp;
    const capacity=180*1024+preapp;
    const self=prefix+'bootloader: apply OK (abi=3 codecs=0x5 stage=ED000) | est:'+(capacity/1024)+'K';
    const plan={...hybridPlan,memorySize:704*1024,fromSize:712704};
    const check=(size,proof=reply,signed=true)=>checks.validateInternalPlan(plan,
      {targetId,hwId,signed,imageSize:712704,blob:new Uint8Array(size)},'bl:internal',self,gp,null,proof);
    assert.equal(checks.gpProfile(targetId,hwId).preapp,preapp);
    assert.throws(()=>checks.gpProfile(targetId,'RAK4631'),/hardware/);
    check(180*1024,ordinary);
    assert.throws(()=>check(180*1024+1,ordinary),/space/);
    check(capacity);
    assert.throws(()=>check(capacity+1),/space/);
    assert.throws(()=>check(capacity,ordinary),/space/);
    assert.doesNotThrow(()=>check(capacity,reply,false));
    assert.throws(()=>check(8192,ordinary+' preapp='+(preapp===151552?98304:151552)),/GP24|GP37/);
  }
}

// Both codec 2 and Upkr (codec 3) accept unsigned metadata when the receiver advertises the codec.
for (const [targetId, hwId] of [[0x5A340120,'RAK_3401'], [0x5A009620,'Heltec_t096']]) {
  const radio = {...d, targetId, hwId, external:false, codecs:13};
  const delta = {...info, targetId, hwId, flags:2, signed:true, codecId:3, imageSize:712704};
  assert(checks.validate(delta, radio, true));
  assert.throws(() => checks.validate(delta, {...radio, codecs:5}, true), /codec/);
  assert.throws(() => checks.validate(delta, radio, false), /trusted/);
  const unsigned = {...delta, flags:0, signed:false};
  assert(checks.validate(unsigned, radio, false));
  assert(checks.validate({...unsigned, codecId:2}, radio, false));
  assert.throws(() => checks.validate({...delta, targetId:targetId-16}, {...radio, targetId:targetId-16}, true));
}

// Radio variants can share a recovery loader but must retain their own app tag.
for (const [hwId,targetId] of [['ProMicro_m33s',0x5A100820],['ProMicro_400m33s',0x5A100820],
  ['R1Neo',0x5A463120],['GAT562_Mesh_EVB_Pro',0x5A056220],['GAT562_Mesh_Tracker_Pro',0x5A056220],
  ['Heltec_t114_without_display',0x5A011420]]) {
  assert.equal(checks.gpProfile(targetId,hwId).sd06,true);
  assert.throws(()=>checks.gpProfile(0x5A009620,hwId),/hardware/);
  const radio={...d,targetId,hwId,nrf:true,external:false,sd:false,codecs:13};
  const delta={...info,targetId,hwId,flags:2,signed:true,codecId:3,imageSize:696*1024};
  assert(checks.validate(delta,radio,true));
  assert.throws(()=>checks.validate({...delta,hwId:'RAK4631'},radio,true),/hardware/i);
}

// SD06 on a 38-page stack has a different application base and ceiling.
{
  const targetId = 0x5A100020, hwId = 't1000e';
  const profile = checks.gpProfile(targetId, hwId);
  assert.equal(profile.app, 0x27000);
  assert.equal(profile.limit, 688 * 1024);
  const radio = {...d, targetId, hwId, nrf:true, external:false, sd:false, codecs:13};
  const delta = {...info, targetId, hwId, flags:2, signed:true, codecId:3, imageSize:profile.limit};
  assert(checks.validate(delta, radio, true));
  assert.throws(() => checks.validate({...delta, imageSize:profile.limit+1}, radio, true), /size limit/);
  assert.equal(checks.localPack(radio,
    'resident=packed loan=on preapp=49152 lowram=20480 restore=local MCRFSD37 MCRFPK06').active, true);
  assert.throws(() => checks.localPack(radio,
    'resident=absent loan=on preapp=155648 lowram=20480 restore=9913D410 MCRFSD37 MCRFPK06 MCRFRM01'), /LoRa CLI/);
}

// Ordinary internal, SD and QSPI receivers all require a live codec bit.
for (const [external, sd] of [[false,false], [true,false], [true,true]]) {
  const radio = {...d, targetId:0x11223344, hwId:'RAK4631', nrf:true, external, sd, codecs:13};
  const delta = {...info, targetId:radio.targetId, hwId:radio.hwId, flags:2, signed:true, codecId:3};
  assert(checks.validate(delta, radio, true));
  assert.throws(() => checks.validate(delta, {...radio, codecs:5}, true), /codec/);
  assert.throws(() => checks.validate(delta, radio, false), /trusted/);
  const unsigned = {...delta, flags:0, signed:false};
  assert(checks.validate(unsigned, radio, false));
  assert(checks.validate({...unsigned, codecId:2}, radio, false));
  assert.throws(() => checks.validate(delta, {...radio, nrf:false}, true));
}
