'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const resident = require('../docs/_javascript/lora_ota_resident.js');
const packages = require('../docs/_javascript/lora_ota_package.js');
const checks = require('../docs/_javascript/lora_ota_checks.js');
const dest = {targetId:0x5a340110, hwId:'RAK_3401', baseHash:'12345678abcdef00'};
const digest = bytes=>crypto.createHash('sha256').update(bytes).digest();
const noWait = async()=>{};

// A synthetic signed full stack has no application EndF. A signature alone
// does not qualify it for transfer without the independent loader pin.
function signedStack(target=dest.targetId, residentId='RESIDENT_RAK3401'){
  const {privateKey,publicKey}=crypto.generateKeyPairSync('ed25519');
  const signer=publicKey.export({type:'spki',format:'der'}).subarray(-32);
  const payload=Buffer.alloc(53248,19),blob=Buffer.alloc(53666);
  blob.write('mOTA');blob.writeUInt32LE(blob.length,4);
  blob.set([2,3,18],8);blob.writeUInt32LE(target+1,11);
  blob.writeUInt32LE(1,15);blob.writeUInt32LE(payload.length,19);
  blob.writeUInt32LE(payload.length,23);blob[27]=10;
  blob.set(digest(payload),32);blob.write(residentId,65);
  blob.set(signer,105);blob.fill(255,201,205);
  blob.set(payload,413);blob.write('vk496',blob.length-5);
  let level=Array.from({length:52},(_,i)=>digest(payload.subarray(i*1024,(i+1)*1024)).subarray(0,4));
  blob.set(Buffer.concat(level),205);
  while(level.length>1){
    const next=[];
    for(let i=0;i<level.length;i+=2)next.push(i+1===level.length?level[i]:
      digest(Buffer.concat(level.slice(i,i+2))).subarray(0,4));
    level=next;
  }
  blob.set(level[0],28);blob.set(crypto.sign(null,blob.subarray(8,137),privateKey),137);
  return {signer,blob};
}
test('field-only stack imports require exact hardware, target and resident ID',async()=>{
  for(const [targetId,hwId,id] of [[0x5A056210,'GAT562_30S_Mesh_Kit','RESIDENT_GAT562_30S'],
                                  [0x5A000210,'Heltec_tower_v2','RESIDENT_TOWER_V2']]){
    const board={targetId,hwId};
    const {blob,signer}=signedStack(targetId,id);
    assert.equal((await packages.parseResidentMota(blob,board,signer)).hwId,id);
    for(const other of [{targetId,hwId:'Heltec_t096'},{targetId:targetId-16,hwId}])
      await assert.rejects(packages.parseResidentMota(blob,other,signer),/paired GP37/);
    const wrong=signedStack(targetId,'RESIDENT_T096');
    await assert.rejects(packages.parseResidentMota(wrong.blob,board,wrong.signer),/does not match/);
  }
});
test('resident parser checks signature and board, leaving app imports strict',async()=>{
  const {blob,signer}=signedStack();
  await assert.rejects(packages.parseMota(blob),/EndF/);
  const info=await packages.parseResidentMota(blob,dest,signer);
  assert.equal(info.residentKind,'zephyr');
  await assert.rejects(packages.parseResidentMota(blob,{hwId:'Heltec_t096',targetId:0x5a009610},signer),/does not match/);
  await assert.rejects(packages.parseResidentMota(blob,dest,Buffer.alloc(32)),/signer/);
  const file=new Blob([blob]);
  const files=await resident.files([file],dest,signer);
  await assert.rejects(resident.files([file,file],dest,signer),/one file/);
  const pins=hash=>({remote:async c=>{assert.equal(c,'ota resident pins');return 's140='+'0'.repeat(64)+' zephyr='+hash;}});
  await resident.checkPins(pins(files.zephyr.digest.toUpperCase()),files);
  await assert.rejects(resident.checkPins(pins('f'.repeat(64)),files),/hash/);
  blob[201]=0;await assert.rejects(packages.parseResidentMota(blob,dest,signer),/approval/);
  blob[201]=255;blob[502]^=1;
  await assert.rejects(packages.parseResidentMota(blob,dest,signer),/hash/);
});
function transfer(kind,states){
  const mid=kind==='s140'?'0a058357':'210f7d49';
  const info={residentKind:kind,merkleRoot:Buffer.from(mid,'hex'),blob:new Uint8Array(100),digest:'a'.repeat(64)};
  const log=[];
  const job={info:dest,requireActive(){},link:{
    serve:async f=>{assert.equal(info,f);log.push('serve');},stopServing:async()=>log.push('stop'),
    resetRemoteSession:async()=>log.push('reset')},
    planRebootChannel:async()=>({change:true}),reconnectChannel:async()=>log.push('reconnect'),
    readDownload:async()=>{
      const state=states.shift();
      if(state==='timeout')throw Error('reply timed out');
      if(!state)throw Error('unexpected read');
      return {state,id:state==='other'?'44445555':mid};
    },
    remote:async command=>{
      log.push(command);
      if(command==='ota status')return 'OTA | this fw 12345678 (696K) hw=RAK_3401 | target:5A340110 | maxblk:2048 | bl:apply blrc:B8 | no download | serving:off (0) | keys:1 | env:?';
      if(command==='ota self')return 'self body=712648 image=712704 base_hash='+dest.baseHash+' | maxblk:2048 | bootloader: apply OK (abi=3 codecs=0x4 stage=ED000) | est:176K';
      if(command==='ver')return 'v1.19.0 (Build: 3 Dec 2026)';
      if(command==='ota resident')return 'resident='+kind+' loan=off preapp='+(kind==='s140'?0:98304)+' restore=0A058357 MCRFSD37 tiers=3';
      if(command==='ota ram')return 'OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=20480'+(kind==='s140'?'':' preapp=98304');
      if(command.startsWith('ota resident install '))throw Error('reply timed out');
      return 'OK';
    }};
  return {job,log,run:()=>resident.transferStack(job,info,dest.baseHash,()=>{},noWait)};
}
test('Zephyr transfer approves the full normalized hash once, even if the install reply is lost',async()=>{
  const {log,run}=transfer('zephyr',['idle','idle','active','ready','ready']);
  await run();
  assert.deepEqual(log.slice(0,5),['serve','ota resident pull 210f7d49','stop','ota resident install '+'a'.repeat(64),'reconnect']);
  assert.equal(log.filter(x=>x.startsWith('ota resident install')).length,1);
  assert.equal(log.at(-1),'ota ram');
});
test('auto return serves an existing receiver request and verifies S140 after reboot',async()=>{
  const {log,run}=transfer('s140',['active','active','timeout']);
  await run();
  assert.deepEqual(log.slice(0,4),['serve','stop','reconnect','reset']);
  assert.ok(log.includes('ota resident'));
  assert.equal(log.filter(c=>c.startsWith('ota resident ')).length,0);
});
test('a different update is never replaced by the stack workflow',async()=>{
  const {log,run}=transfer('s140',['idle','other']);
  await assert.rejects(run(),/different update/);
  assert.deepEqual(log,['serve','stop']);
});
test('a short-lived Zephyr report requires the three-tier marker for 24-page GP37 space',()=>{
  const plan={app:0x26000,layoutFlags:16,layoutCeiling:0xED000,memorySize:704*1024,fromSize:696*1024};
  const info={...dest,imageSize:696*1024,signed:true,blob:Buffer.alloc(272*1024)};
  const status='hw=RAK_3401 target:5A340110 bl:apply';
  const self='self body=712648 image=712704 base_hash='+dest.baseHash+' | maxblk:2048 | bootloader: apply OK (abi=3 codecs=0x4 stage=ED000) | est:272K';
  const validate=text=>checks.validateInternalPlan(plan,info,status,self,{...dest,nrf:true,codecs:4},null,
    'OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=20480 preapp=98304',text);
  const reply='resident=zephyr loan=off preapp=98304 restore=0A058357 MCRFSD37';
  assert.throws(()=>validate(reply),/GP24/);
  validate(reply+' tiers=3');
  const wide=reply+' tiers=3 dfu=1 MCRFLR20';
  const check=(bytes,text)=>checks.validateInternalPlan(plan,{...info,blob:Buffer.alloc(bytes)},status,self,
    {...dest,nrf:true,codecs:4},null,'OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=20480 preapp=98304 lowram=20480',text);
  check(292*1024,wide);
  assert.throws(()=>check(292*1024+1,wide));
  assert.throws(()=>check(292*1024,reply+' tiers=3 dfu=1'),/GP24|GP37/);
  const full='OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=20480 preapp=151552 lowram=20480';
  for(const current of ['s140 loan=on','absent loan=on','absent loan=off']) {
    const state='resident='+current+' preapp=151552 restore=0A058357 MCRFSD37 tiers=3 dfu=1 MCRFLR20';
    checks.validateInternalPlan(plan,{...info,blob:Buffer.alloc(344*1024)},status,self,
      {...dest,nrf:true,codecs:4},null,full,state);
  }
});

test('switching bridge ownership waits for a verified reboot, including a lost reply',async()=>{
  for(const enable of [true,false]){
    const {job,log}=transfer('s140',[]);
    const base=job.remote;
    let reads=0;
    job.remote=async cmd=>{
      if(cmd==='ota resident loan '+(enable?'on':'off'))throw Error('reply timed out');
      const reply=await base(cmd);
      if(cmd==='ota resident')reads++;
      const active=reads===1?!enable:enable;
      if(cmd==='ota resident')return (active?reply.replace('loan=off preapp=0','loan=on preapp=151552'):reply)+' dfu=1';
      if(cmd==='ota ram'&&active)return reply+' preapp=151552';
      return reply;
    };
    await resident.changeLoan(job,{dest},{recovery:true,stack:'s140'},enable,async()=>log.push('setup'),()=>{},noWait);
    assert.equal(reads,2);
    assert.equal(log.at(-1),'setup');
    assert.equal(log.filter(x=>x==='reconnect').length,1);
  }
});

test('local packing confirms the new layout, then checks S140 without sending a stack file',async()=>{
  const {job,log}=transfer('s140',[]);
  const read=job.remote;
  let packed=false;
  const base='OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=20480';
  const reply=()=> (packed?'resident=packed loan=on preapp=49152 lowram=20480':
    'resident=s140 loan=off preapp=0 lowram=0')+' restore=local MCRFSD37 MCRFPK05';
  job.remote=async cmd=>{
    if(cmd==='ota resident pack on'){packed=true;log.push('pack');throw Error('reply timed out');}
    if(cmd==='ota resident')return reply();
    if(cmd==='ota ram')return base+(packed?' preapp=49152 lowram=20480':'');
    return read(cmd);
  };
  const target={...dest,nrf:true,maxBlock:2048},K=1024;
  job.inplacePlan={storage:'internal',app:0x26000,fromSize:696*K,memorySize:704*K,layoutFlags:16,
    layoutCeiling:0xED000,packMarker:'MCRFPK05'};
  job.info={...target,signed:true,signer:Buffer.alloc(32),imageSize:696*K,flags:2,codecId:2,
    payloadSize:220*K,blockSize:1024,blob:Buffer.alloc(220*K+210+220*4)};
  const context=await resident.prepare(job,{dest:target,residentReply:reply(),ramReply:base},
    {inputs:[],override:'auto',render:s=>assert.match(s,/Selected - Compress S140 locally/)});
  assert.equal(packed,false);
  assert.equal(context.choice.requiresPack,true);
  assert.equal(context.projected.ramReply,base+' preapp=49152 lowram=20480');
  await resident.changeLoan(job,{dest:target},context.state,true,async()=>log.push('setup'),()=>{},noWait);
  assert.equal(context.projected.residentReply,reply());
  assert.equal(log.filter(s=>s==='pack').length,1);
  assert.equal(log.at(-1),'setup');
  const after=()=>resident.after(job,context,target,()=>{},s=>log.push(s));
  await assert.rejects(after(),/not confirmed/);
  packed=false;
  await after();
  assert.equal(log.at(-1),'Local S140 restoration verified.');
  assert.equal(log.includes('serve'),false);
});

function defragJob(bytes=180*1024,preview='defrag spill=16384 after=28672'){
  const target={...dest,nrf:true,maxBlock:2048,targetId:0x5a463120,hwId:'RAK4631'};
  const ram='OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=';
  const live={dest:target,ramReply:ram+16384,
    residentReply:'resident=s140 loan=off preapp=0 lowram=0 restore=local MCRFSD37 MCRFPK06'};
  const log=[];
  const job={
    link:{},requireActive(){},inspect:async()=>{},
    readDownload:async()=>({state:'idle'}),
    inplacePlan:{storage:'internal',app:0x26000,fromSize:696*1024,memorySize:704*1024,
      layoutFlags:16,layoutCeiling:0xED000,packMarker:'MCRFPK06'},
    info:{...target,signed:true,signer:Buffer.alloc(32),imageSize:696*1024,flags:2,codecId:2,
      payloadSize:bytes-210-4*Math.ceil((bytes-210)/1028),blockSize:1024,blob:Buffer.alloc(bytes)},
    spill:16384,preview,
    async remote(cmd){
      log.push(cmd);
      if(cmd==='ota ram')return ram+job.spill;
      if(cmd==='ota resident')return live.residentReply;
      if(cmd==='ota defrag'){
        if(job.preview instanceof Error)throw job.preview;
        return job.preview;
      }
      if(cmd==='ota defrag apply 28672'){
        if(job.drop)throw Error('reply timed out');
        if(!job.stale)job.spill=28672;
        return 'OK defrag spill=16384 after=28672';
      }
      throw Error('Unexpected command '+cmd);
    }
  };
  const prepare=(override='auto')=>resident.prepare(job,live,{inputs:[],override,render:()=>{}});
  return {job,live,log,prepare,before:plan=>resident.before(job,plan,()=>{},()=>{})};
}

test('ordinary internal and adaptive nRF52 receivers verify reclaimed space without stack commands',async()=>{
  for(const flags of [16,48]){
    const {job,live,log,prepare,before}=defragJob();
    live.dest.targetId=job.info.targetId=0x29a0da19;
    live.residentReply=null;
    job.inplacePlan.layoutFlags=flags;
    delete job.inplacePlan.packMarker;
    const plan=await prepare();
    assert.equal(plan.choice.id,'normal');
    assert.equal(plan.defrag.after,28672);
    await before(plan);
    assert.deepEqual(log,['ota defrag','ota ram','ota defrag','ota defrag apply 28672','ota ram']);
  }
});

test('external storage, routed sessions and legacy folder sessions cannot apply defrag',async()=>{
  for(const mode of ['external','sd','relays','usesUsbFolderFallback']){
    const {job,live,log,prepare}=defragJob();
    if(mode==='relays')job.link.relays=['one'];
    else if(mode==='usesUsbFolderFallback')job.link.usesUsbFolderFallback=true;
    else live.dest[mode]=true;
    await assert.rejects(prepare(),/direct|internal/);
    assert.deepEqual(log,[]);
  }
});

test('SD06 previews a fitting delta without writing, then verifies the physical gain',async()=>{
  const {log,prepare,before}=defragJob();
  const plan=await prepare();
  assert.equal(plan.choice.id,'normal');
  assert.equal(plan.changes,true);
  assert.match(plan.summary,/Defragment settings.*172 to 184 KiB/);
  assert.deepEqual(log,['ota defrag']);
  await before(plan);
  assert.equal(log.filter(c=>c==='ota defrag apply 28672').length,1);
  assert.ok(log.lastIndexOf('ota ram')>log.indexOf('ota defrag apply 28672'));
  assert.ok(!log.includes('ota resident pack on'));
});
test('SD06 skips defrag on exact fit and when it cannot avoid packing',async()=>{
  const small=defragJob(172*1024);
  assert.equal((await small.prepare()).defrag,null);
  assert.deepEqual(small.log,[]);
  const large=defragJob(185*1024);
  assert.equal((await large.prepare()).defrag,null);
  assert.equal((await large.prepare()).choice.id,'packed');
  const both=await defragJob(245*1024).prepare();
  assert.equal(both.choice.id,'packed');
  assert.equal(both.defrag.after,28672);
  assert.match(both.projected.ramReply,/spill=28672 preapp=49152 lowram=20480$/);
});
test('SD06 treats unsupported or inconsistent previews as unavailable',async()=>{
  for(const preview of [Error('Error: unknown command'), 'defrag spill=20480 after=28672',
      'defrag spill=16384 after=32769','defrag spill=16384 after=16384','defrag spill=16384 after=20481']){
    const {prepare}=defragJob(undefined,preview);
    assert.equal((await prepare()).choice.id,'packed');
    await assert.rejects(prepare('normal'),/fits|capacity|exceeds/);
  }
});
test('SD06 refuses stale previews, busy targets, unverified space and repeated writes',async()=>{
  for(const mode of ['changed','busy','stale','drop']){
    const {job,log,prepare,before}=defragJob();
    const plan=await prepare();
    if(mode==='changed')job.preview='defrag spill=16384 after=24576';
    if(mode==='busy')job.readDownload=async()=>({state:'active'});
    job[mode]=true;
    await assert.rejects(before(plan),/changed|idle|confirm|timed out/);
    assert.equal(log.filter(c=>c.startsWith('ota defrag apply')).length,['stale','drop'].includes(mode)?1:0);
  }
});
