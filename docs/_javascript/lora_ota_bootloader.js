/* Standalone OTAFIX bootloader updates via the Bluetooth Companion. */
(function (root, factory) {
  const node = typeof module === 'object' && module.exports;
  const api = factory(node ? require('./lora_ota_package.js') : root.MeshCoreMotaPackage,
    node ? require('./lora_ota_zip.js') : root.MeshCoreLoraOtaZip,
    node ? require('./lora_ota_session.js') : root.LoraOtaSession,
    node ? require('./lora_ota_checks.js') : root.LoraOtaChecks);
  if (node) module.exports = api;
  else root.LoraOtaBootloader = api;
})(globalThis, function (mota, zip, sessions, checks) {
  'use strict';
  const officialKey = '272564cc588d3d122285a15e6e2566d2abe7177bb7ea1d1e41b23b29f0f85d2d';
  const signer = Uint8Array.from(officialKey.match(/../g), value => parseInt(value, 16));
  const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
  const clean = value => String(value ?? '').trim().replace(/^>\s*/, '');
  const hexVersion = version => [24, 16, 8].map(shift => (version >>> shift) & 255).join('.');
  const trustsOfficialSigner = reply => /^trusted signer keys \(\d+\):/i.test(reply) &&
    reply.toLowerCase().split(/\s+/).includes(officialKey.slice(0, 16));

  function installedVersion(reply) {
    const version = /^(?:v?\d+\.\d+\.\d+-)?OTAFIX(\d+)\.(\d+)\.(\d+)$/i.exec(clean(reply));
    if (version && version.slice(1).every(part => Number(part) <= 255))
      return (Number(version[1]) * 0x1000000 + Number(version[2]) * 0x10000 + Number(version[3]) * 0x100 + 255);
    const packed = /^0x([0-9a-f]{6}ff)$/i.exec(clean(reply));
    if (packed) return parseInt(packed[1], 16);
    throw Error('The repeater must report a stable installed OTAFIX version.');
  }

  function identity(reply) {
    const match = /^BL board=([0-9a-f]{8}) target=([0-9a-f]{8}) name=([\w-]{1,16}) crc=([0-9a-f]{8}) abi=(\d+) caps=([0-9a-f]{2}) \| staged:(none|ready) mid=([0-9a-f]{8}|-) hash=([0-9a-f]{16}|-)$/i.exec(clean(reply));
    if (!match || Number(match[5]) < 3 || !(parseInt(match[6], 16) & 8))
      throw Error('The repeater did not report a bootloader that can update itself over LoRa.');
    return {board:match[1].toUpperCase(), target:parseInt(match[2], 16), name:match[3], crc:match[4].toLowerCase(),
      caps:parseInt(match[6], 16), mid:match[7]==='ready'?match[8].toLowerCase():null, hash:match[9].toLowerCase()};
  }

  async function selectPackage(input, installed) {
    let raw = input;
    if (input[0] === 0x50 && input[1] === 0x4b) {
      const members = await zip.readMembers(input);
      const manifestBytes = members.get('manifest.json');
      if (!manifestBytes) throw Error('The ZIP is missing the OTAFIX release manifest.');
      const manifest = JSON.parse(new TextDecoder().decode(manifestBytes));
      const entries = Array.isArray(manifest.packages)?manifest.packages.filter(entry =>
        /^0x[0-9a-f]{8}$/i.test(entry?.target_id) && Number(entry.target_id) === installed.target):[];
      if (entries.length !== 1 || !/^[\w.-]+\.mota$/.test(entries[0].file))
        throw Error('This bundle has no unique bootloader package for the repeater.');
      raw = members.get('mota/' + entries[0].file);
      if (!raw) throw Error('The exact repeater package is missing from this bundle.');
    }
    const info = await mota.parseBootloaderMota(raw, signer);
    const expected = installed.name==='XIAO_DFU' && /^2886004[45]$/.test(installed.board)
      ? `XIAO_BL_${installed.board}` : `NRF_BL_${installed.board}_${installed.name}`;
    if (info.targetId !== installed.target || info.hwId!==expected)
      throw Error('The signed package does not match the installed board identity.');
    // The target also verifies its storage layout, scratch space and the incoming manifest.
    return info;
  }

  async function prepare(link, target, password, input, check) {
    check();
    await link.verifyPeer(target, password);
    const read = async (command, options) => {
      check();
      const reply = clean(await link.remoteCommand(target, password, command, options));
      check();
      return reply;
    };
    const key = await read('get public.key');
    if (key.toLowerCase() !== target) throw Error('The repeater public key did not match.');
    const installed = identity(await read('ota bootloader status'));
    const version = installedVersion(await read('get bootloader.ver'));
    const info = await selectPackage(input, installed);
    if (info.fwVersion <= version) throw Error(`The repeater already has OTAFIX ${hexVersion(version)} or newer.`);
    const trusted = await read('ota key list');
    if (!/^(?:trusted signer keys \(\d+\):|no trusted signer keys\b)/i.test(trusted))
      throw Error('Cannot check the repeater’s OTA signing keys.');
    const application = checks.destination(await read('ota status'), await read('ota self'), await read('ver'));
    if (!application.nrf || application.maxBlock < info.blockSize) throw Error('The repeater cannot stage this bootloader package.');
    return {read, info, installed, version, application, signerTrusted:trustsOfficialSigner(trusted)};
  }

  async function radioSettings(read, target) {
    const replies = {'get public.key':target};
    for (const command of ['board','ver','get radio','get radio2','get radio2.cross','get repeat','get radio.rxps']) {
      const reply=await read(command, {maxDurationMs:12000, singleAttempt:true}).catch(error=>{
        if (error.loraReplyTimeout) return 'Read timed out';
        throw error;
      });
      replies[command]=reply;
    }
    // Use the flasher's CommonCLI archive format. This snapshot has no private key.
    const payload={role:'common-cli',publicKey:target,safeForWipe:false,replies,
      excluded:['Private identity, regions, access permissions and other settings outside the LoRa snapshot']};
    const archive={schema:'org.meshfirmware.web-backup/v1',createdUtc:new Date().toISOString(),payload};
    const canonical=value=>typeof value!=='object'||value===null?JSON.stringify(value):
      Array.isArray(value)?'['+value.map(canonical).join(',')+']':
        '{'+Object.keys(value).sort().map(key=>JSON.stringify(key)+':'+canonical(value[key])).join(',')+'}';
    const crypto = globalThis.crypto?.subtle || (typeof require === 'function' ? require('node:crypto').webcrypto.subtle : null);
    const sha256=checks.hex(new Uint8Array(await crypto.digest('SHA-256',new TextEncoder().encode(canonical(archive)))));
    return {...archive,sha256};
  }

  async function update(link, target, password, prepared, {check, status, trustSigner=false, pause=sleep}) {
    const {read, info, installed, application} = prepared;
    const mid = checks.hex(info.merkleRoot), imageHash = checks.hex(info.imageHash).slice(0,16);
    const discovery = new sessions.DirectSession(link, target, password, info, {progress:status});
    const download = async () => { check(); return discovery.readDownload(); };
    const assertDownload = current => {
      if (current.state!=='idle' && current.id!==mid) throw Error('The repeater has a different staged update. Inspect it first.');
      if (current.state==='failed') discovery.reportFailedDownload(current);
    };
    check();
    await discovery.inspectRadios();
    let current = await download();
    assertDownload(current);
    const before=identity(await read('ota bootloader status'));
    if (before.crc!==installed.crc || before.target!==installed.target ||
        installedVersion(await read('get bootloader.ver'))!==prepared.version)
      throw Error('The repeater bootloader changed. Check the update again.');
    if(!trustsOfficialSigner(await read('ota key list'))) {
      if(!trustSigner)throw Error('The official OTAFIX signing key is missing. Review and confirm the update again.');
      const reply=await read('ota key add '+officialKey);
      if(!/^OK\b/i.test(reply)||!trustsOfficialSigner(await read('ota key list')))
        throw Error('The repeater did not save the official OTAFIX signing key.');
    }
    if (current.state!=='ready') {
      try {
        status('Serving the signed bootloader to the repeater…');
        await link.serve(info, info.blob, null, {resume:current.state==='active'});
        check();
        if (current.state==='idle') {
          let visible=false;
          for (let i=0;i<8 && !visible;i++) {
            check(); visible=await discovery.catalogContains(mid);
            if (!visible) await pause(2000);
          }
          if (!visible) throw Error('The repeater did not discover this bootloader package.');
          if ((await download()).state!=='idle') throw Error('The repeater download changed before starting.');
          const reply=await read('ota pull '+mid+' flash');
          if (!/^OK\b/i.test(reply)) throw Error('The repeater did not confirm the bootloader transfer.');
        }
        const until=Date.now()+20*60*1000;
        do {
          await pause(3000);
          current=await download(); assertDownload(current);
          const progress=/\bdownload:[^|]*?\b(\d+\/\d+)\s+\((\d+)%\)/i.exec(current.status);
          if(current.state==='active')status(progress ?
            `Receiving bootloader on the repeater · ${progress[1]} blocks (${progress[2]}%)` :
            'Receiving the bootloader on the repeater…');
        } while (current.state!=='ready' && Date.now()<until);
        if (current.state!=='ready') throw Error('Transfer did not finish. Recheck the repeater before retrying.');
      } finally {
        await link.stopServing();
      }
    }
    const staged = identity(await read('ota bootloader status'));
    if (staged.board!==installed.board || staged.target!==installed.target || staged.name!==installed.name ||
        staged.crc!==installed.crc || staged.mid!==mid || staged.hash!==imageHash)
      throw Error('The repeater did not confirm the exact staged bootloader. Installation stopped.');
    const rebootChannel=await discovery.planRebootChannel();
    status('Installing the bootloader. Waiting for the repeater to reboot…');
    // The reboot can consume the reply. Never resend the installation command.
    let installError;
    try {
      const reply=await read('ota bootloader install '+mid+' '+imageHash);
      if (!/^OK\b/i.test(reply)) throw Error('The repeater rejected the install: '+reply);
    } catch(error) {
      if (!error.loraReplyTimeout && !/timeout|timed out|disconnected|result is unknown/i.test(error.message)) throw error;
      installError=error;
    }
    if (rebootChannel.change) await discovery.reconnectChannel(rebootChannel);
    for (let i=0;i<5;i++) {
      await pause(3000); check();
      let version;
      try {
        await link.resetRemoteSession(target,password);
        version=installedVersion(await read('get bootloader.ver',{maxDurationMs:15000,singleAttempt:true}));
      }
      catch (_) { continue; }
      if (version!==info.fwVersion) continue;
      const after=identity(await read('ota bootloader status'));
      const running=checks.destination(await read('ota status'),await read('ota self'),await read('ver'));
      if (after.board!==installed.board || after.target!==installed.target || after.name!==installed.name ||
          running.baseHash!==application.baseHash || running.targetId!==application.targetId ||
          (await read('get public.key')).toLowerCase()!==target)
        throw Error('Bootloader version changed but the original repeater application or identity could not be verified.');
      return hexVersion(version);
    }
    throw installError || Error('Installation was requested once. Reconnect and check the repeater’s bootloader version before retrying.');
  }

  return {prepare, update, radioSettings, hexVersion, installedVersion, identity, selectPackage};
});
