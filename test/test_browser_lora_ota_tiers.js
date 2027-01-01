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

test('GAT562 30S and Tower V2 keep distinct Zephyr pins and require internal staging', () => {
  for (const [targetId,hwId,resident,mid,hash] of [
      [0x5A056210,'GAT562_30S_Mesh_Kit','RESIDENT_GAT562_30S','c6908727',
       'f6f818944756b5f5e532dd954df2be353e654d2ecbe852f47fcf4418c786197f'],
      [0x5A000210,'Heltec_tower_v2','RESIDENT_TOWER_V2','76e75024',
       '291a8262351e10ecd2abdbb5c1606f6f00069a8d5f1f15948e7155e377e9c053']]) {
    const o = sample(276*K);
    Object.assign(o.dest,{targetId,hwId});
    Object.assign(o.info,{targetId,hwId});
    const {zephyr,s140} = o.residentFiles;
    Object.assign(s140,{targetId:targetId+2,hwId:resident});
    Object.assign(zephyr,{targetId:targetId+1,hwId:resident});
    assert.equal(plan({...o,override:'gp24'}).selected,null);
    Object.assign(zephyr,{merkleRoot:Buffer.from(mid,'hex'),imageHash:Buffer.from(hash,'hex')});
    assert.equal(plan({...o,override:'gp24'}).selected.id,'gp24');
    assert.equal(plan({...o,override:'gp37'}).selected.id,'gp37');
    assert.throws(()=>plan({...o,dest:{...o.dest,sd:true}}),/internal/);
    assert.throws(()=>plan({...o,dest:{...o.dest,external:true}}),/internal/);
    s140.hwId='RESIDENT_T096';
    assert.equal(plan(o).selected,null);
  }
});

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

test('a stack change keeps the settings gain in the projected RAM reply', async t => {
  const resident = require('../docs/_javascript/lora_ota_resident.js');
  // Supply already parsed stack metadata. Still check both install hashes and
  // the selected board, stack, Merkle root and image hash through prepare().
  t.mock.method(mota, 'parseResidentMota', async info => info);
  for (const [override, pages] of [['gp24',24], ['gp37',37]]) {
    const live = sample((184 + pages * 4) * K);
    const inputs = Object.entries(live.residentFiles).map(([residentKind,file]) => ({
      size:file.blob.length, arrayBuffer:async () => ({...file,residentKind})
    }));
    const pins = Object.entries(live.residentFiles).map(([name,file]) =>
      name+'='+createHash('sha256').update(file.blob).digest('hex')).join(' ');
    const job = {info:live.info, inplacePlan:live.plan, link:{}, async remote(cmd) {
      if(cmd==='ota resident pins')return pins;
      assert.equal(cmd,'ota defrag');
      return 'defrag spill=24576 after=28672';
    }};
    const result = await resident.prepare(job,live,{inputs,override,render:()=>{}});
    assert.equal(result.choice.id,override);
    assert.equal(result.projected.ramReply,ram.replace('24576','28672')+' preapp='+pages*4096);
  }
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
  assert.throws(() => plan({...o,info:{...o.info,signer:signer.subarray(1)}}),/GP24\/GP37/);
  // An unsigned app can still use signed recovery files.
  const unsigned = {...o.info,flags:0,signed:false,signer:Buffer.alloc(32)};
  assert.equal(plan({...o,info:unsigned}).selected.id,'gp37');
  assert.throws(() => plan({...o,info:{...o.info,imageSize:696*K+1}}),/GP24\/GP37/);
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

test('a stack swap needs the matched packages, including the exact original S140', () => {
  const o = sample(), {s140,zephyr} = o.residentFiles;
  assert.equal(plan({...o,residentFiles:{zephyr,s140:{...s140,signed:false,flags:1}}}).selected.id,'gp37');
  for (const edit of [{targetId:s140.targetId+1},{hwId:'RESIDENT_T096'},{signer:Buffer.alloc(32)},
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

test('GP37 lends five RAM pages only with matching recovery and live spill status', () => {
  const o = sample(296*K);
  o.residentReply += ' dfu=1 MCRFLR20';
  Object.assign(o.residentFiles.zephyr, {
    merkleRoot:Buffer.from('7a822467','hex'),
    imageHash:Buffer.from('642775d05f59b164cca602606515c9327c4ae57672104c773eeef321a77f6986','hex')
  });
  assert.deepEqual(plan(o).tiers.map(t=>t.capacityBytes/K),[180,296,348]);
  assert.equal(plan({...o,override:'gp24'}).selected.id,'gp24');
  for (const [id, limit] of [['normal',180],['gp24',296],['gp37',348]]) {
    const choice = n => plan({...o,info:sample(n).info,override:id}).selected;
    assert.equal(choice(limit*K).id,id);
    assert.equal(choice(limit*K+1),null);
  }
  assert.equal(plan({...o,info:sample(348*K).info,gfsk:true}).selected,null);
  const z = {...o,ramReply:ram+' preapp=98304 lowram=20480',
    residentReply:o.residentReply.replace('s140 loan=off preapp=0','zephyr loan=off preapp=98304')};
  assert.equal(profile(z).normalRamReply,ram);
  assert.equal(plan(z).selected.id,'gp24');
  assert.throws(()=>profile({...z,ramReply:ram+' preapp=98304'}),/ota resident/);
  assert.throws(()=>profile({...z,residentReply:z.residentReply.replace(' MCRFLR20','')}),/ota resident/);
  assert.throws(()=>profile({...z,ramReply:ram+' preapp=98304 lowram=24576'}),/RAM/);
});

test('a 296 KiB GP37 update includes the return trip and both intermediate transfers',()=>{
  const o=sample(296*K);
  o.residentReply+=' dfu=1 MCRFLR20';
  Object.assign(o.residentFiles.zephyr,{
    merkleRoot:Buffer.from('7a822467','hex'),
    imageHash:Buffer.from('642775d05f59b164cca602606515c9327c4ae57672104c773eeef321a77f6986','hex')
  });
  const direct=plan(o);
  assert.equal(direct.selected.rfTransmissions,3220);
  assert.equal(direct.tiers.find(t=>t.id==='gp24').rfTransmissions,3602);
  const via=plan({...o,steps:[sample(150*K),sample(150*K)]}).selected;
  assert.equal(via.id,'normal');
  assert.equal(via.rfTransmissions,2176);
  assert.equal(plan({...o,steps:[sample(150*K),sample(181*K)]}).selected.id,'gp37');
});

test('SD04 and SD05 only offer matching local packing, without radio stack transfers',()=>{
  for(const extended of [false,true]){
    const size=extended?248:228;
    const o=sample(size*K);
    o.residentFiles={};
    o.plan.packMarker=extended?'MCRFPK05':'MCRFPK04';
    o.residentReply='resident=s140 loan=off preapp=0'+(extended?' lowram=0':'')+
      ' restore=local MCRFSD37 '+o.plan.packMarker;
    const result=plan(o);
    assert.deepEqual(result.tiers.map(t=>t.id),['normal','packed']);
    assert.equal(result.selected.capacityBytes,size*K);
    assert.equal(result.selected.requiresPack,true);
    assert.equal(result.selected.requiresRestore,false);
    assert.deepEqual(result.selected.transfers.map(t=>t.kind),['app']);
    assert.equal(plan({...o,info:sample(size*K+1).info}).selected,null);
    assert.equal(plan({...o,info:sample(180*K).info}).selected.id,'normal');
    for(const override of ['normal','gp24','gp37'])assert.equal(plan({...o,override}).selected,null);
    assert.throws(()=>plan({...o,plan:{...o.plan,packMarker:undefined}}),/matching local/);
    const packed={...o,ramReply:ram+' preapp=49152'+(extended?' lowram=20480':''),
      residentReply:o.residentReply.replace('s140 loan=off preapp=0','packed loan=on preapp=49152')
        .replace('lowram=0','lowram=20480')};
    assert.equal(plan(packed).selected.requiresPack,false);
    assert.throws(()=>plan({...packed,ramReply:ram}),/disagrees/);
    assert.throws(()=>plan({...packed,residentReply:packed.residentReply.replace('loan=on','loan=off')}),/Invalid local/);
    assert.throws(()=>profile({...packed,dest:{...o.dest,targetId:0x5a056210,hwId:'GAT562_30S_Mesh_Kit'}}),/Invalid local/);
  }
});

test('GP37 requires a matching DFU receiver and restores S140 after the app', () => {
  const o = sample(276*K);
  o.residentReply += ' dfu=1';
  o.override = 'gp24';
  const s140 = o.residentFiles.s140;
  assert.equal(plan(o).selected, null); // A UART probe has no DFU service.
  Object.assign(o.residentFiles.zephyr, {
    merkleRoot:Buffer.from('7a822467','hex'),
    imageHash:Buffer.from('642775d05f59b164cca602606515c9327c4ae57672104c773eeef321a77f6986','hex')
  });
  const swap = plan(o).selected;
  assert.deepEqual(swap.transfers.map(t => t.kind), ['zephyr','app','s140']);
  assert.equal(swap.requiresRestore,true);
  delete o.residentFiles.s140;
  assert.equal(plan(o).selected,null);
  assert.equal(plan({...o,residentReply:status}).selected,null);
  assert.equal(plan({...o,override:'gp37'}).selected,null); // Full loan still needs S140.
  o.residentReply = o.residentReply.replace('s140','zephyr').replace('preapp=0','preapp=98304');
  o.ramReply += ' preapp=98304';
  o.residentFiles = {};
  assert.equal(plan(o).selected,null);
  o.residentFiles = {s140};
  assert.deepEqual(plan(o).selected.transfers.map(t => t.kind), ['app','s140']);
  assert.throws(()=>profile({...o,residentReply:o.residentReply.replace(' tiers=3','')}),/matching/);
});

test('SD06 offers local compression only for its own standard board target',()=>{
  for (const rak of [true,false]) {
    const o=sample(244*K,rak);
    const targetId=rak?0x5A340120:0x5A009620;
    o.info.targetId=o.dest.targetId=targetId;
    o.residentFiles={};
    o.plan.packMarker='MCRFPK06';
    o.residentReply='resident=s140 loan=off preapp=0 lowram=0 restore=local MCRFSD37 MCRFPK06';
    assert.equal(plan(o).selected.requiresPack,true);
    assert.throws(()=>plan({...o,residentReply:o.residentReply.replace('PK06','PK05')}),/compression profile/);
  }
});

test('SD06 role needs matching hardware, EndF, recovery board and live status',()=>{
  const checks=require('../docs/_javascript/lora_ota_checks.js');
  const o=sample(244*K);
  o.info.targetId=o.dest.targetId=0x2FA509C1;
  const board=0x5A340120, image=Buffer.alloc(256), tail=image.subarray(-96);
  tail.writeUInt32LE(board,0);
  tail.writeUInt32LE(o.dest.targetId,4);
  tail.writeUInt32LE(o.dest.targetId,60);
  assert.equal(checks.gpProfile(o.dest.targetId,o.dest.hwId),null);
  assert.equal(checks.roleBoard(image,o.dest.targetId,o.dest.hwId),null);
  for (const marker of ['MCTail18','MCRFRM01']) {
    tail.write(marker,8);
    o.dest.roleBoard=checks.roleBoard(image,o.dest.targetId,o.dest.hwId);
    assert.equal(o.dest.roleBoard,board);
    assert.equal(checks.roleBoard(image,o.dest.targetId,'RAK4631'),null);
    for (const pos of [0,4,8,60]) {
      tail[pos]^=1;
      assert.equal(checks.roleBoard(image,o.dest.targetId,o.dest.hwId),null);
      tail[pos]^=1;
    }
    o.residentFiles={};
    o.plan.packMarker='MCRFPK06';
    o.residentReply='resident=s140 loan=off preapp=0 lowram=0 restore=local MCRFSD37 MCRFPK06';
    for (const flags of [16,48]) {
      o.plan.layoutFlags=flags;
      assert.equal(plan(o).selected.requiresPack,true);
    }
    assert.throws(()=>plan({...o,residentReply:'ERR unsupported'}));
    for (const storage of [{external:true},{sd:true},{external:true,sd:true}])
      assert.throws(()=>plan({...o,dest:{...o.dest,...storage}}),/internal nRF52/);
    assert.throws(()=>plan({...o,plan:{...o.plan,layoutFlags:20}}));
  }
});

test('S140 6.1.1 role receivers share the S140 version but require distinct recovery boards',()=>{
  const checks=require('../docs/_javascript/lora_ota_checks.js');
  for (const [hwId,board,targetId] of [
    ['heltec_meshpocket_v2',0x5A102020,0x60F39971],
    ['Heltec_mesh_solar',0x5A102120,0x42CDF225],
    ['heltec_rc52',0x5A102220,0xF52BFF30],
    ['heltec_rc52_without_display',0x5A102220,0x30AA8594],
    ['Heltec_tower_v2',0x5A000220,0x0A9DBBF0],
    ['ThinkNode_M4',0x5A101420,0x4984B8A7],
    ['ThinkNode_M4',0x5A101420,0x4443D1FA],
  ]) {
    const o=sample(244*K);
    Object.assign(o.info,{hwId,targetId});
    Object.assign(o.dest,{hwId,targetId});
    const image=Buffer.alloc(256), tail=image.subarray(-96);
    tail.writeUInt32LE(board,0);
    tail.writeUInt32LE(targetId,4);
    tail.write('MCTail18',8);
    tail.writeUInt32LE(targetId,60);
    o.dest.roleBoard=checks.roleBoard(image,targetId,hwId);
    assert.equal(o.dest.roleBoard,board);
    assert.equal(checks.gpProfile(targetId,hwId,board).app,0x26000);
    o.residentFiles={};
    o.plan.packMarker='MCRFPK06';
    o.residentReply='resident=s140 loan=off preapp=0 lowram=0 restore=local MCRFSD37 MCRFPK06';
    assert.equal(plan(o).selected.requiresPack,true);
    assert.throws(()=>plan({...o,residentReply:o.residentReply.replace('s140','absent')}),/S140 has been removed/);
    for(const other of [0x5A101320,0x5A101420,0x5A100120,0x5A102020,0x5A102120,0x5A102220]){
      if(other===board)continue;
      tail.writeUInt32LE(other,0);
      assert.equal(checks.roleBoard(image,targetId,hwId),null);
      assert.throws(()=>checks.gpProfile(targetId,hwId,other),/Wrong SD06 recovery board/);
    }
  }
});


test('Tower uses the live medium, WM1110 uses S140 7.3.0',()=>{
  const checks=require('../docs/_javascript/lora_ota_checks.js');
  const status='target:0a9dbbf0 hw=Heltec_tower_v2 bl:';
  const self='base_hash=0000000000000000 | maxblk:2048 abi=3 codecs=0x5 | store:';
  for(const media of ['SD','internal']) {
    const d=checks.destination(status+media,self+media+' | bootloader:apply OK','1.19.0');
    assert.equal(d.external,media==='SD');
    assert.equal(d.sd,media==='SD');
  }
  assert.throws(()=>checks.destination(status+'internal',self+'SD | bootloader:apply OK','1.19.0'),/Conflicting/);
  for(const target of [0x4676AB14,0x090E029E]) {
    const profile=checks.gpProfile(target,'wio_wm1110',0x5A102320);
    assert.equal(profile.app,0x27000);
    assert.equal(profile.limit,688*1024);
    assert.throws(()=>checks.gpProfile(target,'wio_wm1110',0x5A000220),/Wrong SD06/);
  }
});
