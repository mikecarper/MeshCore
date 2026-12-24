'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const {createHash} = require('node:crypto');
const mota = require('../docs/_javascript/lora_ota_package.js');
const {Source, wrap} = require('../docs/_javascript/lora_ota_companion_source.js');
const {plan, profile} = require('../docs/_javascript/lora_ota_tiers.js');
const K = 1024, ram = 'OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=24576';
const status = 'resident=s140 loan=off preapp=0 restore=0A058357 MCRFSD37 tiers=3';
const signer = Buffer.alloc(32, 17), sha = '2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695';

// Sizes include all staged metadata. Only the payload goes in DATA frames.
function packet(payloadSize, blockSize = K) {
  const blockCount = Math.ceil(payloadSize / blockSize);
  return {payloadSize, blockSize, blockCount, blob:Buffer.alloc(210 + payloadSize + 4 * blockCount)};
}
function sample(bytes = 200*K, rak = true) {
  const targetId = rak ? 0x5a340110 : 0x5a009610, hwId = rak ? 'RAK_3401' : 'Heltec_t096';
  const dest = {targetId, hwId, nrf:true, maxBlock:2048};
  const layout = {storage:'internal', app:0x26000, fromSize:696*K, memorySize:704*K,
    layoutFlags:16, layoutCeiling:0xED000};
  const blocks = Math.ceil((bytes - 210) / (K + 4));
  const info = {...packet(bytes - 210 - blocks * 4), signed:true, flags:2, codecId:2,
    targetId, hwId, imageSize:696*K, signer};
  assert.equal(info.blob.length, bytes);
  const file = (id, size) => ({...packet(size), isFull:true, signed:true, flags:3, signer,
    baseHash:Buffer.alloc(8), targetId:targetId + id, hwId:rak ? 'RESIDENT_RAK3401' : 'RESIDENT_T096',
    imageSize:size, codecId:0, fwVersion:1});
  const s140 = {...file(2,148*K), imageHash:Buffer.from(sha,'hex'), merkleRoot:Buffer.from('0a058357','hex')};
  const zephyr = {...file(1,52*K), merkleRoot:Buffer.from(rak ? '210f7d49' : '360d997c','hex'),
    imageHash:Buffer.from(rak ? '5918cf060802bf979abd2159a02f72f134ca4bab01bb793cfae0081da0c067b4' :
      'eee08c323e08f7af3887efc657a9503b5131ca07cc3c11b056f7a7337bde04cd','hex')};
  return {dest, plan:layout, info, ramReply:ram, residentReply:status,
    residentFiles:{s140,zephyr}, gfsk:false};
}

test('live spill includes the two rewrite pages once, using actual patch geometry for every tier', () => {
  for (const [spill, expected] of [[8192,164],[20480,176],[24576,180],[32768,188]]) {
    const result = plan({...sample(), ramReply:ram.replace('24576',spill)});
    assert.deepEqual(result.tiers.map(t => t.capacityBytes / K), [expected,expected+96,expected+148]);
  }
  for (const limit of [180,276,328]) {
    const index = [180,276,328].indexOf(limit);
    assert.equal(plan(sample(limit*K)).tiers[index].fits,true);
    assert.equal(plan(sample(limit*K+1)).tiers[index].fits,false);
  }
  assert.equal(plan(sample(328*K+1)).selected,null);
  const o = sample();
  o.plan.memorySize += 4096;
  assert.deepEqual(plan(o).tiers.map(t => t.capacityBytes/K),[152,0,0]);
  assert.equal(plan(o).selected,null);
  o.plan.memorySize = 704*K;
  o.plan.fromSize -= 4096;
  o.plan.memorySize -= 4096;
  assert.deepEqual(plan(o).tiers.map(t => t.capacityBytes/K),[184,280,332]);
  o.plan.fromSize += 4096;
  assert.throws(() => plan(o), /workspace/);
});

test('stock loaders never offer a resident swap, and older paired loaders show only their actual modes', () => {
  const stock = sample(180*K);
  stock.dest.targetId = stock.info.targetId = 0x2fa509c1;
  delete stock.residentReply;
  assert.deepEqual(plan(stock).tiers.map(t => t.id),['normal']);
  assert.equal(plan({...stock,override:'gp37'}).selected,null);
  assert.throws(() => plan({...stock,ramReply:ram+' preapp=151552'}), /profile/);
  const old = sample();
  old.residentReply = status.replace(' tiers=3','');
  assert.deepEqual(plan(old).tiers.map(t => t.id),['normal','gp37']);
  old.dest.targetId = old.info.targetId = 0x5a340100;
  old.residentReply = 'resident=s140 preapp=0 next=5A340101 MCRFSD24';
  assert.equal(plan(old).selected,null);
  old.residentReply = 'resident=zephyr preapp=98304 next=5A340102 MCRFSD24';
  old.ramReply += ' preapp=98304';
  old.residentFiles = {};
  const chosen = plan(old).selected;
  assert.equal(chosen.id,'gp24');
  assert.deepEqual(chosen.transfers.map(t => t.kind), ['app']);
  assert.equal(chosen.requiresRestore,false);
});

test('require matching live board, layout, stack and loan state', () => {
  const o = sample();
  for (const reply of ['',status+' tiers=3',status.replace('37','24'),status.replace('loan=off','loan=on'),
                       status.replace('0A058357','0A058358'),status.replace('s140','absent')])
    assert.throws(() => plan({...o,residentReply:reply}), /ota resident/);
  assert.throws(() => plan({...o,ramReply:ram+' preapp=151552'}),/ota resident/);
  assert.throws(() => plan({...o,ramReply:ram+' spill=24576'}),/RAM capability/);
  assert.throws(() => plan({...o,dest:{...o.dest,hwId:'Heltec_t096'}}),/hardware/);
  assert.throws(() => plan({...o,info:{...o.info,signed:false}}),/signed/);
  assert.throws(() => plan({...o,info:{...o.info,imageSize:696*K+1}}),/workspace|signed/);
  o.residentReply = '> '+status.replace('loan=off preapp=0','loan=on preapp=151552');
  o.ramReply += ' preapp=151552';
  assert.equal(profile(o).normalRamReply,ram);
  assert.equal(plan(o).selected.requiresLoan,false);
  assert.equal(plan(o).selected.requiresRestore,true);
  assert.equal(plan({...o,gfsk:true}).selected.requiresLoanOff,true);
});

test('compare complete routes, skip a full loan on GFSK in Auto and honor an explicit choice', () => {
  const o = sample();
  const auto = plan(o).selected;
  assert.equal(auto.id,'gp37');
  assert.equal(auto.requiresLoan,true);
  assert.deepEqual(auto.transfers.map(t => t.kind), ['app','s140']);
  assert.equal(auto.transfers[1].estimate.logicalPackets,1078); // 888 DATA, 148 proofs, 39 REQ, 3 manifest
  const partial = plan({...o,override:'gp24'}).selected;
  assert.equal(partial.requiresSwap,true);
  assert.deepEqual(partial.transfers.map(t => t.kind),['zephyr','app','s140']);
  assert.equal(partial.logicalPackets - auto.logicalPackets,382);
  assert.equal(plan({...o,gfsk:true}).selected.id,'gp24');
  for (const gfsk of [true,undefined]) {
    const large = {...sample(280*K),gfsk};
    assert.equal(plan(large).selected,null);
    assert.match(plan(large).tiers[2].reason,/GFSK/);
    assert.equal(plan({...large,override:'gp37'}).selected.id,'gp37');
    assert.equal(plan({...large,override:'gp37',residentFiles:{}}).selected,null);
    assert.equal(plan({...sample(328*K+1),gfsk,override:'gp37'}).selected,null);
  }
  assert.equal(plan({...o,override:'normal'}).selected,null);
  assert.throws(() => plan({...o,override:'unsafe'}), /tier/);
  const small = plan(sample(180*K)).selected;
  assert.equal(small.id,'normal');
  assert.equal(small.requiresRestore,false);
  const cheaper = plan({...o,steps:[sample(150*K),sample(150*K)]}).selected;
  assert.equal(cheaper.id,'normal');
  assert.equal(cheaper.transfers.length,2);
  assert.ok(cheaper.logicalPackets < auto.logicalPackets);
  assert.equal(plan({...o,steps:[sample(180*K),sample(180*K)]}).selected.id,'gp37');
});

test('existing GP37 Zephyr or absent stack still pays for returning S140', () => {
  const o = sample(200*K,false);
  o.residentReply = status.replace('s140','zephyr').replace('preapp=0','preapp=98304');
  o.ramReply += ' preapp=98304';
  delete o.residentFiles.zephyr;
  const chosen = plan(o).selected;
  assert.equal(chosen.id,'gp24');
  assert.equal(chosen.requiresSwap,false);
  assert.deepEqual(chosen.transfers.map(t => t.kind),['app','s140']);
  assert.equal(chosen.transfers[1].estimate.logicalPackets,1114); // T096 uses pipeline 2
  assert.equal(plan({...o,override:'gp37'}).selected,null);
  o.residentReply = status.replace('s140','absent').replace('preapp=0','preapp=151552');
  o.ramReply = ram+' preapp=151552';
  assert.equal(plan(o).selected.requiresLoan,false);
  assert.deepEqual(plan(o).selected.transfers.map(t => t.kind),['app','s140']);
  delete o.residentFiles.s140;
  assert.equal(plan(o).selected,null);
});

test('a stack swap needs the matched, signed packages, including the exact original S140', () => {
  const o = sample(), {s140,zephyr} = o.residentFiles;
  for (const edit of [{signed:false},{targetId:s140.targetId+1},{hwId:'RESIDENT_T096'},{signer:Buffer.alloc(32)},
      {imageHash:Buffer.alloc(32)},{merkleRoot:Buffer.alloc(4)},{fwVersion:2},{baseHash:Buffer.alloc(8,1)}])
    assert.equal(plan({...o,residentFiles:{zephyr,s140:{...s140,...edit}}}).selected,null);
  assert.equal(plan({...o,residentFiles:{s140},gfsk:true}).selected,null);
  assert.equal(plan({...o,override:'gp24',residentFiles:{s140,zephyr:{...zephyr,imageHash:Buffer.alloc(32)}}}).selected,null);
  assert.equal(plan({...sample(200*K,false),override:'gp24'}).selected.id,'gp24');
  assert.equal(plan({...o,residentFiles:{s140}}).selected.id,'gp37');
  assert.equal(plan({...o,residentFiles:{zephyr}}).selected,null);
  assert.equal(plan({...sample(160*K),residentFiles:{}}).selected.id,'normal');
  assert.equal(plan({...sample(160*K),override:'gp37',residentFiles:{}}).selected,null);
});

// Cross-check the estimator against real browser-source frames on a clean
// channel. Packet shapes depend on payload size and block count, not content.
async function frames({payloadSize,blockSize}, width) {
  const image = Buffer.alloc(payloadSize), end = image.subarray(-56);
  end.write('EndF'); end.writeUInt32LE(payloadSize-56,4);
  createHash('sha256').update(image.subarray(0,-56)).digest().copy(end,8,0,8);
  end.writeUInt32LE(1,16); end.writeUInt32LE(0x5a340110,20); end.write('RAK_3401',24);
  const info = await mota.parseMota(await mota.buildFullMota(image,{blockSize}));
  const source = await Source.create(info,'f'.repeat(64)), packets = [];
  async function request(type,args) {
    const frame = wrap(Uint8Array.of(type,...source.mid,...args));
    packets.push(frame,...await source.replies(frame));
  }
  await request(4,[255,255]);
  let block = 0, flight = 1;
  while (block < info.blockCount) {
    const args = [];
    for (let i=0; i<flight && block<info.blockCount; i++,block++)
      args.push(block & 255,block >> 8,255,blockSize > 1024 ? 0xaf : 0x9f);
    await request(6,args);
    flight = Math.min(flight+1,width);
  }
  return packets;
}

test('wire totals match the Companion source for odd blocks, 2 KiB fragments, manifests and both stack files', async () => {
  const o = sample();
  Object.assign(o.info,packet(200*K+172,2*K));
  const selected = plan({...o,override:'gp24'}).selected;
  const packets = (await Promise.all(selected.transfers.map(t => frames(t.info,4)))).flat();
  assert.equal(selected.logicalPackets,packets.length);
  assert.equal(selected.radioDataBytes,packets.reduce((n,p) => n+p.length,0));
  assert.equal(plan({...o,relays:2,override:'gp24'}).selected.rfTransmissions,3*packets.length);
  const compressed = sample(1024 + 171 + 210 + 8);
  compressed.info.encodedBlockSizes = [171,170];
  const result = plan({...compressed,caps:{wireProfile:'v2',pipeline:4,deflate:true}});
  assert.equal(result.selected.transfers[0].estimate.counts.data,2);
});
