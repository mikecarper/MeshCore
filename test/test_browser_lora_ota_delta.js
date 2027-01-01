'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const delta = require('../docs/_javascript/lora_ota_delta.js');

function nrfImage(version, flags=0, app=0x26000, hwId="board", body=Buffer.alloc(16000,0xA4), targetId=0x12345678) {
  const record=Buffer.alloc(24), end=Buffer.alloc(56);
  record.write('mOTALay1');record[8]=1;record[9]=flags;record.writeUInt16LE(24,10);record.writeUInt32LE(app,12);
  record.writeUInt32LE(flags===2?0xD4000:flags===12?0xE0000:0xED000,16);record.writeUInt32LE(flags===2?0xD4000:0xED000,20);
  const b=Buffer.concat([body,record]);end.write('EndF');end.writeUInt32LE(b.length,4);
  crypto.createHash('sha256').update(b).digest().copy(end,8,0,8);end.writeUInt32LE(version,16);end.writeUInt32LE(targetId,20);end.write(hwId,24);
  return Buffer.concat([b,end]);
}

test('reconstructs every encoded and CRLE-compressed patch before use', () => {
  for (let n = 1; n <= 100; n++) {
    const base = crypto.createHash('sha256').update(String(n)).digest();
    const target = Buffer.concat([base.subarray(0, n % 31), Buffer.from([n]), base.subarray(n % 31)]);
    const patch = delta.sequential(base, target);
    assert.deepEqual(Buffer.from(delta.applySequential(base, patch)), target);
    assert.throws(() => delta.applySequential(base, patch.subarray(0, patch.length - 1)));
  }
  assert.throws(() => delta.applySequential(new Uint8Array([1]), Uint8Array.of(0,1)), /Invalid/);
  assert.throws(() => delta.sequential(new Uint8Array(), new Uint8Array([1])), /size/);
});

test('nRF52 generation requires exact layouts, confirmed stage, and space', async () => {
  const base=nrfImage(0x01120001),target=nrfImage(0x01120002);
  await assert.rejects(delta.buildInPlaceDelta(base,target),/staging ceiling/);
  await assert.rejects(delta.buildInPlaceDelta(base,target,{runtimeStageCeiling:0x28000}),/workspace/);
  await assert.rejects(delta.buildInPlaceDelta(base,nrfImage(0x01120002,2),{runtimeStageCeiling:0xED000}),/layouts differ/);
  await assert.rejects(delta.buildInPlaceDelta(base,nrfImage(0x01120002,4),{runtimeStageCeiling:0xED000}),/layouts differ/);
  const autoBase=nrfImage(0x01120001,32),autoTarget=nrfImage(0x01120002,32);
  await assert.rejects(delta.buildInPlaceDelta(autoBase,autoTarget,{runtimeStageCeiling:0xED000}),/confirmed internal/);
  assert.equal((await delta.buildInPlaceDelta(autoBase,autoTarget,{runtimeStageCeiling:0xED000,runtimeStorage:'internal'})).blob[64],2);
  const result=await delta.buildInPlaceDelta(base,target,{runtimeStageCeiling:0xED000});
  assert.equal(result.blob[64],2);
  assert.deepEqual(Buffer.from(delta.applyInPlace(base,result.payload)),target);
  assert.throws(()=>delta.applyInPlace(base,result.payload.subarray(0,result.payload.length-1)));
});

test('QSPI requires confirmed apply and capacity and never emits unsigned SD packages', async () => {
  for (const flags of [4,12,32,48]) {
    const base=nrfImage(0x01120001,flags),target=nrfImage(0x01120002,flags);
    await assert.rejects(delta.buildInPlaceDelta(base,target,{runtimeStorage:'qspi'}),/Confirm QSPI/);
    await assert.rejects(delta.buildInPlaceDelta(base,target,{runtimeStorage:'qspi',runtimeQspiApply:true,runtimeStorageBytes:1}),/capacity/);
    const result=await delta.buildInPlaceDelta(base,target,{runtimeStorage:'qspi',runtimeQspiApply:true,runtimeStorageBytes:1024*1024});
    assert.equal(result.blob[64],2);assert.deepEqual(Buffer.from(delta.applyInPlace(base,result.payload)),target);
  }
  const base=nrfImage(0x01120001,1),target=nrfImage(0x01120002,1);
  await assert.rejects(delta.buildInPlaceDelta(base,target,{runtimeStorage:'sd',runtimeQspiApply:true,runtimeStorageBytes:1024*1024}),/Unsupported/);
});

test('RAK4631 adaptive QSPI packages leave the rollback journal outside the workspace', async () => {
  const base = nrfImage(0x01120001, 48, 0x26000, 'RAK4631');
  const target = nrfImage(0x01120002, 48, 0x26000, 'RAK4631');
  const storage = {runtimeStorage:'qspi', runtimeQspiApply:true, runtimeStorageBytes:2*1024*1024};
  await assert.rejects(
    delta.buildInPlaceDelta(base, target, {...storage, memorySize:0xED000-0x26000}),
    /Invalid requested in-place workspace/);
  const result = await delta.buildInPlaceDelta(base, target, {...storage, memorySize:0xEC000-0x26000});
  assert.deepEqual(Buffer.from(delta.applyInPlace(base, result.payload)), target);
});

test('an oversized in-place delta needs a live estimate and uses only the necessary overflow', async () => {
  const base=nrfImage(0x01130002,48);
  const body=Buffer.alloc(696240);
  crypto.createHash('shake256',{outputLength:190000}).update('staging test').digest().copy(body);
  const target=nrfImage(0x01130003,48,0x26000,'board',body);
  const opts={runtimeStageCeiling:0xED000,runtimeStorage:'internal',blockSize:2048,
    runtimeHybridRam:'OTA RAM: hybrid=1 abi=1 record=72 arena=65536'};
  await assert.rejects(delta.buildInPlaceDelta(base,target,opts),e=>e.code==='OTA_DELTA_SPACE');
  const result=await delta.buildInPlaceDelta(base,target,
    {...opts,runtimeHybridRam:opts.runtimeHybridRam+' spill=20480'});
  assert.equal(result.memorySize,0xaa000);
  assert.equal(result.capacityBytes,200*1024);
  assert.equal(result.stagedFlashBytes,116*1024);
  assert.equal(result.spillBytes,result.blob.length-180*1024);
  assert.ok(result.spillBytes>0 && result.spillBytes<=20480);
  assert.deepEqual(Buffer.from(delta.applyInPlace(base,result.payload)),target);
});

for (const [targetId,marker,preapp] of [[0x5A340100,'MCRFSD24',98304],[0x5A340110,'MCRFSD37',151552]])
test('signed '+marker+' generation uses only live preapp pages and rechecks signed geometry on import',async()=>{
  const mota=require('../docs/_javascript/lora_ota_package.js');
  const checks=require('../docs/_javascript/lora_ota_checks.js');
  const hwId='RAK_3401';
  const image=(version,body)=>nrfImage(version,16,0x26000,hwId,body,targetId);
  const base=image(0x01130002,Buffer.from(marker+'A'.repeat(128)));
  const body=Buffer.alloc(712704-80,0x42);
  body.write(marker);
  crypto.createHash('shake256',{outputLength:168*1024+preapp}).update('next').digest().copy(body,8);
  const target=image(0x01130003,body);
  const ram='OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=8192';
  const options={runtimeStageCeiling:0xED000,runtimeStorage:'internal',blockSize:2048,
    runtimeHybridRam:ram+' preapp='+preapp,willSign:true};
  await assert.rejects(delta.buildInPlaceDelta(base,target,{...options,willSign:false}),/signing key/);
  await assert.rejects(delta.buildInPlaceDelta(image(0x01130002,Buffer.from('MCRFSD23')),target,options),/marker/);
  await assert.rejects(delta.buildInPlaceDelta(base,target,{...options,runtimeHybridRam:ram}),/172 KiB/);
  const mismatch=ram+' preapp='+(preapp===151552?98304:151552);
  await assert.rejects(delta.buildInPlaceDelta(base,target,{...options,runtimeHybridRam:mismatch}),/GP24|GP37/);
  const built=await delta.buildInPlaceDelta(base,target,options);
  assert.equal(built.capacityBytes,172*1024+preapp);
  if (targetId === 0x5A340110) {
    const extra={...options,runtimeHybridRam:options.runtimeHybridRam+' lowram=20480'};
    await assert.rejects(delta.buildInPlaceDelta(base,target,extra),/marker/);
    const next=Buffer.from(body);
    next.write('MCRFLR20',32);
    const more=await delta.buildInPlaceDelta(image(0x01130002,Buffer.from(marker+' MCRFLR20')),
      image(0x01130003,next),extra);
    assert.equal(more.capacityBytes,built.capacityBytes+20480);
  }
  assert.ok(built.blob.length>168*1024+preapp && built.blob.length<=built.capacityBytes);
  assert.deepEqual(Buffer.from(delta.applyInPlace(base,built.payload)),target);
  const unsigned=await mota.parseMota(built.blob);
  assert.throws(()=>delta.gpPlan(unsigned,target),/signed/);
  const subtle=crypto.webcrypto.subtle, key=await subtle.generateKey('Ed25519',false,['sign','verify']);
  const signed=await mota.signMota(unsigned,{privateKey:key.privateKey,
    publicKey:new Uint8Array(await subtle.exportKey('raw',key.publicKey))});
  const plan=delta.gpPlan(signed,target);
  assert.equal(plan.fromSize,base.length);
  assert.equal(plan.memorySize,712704);
  const status='OTA | hw=RAK_3401 | target:'+targetId.toString(16)+' | bl:apply';
  const self='self body=160 image='+base.length+' base_hash='+checks.hex(signed.baseHash)+
    ' | maxblk:2048 | bootloader: apply OK (abi=3 codecs=0x5 stage=ED000) | est:500K';
  const dest=checks.destination(status,self,'1.19.0.2');
  // Codec 2 metadata can match the receiver. The import plan above and an
  // explicit signer check must still reject the unsigned file.
  assert.equal(checks.validate(unsigned,dest,false),true);
  await assert.rejects(mota.parseMota(unsigned.blob,{expectedSigner:signed.signer}),/signer is not the expected key/);
  assert.throws(()=>checks.validate(signed,dest,false),/trusted/);
  assert.equal(checks.validate(signed,dest,true),true);
  checks.validateInternalPlan(plan,signed,status,self,dest,null,options.runtimeHybridRam);
  assert.throws(()=>checks.validateInternalPlan(plan,signed,status,self,dest,null,ram),/space/);
  assert.throws(()=>checks.validateInternalPlan({...plan,fromSize:100},signed,status,self,dest,null,options.runtimeHybridRam),/GP24|GP37/);
});

test('S113 deltas require S113 on both sides of the update', async () => {
  const base = nrfImage(0x01120001, 16, 0x1C000);
  const target = nrfImage(0x01120002, 16, 0x1C000);
  const options = {runtimeStageCeiling: 0xED000};
  const result = await delta.buildInPlaceDelta(base, target, options);
  assert.deepEqual(Buffer.from(delta.applyInPlace(base, result.payload)), target);
  for (const start of [0x26000, 0x27000]) {
    await assert.rejects(delta.buildInPlaceDelta(base, nrfImage(0x01120002, 16, start), options), /layouts differ/);
    await assert.rejects(delta.buildInPlaceDelta(nrfImage(0x01120001, 16, start), target, options), /layouts differ/);
  }
});

test('role-bound hybrid deltas keep the application ID through signing and resume',async()=>{
  const packages=require('../docs/_javascript/lora_ota_package.js');
  const roleBoard=0x5A463120, targetId=0x29A0DA19;
  function image(version, board=roleBoard) {
    const body=Buffer.alloc(16000,0x41);
    body.write('MCRFSD37 MCRFPK06');
    body.writeUInt32LE(board,body.length-16);
    body.writeUInt32LE(targetId,body.length-12);
    body.write('MCTail18',body.length-8);
    return nrfImage(version,48,0x26000,'RAK4631',body,targetId);
  }
  const base=image(0x01130002), target=image(0x01130003);
  const options={runtimeStorage:'internal',runtimeStageCeiling:0xED000,willSign:true,roleBoard,
    runtimeHybridRam:'OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=8192 preapp=49152 lowram=20480'};
  await assert.rejects(delta.buildInPlaceDelta(base,image(0x01130003,0x5A340120),options),/recovery board/);
  await assert.rejects(delta.buildInPlaceDelta(base,target,{...options,willSign:false}),/signing key/);
  const result=await delta.buildInPlaceDelta(base,target,options);
  const subtle=crypto.webcrypto.subtle, key=await subtle.generateKey('Ed25519',false,['sign','verify']);
  const signed=await packages.signMota(await packages.parseMota(result.blob),{privateKey:key.privateKey,
    publicKey:new Uint8Array(await subtle.exportKey('raw',key.publicKey))});
  assert.equal(signed.targetId,targetId);
  const plan=delta.gpPlan(signed,target,roleBoard);
  assert.equal(plan.roleBoard,roleBoard);
  assert.equal(plan.packMarker,'MCRFPK06');
  assert.deepEqual(Buffer.from(delta.applyInPlace(base,signed.payload)),target);
});
