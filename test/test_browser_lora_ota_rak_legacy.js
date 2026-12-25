'use strict';
const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {createHash} = require('node:crypto');
const api = require('../docs/_javascript/lora_ota_rak_legacy.js');
const delta = require('../docs/_javascript/lora_ota_delta.js');
const pkg = require('../docs/_javascript/lora_ota_package.js');
const receiver = Buffer.from(fs.readFileSync(path.join(__dirname,'../docs/_data/rak3401-migration-v1.b64'),'ascii'),'base64');
const self = 'self body=566856 image=566912 base_hash=71F4026CBE4B8B74 | bootloader: apply OK (abi=2 codecs=0x4)';
const ver = 'v1.16.07-halo-keymind-cascade-dev-c1caa5ad (Build: 25-Jul-2026)';
const status = 'OTA | this fw 71F4026C (553K) hw=RAK_3401 | no download | serving:on (1) | keys:0 | target:2FA509C1';
const base = {label:ver.split(' ')[0],imageSize:566912,bodyHash:Buffer.from('71F4026CBE4B8B74','hex')};
const step = {mid:'8a369819',info:{blockCount:6}};
const ready = status.replace('no download','download: ready to install 6/6 (100%) id=8A369819 18s');
const finalVer = 'v1.19.0.2-halo-keymind-cascade-dev-86ece2b4';
const finalSelf = 'self body=662016 image=662072 base_hash=B68553935BB1F91C | maxblk:2048';
const digest = data => createHash('sha256').update(data).digest('hex');
test('pinned RAK3401 receiver is an application for S140 v6', () => {
  assert.equal(digest(receiver),'87a2c670a8569d2b6ee471acf471bfb3201e34e720f0675faa0f074738072126');
  assert.ok(receiver.length<=8192);
  assert.equal(receiver.readUInt32LE(0),0x2003fff8);
  const pc=receiver.readUInt32LE(4);
  assert.ok((pc&1) && pc>=0x26000 && pc<0x26000+receiver.length);
});
test('legacy preflight binds the exact body, version, board, target and in-place codec', () => {
  api.identity(self,status,ver,{base});
  api.identity(self.replace('2 codecs=0x4','3 codecs=0x5'),status,ver,{base});
  for (const invalid of ['base_hash=7','body=566856','image=566912','abi=2','codecs=0x4'])
    assert.throws(()=>api.identity(self.replace(invalid,'?'),status,ver,{base}));
  for (const invalid of ['RAK_3401','2FA509C1'])
    assert.throws(()=>api.identity(self,status.replace(invalid,'?'),ver,{base}));
  assert.throws(()=>api.identity(self,status,ver.replace('c1caa5ad','other'),{base}));
  assert.ok(api.active('TempRadio active: 909.950,500.00,5,5 7100s left,preamble=128'));
  assert.ok(!api.active('TempRadio pending: 909.950,500.00,5,5,preamble=128'));
  assert.ok(!api.active('TempRadio active: 909.950,500.00,5,5 7100s left,preamble=16'));
});
test('a foreign, malformed, failed or incomplete session cannot authorize installation', () => {
  assert.equal(api.download(status,step),'idle');
  assert.equal(api.download(ready,step),'ready');
  assert.equal(api.download(ready.replace('ready to install 6/6 (100','downloading 3/6 (50'),step),'50%');
  for (const wrong of ['8A369819','6/6','100%','ready to install'])
    assert.throws(()=>api.download(ready.replace(wrong,'0'),step));
});
test('recheck the exact package before install, never cancel or replay on an uncertain response', async () => {
  for (const failure of ['watchdog','keys','changed','abort','timeout','none']) {
    let installs=0, checks=0;
    const link = {
      async verifyPeer(){},async resetRemoteSession(){},
      async remoteCommand(k,p,q) {
        if (q==='ota status') return ++checks===2 && failure==='changed'?status:ready;
        if (q==='ver') return ver;
        if (q==='ota self') return self;
        if (q==='get radio.rxps') return '> off,18205,20423';
        if (q==='get system.watchdog') return failure==='watchdog'?'> on':'> off';
        if (q==='ota config') return 'ota config: autofetch=off autoinstall=off checkpoint=0 hops=0 keys='+(failure==='keys'?1:0);
        if (q==='ota install') {
          ++installs;
          if (failure==='timeout') throw Error('timeout');
          return 'OK | install';
        }
        assert.fail(q);
      }
    };
    const task = api.bootstrap({base,steps:[step]},link,'key','',()=>{},{signal:{aborted:failure==='abort'}});
    if (failure==='none') await task;
    else await assert.rejects(task);
    assert.equal(installs,['timeout','none'].includes(failure)?1:0);
  }
});
test('completion requires the original peer and exact final firmware', async () => {
  api.finalIdentity(finalSelf,status,finalVer);
  assert.throws(()=>api.finalIdentity(finalSelf.replace('B685','FFFF'),status,finalVer));
  assert.throws(()=>api.finalIdentity(finalSelf,status,ver));
  assert.throws(()=>api.finalIdentity(finalSelf,status.replace('RAK_3401','RAK_4631'),finalVer));
  await assert.rejects(api.verify({async resetRemoteSession(){},async verifyPeer(){throw Error('wrong peer');}},'key',''),/wrong peer/);
});

// Optional offline release qualification. Keep large release binaries out of git.
const images = process.env.RAK3401_IMAGES;
test('all three published bases reproduce the pinned chain and every installed byte', {skip:!images}, async () => {
  const read = name => fs.readFileSync(path.join(images,name+'.bin'));
  const target = read('reduced');
  for (const v of ['1.16.07','1.16.08','1.16.09']) {
    let running = read(v);
    const plan = await api.build(v,target,receiver);
    assert.equal(plan.base.digest,digest(running));
    assert.deepEqual(plan.steps.slice(1).map(s=>s.mid),['0a007320','409303df','00b2069e','4fd4c45d','78b0f40d']);
    for (const [i,s] of plan.steps.entries()) {
      const info = await pkg.parseMota(s.info.blob);
      assert.equal(info.codecId,2);
      assert.equal(info.targetId,0x2fa509c1);
      assert.equal(Buffer.from(info.baseHash).toString('hex'),digest(running.subarray(0,-56)).slice(0,16));
      assert.ok(s.stage>=0x26000+running.length+8192 && s.stage+info.blob.length<=0xd4000);
      if (i===0) assert.ok(info.blob.length<=88*1024);
      else {
        assert.equal(running.subarray(8192,8200).toString(),'RAKOTAv1');
        assert.equal(running.readUInt32LE(8204),0xd4000);
        assert.equal(running.subarray(8208,8240).toString('hex'),digest(info.payload));
        const manifest=Buffer.from(running.subarray(8240,8240+info.payloadOffset));
        manifest.set(info.baseHash,97);
        assert.deepEqual(manifest,Buffer.from(info.blob.subarray(0,info.payloadOffset)));
      }
      running=Buffer.from(delta.applyInPlace(running,info.payload));
      assert.deepEqual(running,Buffer.from(s.to.image));
    }
    assert.deepEqual(running,target);
    if (process.env.RAK3401_APPLY) {
      const dir=path.dirname(process.env.RAK3401_APPLY);
      const args=[path.join(images,v+'.bin')];
      for (const [i,s] of plan.steps.entries()) {
        const file=path.join(dir,String(i));
        fs.writeFileSync(file+'.mota',s.info.blob);
        fs.writeFileSync(file+'.bin',s.to.image);
        args.push(file+'.mota',file+'.bin');
      }
      require('node:child_process').execFileSync(process.env.RAK3401_APPLY,args,{stdio:'inherit'});
    }
  }
  await assert.rejects(api.build('1.16.06',target,receiver));
  await assert.rejects(api.build('1.16.07',target,Buffer.alloc(8)));
  await assert.rejects(api.build('1.16.07',read('1.16.09'),receiver));
});
