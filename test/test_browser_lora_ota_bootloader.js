const assert = require('node:assert/strict');
const {test} = require('node:test');
const {readFileSync} = require('node:fs');
const {createHash, generateKeyPairSync, sign} = require('node:crypto');
const packages = require('../docs/_javascript/lora_ota_package.js');
const bootloader = require('../docs/_javascript/lora_ota_bootloader.js');
const zip = require('../docs/_javascript/lora_ota_zip.js');
const version = process.env.MESHCORE_TEST_OTAFIX_VERSION || '2.4.26';
assert.ok(['2.4.16', '2.4.18', '2.4.19', '2.4.20', '2.4.21', '2.4.22', '2.4.25', '2.4.26'].includes(version));
const catalog = require(`../docs/_data/bootloader_${version.replaceAll('.', '_')}_manifest.json`);

const sha = data => createHash('sha256').update(data).digest();
const rakStatus = 'BL board=239A0029 target=23818A80 name=3401_DFU crc=AABBCCDD abi=3 caps=1E | staged:none mid=- hash=-';

test('a signed v3 bootloader uses a separate parser and rejects a corrupt image or wrong signer', async () => {
  const key = generateKeyPairSync('ed25519'), pub = key.publicKey.export({format:'der',type:'spki'}).subarray(-32);
  const image = Buffer.alloc(40960, 0xff), leaves = [];
  for (let offset=0; offset<image.length; offset+=1024) leaves.push(sha(image.subarray(offset,offset+1024)).subarray(0,4));
  let level=leaves;
  while(level.length>1) {
    const next=[];
    for(let i=0;i<level.length;i+=2)next.push(i+1<level.length?sha(Buffer.concat(level.slice(i,i+2))).subarray(0,4):level[i]);
    level=next;
  }
  const header=Buffer.alloc(205);
  header.write('mOTA'); header.writeUInt32LE(41330,4);
  header.set([3,7,0x12],8); header.writeUInt32LE(0x23818a80,11); header.writeUInt32LE(0x02040eff,15);
  header.writeUInt32LE(40960,19); header.writeUInt32LE(40960,23); header[27]=10;
  level[0].copy(header,28); sha(image).copy(header,32); header.write('NRF_BL_239A0029_3401_DFU',65);
  pub.copy(header,105); sign(null,header.subarray(8,137),key.privateKey).copy(header,137);
  header.fill(0xff,201);
  const blob=Buffer.concat([header,...leaves,image,Buffer.from('vk496')]);
  assert.equal((await packages.parseBootloaderMota(blob,pub)).fwVersion,0x02040eff);
  await assert.rejects(packages.parseMota(blob),/application mOTA/);
  await assert.rejects(packages.parseBootloaderMota(blob,Buffer.alloc(32)),/expected key/);
  blob[blob.length-6]^=1;
  await assert.rejects(packages.parseBootloaderMota(blob,pub),/block hash/);
});

test('the official bundle has a signed update for each pinned board', {skip:!process.env.MESHCORE_TEST_OTAFIX_BUNDLE}, async () => {
  const bundle = readFileSync(process.env.MESHCORE_TEST_OTAFIX_BUNDLE);
  const members = await zip.readMembers(bundle);
  const manifest = JSON.parse(new TextDecoder().decode(members.get('manifest.json')));
  assert.equal(manifest.tag, catalog.tag);
  assert.deepEqual(manifest.packages.map(p => p.board).sort(),catalog.profiles.map(p => p.id).sort());
  const seen = new Set();
  for (const entry of manifest.packages) {
    const match = /^(NRF|XIAO)_BL_([0-9A-F]{8})(?:_(.+))?$/.exec(entry.hardware_id);
    assert(match);
    const [,family,board,name] = match;
    const installed = {target:Number(entry.target_id),board,name:family==='XIAO'?'XIAO_DFU':name};
    const info = await bootloader.selectPackage(bundle,installed);
    assert.equal(bootloader.hexVersion(info.fwVersion),catalog.version);
    assert.equal(Buffer.from(info.imageHash).toString('hex'),entry.image_sha256);
    assert.equal(catalog.profiles.find(p => p.id === entry.board).deviceName,installed.name);
    seen.add(info.targetId);
  }
  assert.equal(seen.size,catalog.profiles.length);
});

test('only the matching official release package can be selected for the RAK3401', {skip:!process.env.MESHCORE_TEST_OTAFIX_BUNDLE}, async () => {
  const bundle=readFileSync(process.env.MESHCORE_TEST_OTAFIX_BUNDLE), identity=bootloader.identity(rakStatus);
  assert.equal((await bootloader.selectPackage(bundle,identity)).targetId,0x23818a80);
  await assert.rejects(bootloader.selectPackage(bundle,{...identity,name:'4631_DFU'}),/board identity/);
});

test('a stock or application-only loader cannot enter the bootloader workflow', () => {
  assert.throws(()=>bootloader.identity(rakStatus.replace('caps=1E','caps=06')),/update itself/);
  assert.throws(()=>bootloader.identity('Unknown command'),/update itself/);
  assert.throws(()=>bootloader.installedVersion('2.4.13-test'),/stable installed/);
  assert.equal(bootloader.installedVersion('v0.11.0-OTAFIX2.4.13'),0x02040dff);
});

test('stages the official RAK3401 package and verifies after a lost install reply', {skip:!process.env.MESHCORE_TEST_OTAFIX_BUNDLE}, async () => {
  const input = readFileSync(process.env.MESHCORE_TEST_OTAFIX_BUNDLE);
  const target = '12'.repeat(32);
  const radio = '906.525,62.5,7,5';
  const application = 'OTA | hw=RAK_3401 | target:AF0B81DD | maxblk:2048 | bl:internal | ';
  const originalHash = 'DF840B7E24C95341';
  const config = 'ota config: autofetch=off autoinstall=off hops=0';
  let mid, imageHash, staged=false, rebooted=false, serving=false, installs=0, reconnects=0, enrollments=0;
  const link={
    async verifyPeer(key) { assert.equal(key,target); },
    async resetRemoteSession() { reconnects++; },
    async localCommand(command) {
      return {'get tempradio':'TempRadio active: '+radio+' 1000s left,preamble=32','get radio':radio,'ota config':config}[command];
    },
    async serve() { serving=true; },
    async stopServing() { serving=false; },
    async remoteCommand(key,password,command) {
      assert.equal(key,target);
      if (command==='ota ls') {
        assert.equal(serving,true);
        return 'Updates 1/1 (1 src; refreshing):\n 1) '+mid.toUpperCase()+' v'+catalog.version+'.255 bootloader [yours]';
      }
      if (command==='ota pull '+mid+' flash') { staged=true; return 'OK pulling'; }
      if (/^ota key add 272564cc588d3d122285a15e6e2566d2abe7177bb7ea1d1e41b23b29f0f85d2d$/.test(command)) {
        assert.equal(serving,false);enrollments++;return 'OK key added (saved)';
      }
      if (command==='ota bootloader install '+mid+' '+imageHash) {
        assert.equal(staged,true);
        assert.equal(serving,false);
        rebooted=true;
        installs++;
        throw Error('LoRa reply timed out');
      }
      return {
        'get public.key':target,'get radio':radio,'get tempradio':'TempRadio active: '+radio+' 1000s left,preamble=32',
        'ota config':config,'get bootloader.ver':rebooted?catalog.tag:'v0.11.0-OTAFIX2.4.14',
        'ota bootloader status':staged&&!rebooted?rakStatus.replace('none mid=- hash=-','ready mid='+mid+' hash='+imageHash):rakStatus,
        'ota key list':enrollments?'trusted signer keys (1): 272564CC588D3D12':'no trusted signer keys yet',
        'ota status':application+(staged&&!rebooted?'bootloader download: ready to install id='+mid:'no download'),
        'ota self':'self base_hash='+originalHash+' | maxblk:2048 abi=3 codecs=0x5 | bootloader: delta apply OK',
        ver:'v1.18.0.2-halo-keymind-cascade-dev-a723af94'
      }[command];
    }
  };
  const prepared=await bootloader.prepare(link,target,'',input,()=>{});
  mid=Buffer.from(prepared.info.merkleRoot).toString('hex');
  imageHash=Buffer.from(prepared.info.imageHash.subarray(0,8)).toString('hex');
  assert.equal(prepared.signerTrusted,false);
  const options={check(){},status(){},pause:async()=>{}};
  await assert.rejects(bootloader.update(link,target,'',prepared,options),/signing key is missing/);
  assert.equal(enrollments,0);
  assert.equal(await bootloader.update(link,target,'',prepared,{...options,trustSigner:true}),catalog.version);
  assert.equal(enrollments,1);
  assert.equal(installs,1);
  assert.equal(reconnects,1);
});
