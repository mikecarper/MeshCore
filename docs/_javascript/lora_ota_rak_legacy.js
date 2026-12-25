// Only for the original no-external-sensors RAK3401 repeater releases.
// A separate planner keeps the generic nRF52 layout and ABI checks intact.
(function(root, factory) {
  const node = typeof module === 'object' && module.exports;
  const api = factory(node ? require('./lora_ota_package.js') : root.MeshCoreMotaPackage,
    node ? require('./lora_ota_delta.js') : root.MeshCoreLoraDelta,
    node ? require('./vendor/detools-js/pack-size.js') : root.MeshCoreDetoolsPack,
    node ? require('./vendor/detools-js/crle.js') : root.MeshCoreDetoolsCrle);
  if (node) module.exports = api;
  else root.LoraOtaRak3401 = api;
})(globalThis, function(pkg, delta, pack, crle) {
  'use strict';
  const PAGE = 4096, SHIFT = 2 * PAGE, END = 56, APP = 0x26000, LEGACY = 0xd4000;
  // First step is entirely literal. A live EndF identity is enough to plan
  // it. The bootloader hashes the actual installed body before any erase.
  const sources = [
    ['1.16.07','c1caa5ad',566912,'71f4026cbe4b8b74','4301fc63ebd661c70f9bc40e7eca44d3cb8a358cb3c0075e700d9676a57478cb','8a369819'],
    ['1.16.08','60d99d09',572588,'654435cbf28203d6','aa79065ffdae07e23d13d75f54ac19feabcb04a051bf755275e0190286cb6226','690beafd'],
    ['1.16.09','59dec09d',544308,'ae848302f460a13c','84c0a81c661b7e368e1c85f1d9aecae419391edbee28a351dd680940d3fca6ca','f4ee63c6']
  ].map(([version,commit,imageSize,body,digest,mid],i) => ({
    version, label:'v'+version+'-halo-keymind-cascade-dev-'+commit, imageSize,
    bodyHash:Uint8Array.from(body.match(/../g),x => parseInt(x,16)), digest, mid, fwVersion:0x01100700 + 256*i
  }));
  const release = 'v1.19.0.2-halo-keymind-cascade-dev-86ece2b4';
  const name = 'RAK_3401_repeater_lora_ota_no_external_sensors-reduced-ota-'+release+'.zip';
  const url = 'https://github.com/mikecarper/MeshCore/releases/download/lora-ota-'+release+'/'+name;
  const reduced = '924c99304dcc90e1562d859a017ca98694ec93ff263f3a72997181270289b198';
  const receiverHash = '87a2c670a8569d2b6ee471acf471bfb3201e34e720f0675faa0f074738072126';
  const hex = data => Array.from(data, b => b.toString(16).padStart(2,'0')).join('');
  const ascii = s => new TextEncoder().encode(s);
  const pages = n => Math.ceil(n / PAGE);
  async function sha(data) {
    const subtle = globalThis.crypto?.subtle || require('node:crypto').webcrypto.subtle;
    return new Uint8Array(await subtle.digest('SHA-256',data));
  }
  function join(parts) {
    const out = new Uint8Array(parts.reduce((n,p) => n + p.length, 0));
    let pos = 0;
    for (const part of parts) { out.set(part,pos); pos += part.length; }
    return out;
  }

  // detools in-place steps can only read pages shifted ahead of the output.
  // Copy known identical pages. Encode every other page literally so we can
  // compute the next payload BEFORE constructing its predecessor's plan.
  function patch(length, to, first, last, workspace) {
    const parts = [], size = pack.packSize;
    for (let off = 0; off < to.length; off += PAGE) {
      const data = to.subarray(off, off + PAGE);
      const copy = !first && ((!last && off < SHIFT) ||
        (off >= 3 * PAGE && off + PAGE <= length - END));
      parts.push(size(0)); // no transform
      if (!copy) parts.push(size(0), size(data.length), data, size(0));
      else {
        const from = Math.max(off + PAGE, SHIFT);
        // A one-byte literal lets us seek to the same page of the old app.
        parts.push(size(0), size(1), data.subarray(0,1), size(off + SHIFT + 1 - from),
          size(PAGE - 1), new Uint8Array(PAGE - 1), size(0), size(0));
      }
    }
    return join([Uint8Array.of(0x12), size(workspace), size(PAGE), size(SHIFT),
      size(length), size(to.length), crle.compress(join(parts))]);
  }

  async function intermediate(receiver, goal, length, index, next, ceiling) {
    const image = goal.image.slice(0,length), data = new DataView(image.buffer);
    const body = length - END, plan = SHIFT, meta = 205 + 4 * Math.ceil(next.payload.length / 1024);
    if (meta + 48 + END > PAGE) throw Error('Next manifest exceeds plan page');
    image.fill(255,0,3 * PAGE);
    image.set(receiver);
    image.set(ascii('RAKOTAv1'), plan);
    data.setUint32(plan + 8, body, true);
    data.setUint32(plan + 12, ceiling, true);
    image.set(await sha(next.payload), plan + 16);
    // baseHash is zero here. Both receiver and sender fill it from this
    // intermediate's EndF after hashing, avoiding a circular dependency.
    image.set(next.blob.subarray(0,meta), plan + 48);
    image.set(goal.image.subarray(-END), body);
    data.setUint32(body + 4, body, true);
    image.set((await sha(image.subarray(0,body))).subarray(0,8), body + 8);
    data.setUint32(body + 16, 0x0112ff00 + index, true);
    return pkg.parseEndF(image);
  }

  async function build(baseBytes, targetBytes, receiver) {
    const goal = await pkg.parseEndF(targetBytes);
    const supplied = typeof baseBytes === 'string' ? null : await pkg.parseEndF(baseBytes);
    const known = sources.find(s => supplied ? hex(supplied.imageHash) === s.digest : s.version === baseBytes);
    const base = supplied && known ? {...known, image:supplied.image} : known;
    if (!base || hex(goal.imageHash) !== reduced)
      throw Error('Select the original RAK3401 1.16.07/08/09 and 1.19.0.2 Reduced application images');
    if (hex(await sha(receiver)) !== receiverHash) throw Error('Unexpected migration receiver');
    // With 174 pages available, each step needs the new application,
    // two pages of shift space above the old one, and the entire patch.
    // The first three pages are the receiver, plan and EndF only.
    const lengths = [base.imageSize, ...[3,86,128,149,159].map(n => n * PAGE)];
    const steps = [];
    let to = goal;
    for (let i = lengths.length - 1; i >= 0; --i) {
      const length = lengths[i], ceiling = LEGACY;
      const workspace = i === 0 ? 0x98000 : Math.max(length + SHIFT, pages(to.imageSize) * PAGE);
      const payload = patch(length, to.image, i === 0, to === goal, workspace);
      const next = await delta.assembleInPlace(i ? {bodyHash:new Uint8Array(8)} : base, to, payload);
      const stage = ceiling - pages(next.blob.length) * PAGE;
      if (APP + workspace > stage || length + SHIFT > workspace)
        throw Error('Step ' + (i + 1) + ' exceeds staging space by ' + (APP + workspace - stage));
      const from = i ? await intermediate(receiver,goal,length,i,next,ceiling) : base;
      next.blob.set(from.bodyHash,97);
      const info = await pkg.parseMota(next.blob);
      // The all-literal bootstrap has no reads from the base. Check its
      // output independently of the contents of the installed release.
      const input = from.image || new Uint8Array(length);
      const result = delta.applyInPlace(input,payload);
      if (hex(await sha(result)) !== hex(to.imageHash) || hex(info.baseHash) !== hex(from.bodyHash) ||
          to.fwVersion <= from.fwVersion) throw Error('Invalid migration step ' + (i + 1));
      steps.unshift({from,to,info,stage,mid:hex(info.merkleRoot)});
      to = from;
    }
    if (new Set(steps.map(s => s.mid)).size !== steps.length || steps[0].mid !== base.mid)
      throw Error('Ambiguous migration package IDs');
    return {version:base.version,base,goal,steps};
  }
  function identity(self, status, ver, plan) {
    const {base} = plan;
    if (ver.split(/\s/)[0] !== base.label || !self.startsWith('self body='+(base.imageSize-END)+' image='+base.imageSize+' ') ||
        !self.toLowerCase().includes('base_hash='+hex(base.bodyHash)+' ') ||
        !/bootloader: apply OK \(abi=(?:2 codecs=0x4|3 codecs=0x5)\)/.test(self) ||
        !/\bhw=RAK_3401\b/.test(status) || !/\btarget:2FA509C1\b/i.test(status))
      throw Error('The remote RAK3401 firmware, bootloader or target differs from the selected base');
  }
  function identify(self, status, ver) {
    const base = sources.find(s => s.label===ver.split(/\s/)[0]);
    if (!base) throw Error('Select an original 1.16.07, 1.16.08 or 1.16.09 repeater');
    identity(self,status,ver,{base});
    return base.version;
  }
  function download(status, step) {
    if (/\| no download \|/.test(status)) return 'idle';
    const found = /download: (starting|validating seed|downloading|ready to install) (\d+)\/(\d+) \((\d+)%\) id=([a-f0-9]{8})\b/i.exec(status);
    if (!found || found[5].toLowerCase() !== step.mid)
      throw Error('Unexpected download on the target. Check ota status before proceeding.');
    if (found[1] === 'ready to install') {
      if (+found[2] !== step.info.blockCount || +found[3] !== step.info.blockCount || +found[4] !== 100)
        throw Error('Incomplete migration package');
      return 'ready';
    }
    return found[4] + '%';
  }
  async function bootstrap(plan, link, key, password, log, options={}) {
    const step = plan.steps[0];
    const guard = () => {
      if (options.signal?.aborted) throw Error('Sender paused. Use Start to continue the bootstrap.');
    };
    const send = async command => (await link.remoteCommand(key,password,command)).trim().replace(/^>\s*/,'');
    await link.verifyPeer(key,password);
    const check = async () => {
      const self = await send('ota self'), ver = await send('ver'), status = await send('ota status');
      identity(self,status,ver,plan);
      const config = await send('ota config');
      if (!/autofetch=off autoinstall=off .*hops=0 keys=0\b/.test(config))
        throw Error('Requires manual OTA, hops 0, and a receiver without a signing requirement');
      if (await send('get system.watchdog') !== 'off')
        throw Error('Disable the system watchdog and let the radio restart before migration');
      if (!/^off\b/.test(await send('get radio.rxps')))
        throw Error('Turn off RX power saving for this transfer');
      return download(status,step);
    };
    let state = await check();
    guard();
    if (options.tune) {
      // Legacy TempRadio accepts five fields. Only the Companion accepts
      // the explicit preamble. First verify the target on its normal channel.
      if (!(await send('tempradio '+profile+',120')).startsWith('OK'))
        throw Error('The repeater did not accept the migration channel');
      await link.resetRemoteSession(key,password);
      await tune(link);
      await link.verifyPeer(key,password);
      state = await check();
    }
    guard();
    if (state !== 'ready') {
      log('Advertising bootstrap ' + step.mid);
      try {
        await link.serve(step.info,step.info.blob,null,{migration:true});
        if (state === 'idle') {
          for (let tries=0; ; ++tries) {
            await wait(5000);
            guard();
            const listing = await send('ota ls');
            if (/v1\.18\.255\.1 delta \[yours\]/.test(listing)) break;
            if (tries===12) throw Error('The target did not discover this migration');
          }
          guard();
          const reply = await send('ota pull '+step.mid+' flash');
          if (!reply.toLowerCase().startsWith('ok pulling mid='+step.mid+' -> flash'))
            throw Error('Bootstrap pull unconfirmed. Check ota status.');
        }
        const end = Date.now() + 15*60000;
        do {
          await wait(12000);
          guard();
          if (link.failure) throw link.failure;
          state = download(await send('ota status'),step);
          log('Install 1 of 6 - '+state);
          if (state==='idle' || Date.now()>end) throw Error('Bootstrap transfer stopped');
        } while (state !== 'ready');
      } finally { await link.stopServing(); }
    }
    if (await check() !== 'ready') throw Error('Bootstrap is no longer ready');
    guard();
    log('Installing bootstrap. Keep power connected.');
    const reply = await send('ota install');
    if (!/^OK\b/.test(reply)) throw Error('Bootstrap install unconfirmed. Check the target before retrying.');
    await link.resetRemoteSession(key,password);
  }
  const wait = ms => new Promise(resolve => setTimeout(resolve,ms));
  // A receiver that has rebooted has no CLI. Advertise the pinned packages
  // in rotation so a reconnect can pick up at any one of the five receivers.
  // Incoming requests only select DATA. They cannot start an installation.
  async function serveRemaining(plan, link, log, signal) {
    if (signal?.aborted) throw Error('Use Resume receiver to continue the installed migration.');
    const entries = await Promise.all(plan.steps.slice(1).map(async (step,i) => ({
      step, number:i+2, source:await globalThis.LoraOtaCompanionSource.Source.create(step.info,link.sourceKey)
    })));
    let current = 0, done = false, changed = Date.now(), last = '', lastCheck = changed, finalBlock = false;
    const seeder = {
      advert() {
        const a = entries[current].source.advert();
        current = (current + 1) % entries.length;
        return a;
      },
      async replies(packet) {
        if (packet[0] !== 0x32 || packet[1] !== 0 || ![6,8].includes(packet[2])) return [];
        const i = entries.findIndex(e => e.step.mid === hex(packet.subarray(3,7)));
        if (i < 0) return [];
        const {step,number,source} = entries[i];
        const count = step.info.blockCount, index = packet[7] + 256*packet[8];
        if (packet[2] === 8) {
          if (packet.length === 9 && index === count-1) {
            current = (i+1) % entries.length;
            done = number === plan.steps.length;
            changed = Date.now();
            if (last !== number+'-end') log('Install '+number+' of 6 - waiting for reboot');
            last = number+'-end';
          }
          return [];
        }
        if (packet.length !== 11 || index >= count || !packet[9] || packet[9]>127 || packet[10]) return [];
        current = i;
        finalBlock = number===plan.steps.length && index===count-1;
        changed = Date.now();
        const percent = Math.floor(index*100/count);
        if (last !== number+'-'+percent) log('Install '+number+' of 6 - '+percent+'%');
        last = number+'-'+percent;
        return (await source.replies(packet)).filter(frame => frame[2]===7);
      }
    };
    const start = Date.now();
    let lastAdv = start;
    try {
      const {info} = entries[0].step;
      await link.serve(info,info.blob,null,{migration:true,migrationSource:seeder});
      log('Waiting for a migration receiver');
      while (!done) {
        await wait(350);
        if (signal?.aborted || !link.running) throw Error('Sender stopped. Resume the same migration.');
        if (link.failure) throw link.failure;
        const now = Date.now();
        // A lost last completion hint is recoverable. After a quiet window
        // on the final block, attempt the same authenticated final check.
        if (finalBlock && now-changed > 120000) break;
        if (now-start > 90*60000 || now-changed > 5*60000)
          throw Error('No confirmed finish. Check the final firmware or resume the same migration.');
        if (now-lastCheck > 30000) {
          await link.checkSourceRadio();
          lastCheck = now;
        }
        if (now-changed>2500 && now-lastAdv>3000 && !link.radioRunning) {
          await link.sendRadio(seeder.advert());
          lastAdv = now;
        }
      }
    } finally { await link.stopServing(); }
  }
  const profile = '909.950,500,5,5';
  const clean = value => String(value).trim().replace(/^>\s*/,'');
  const inactive = text => /^TempRadio inactive$/i.test(clean(text));
  function active(text) {
    const match = /^TempRadio active: ([\d.]+),([\d.]+),5,5 (\d+)s left,preamble=128$/i.exec(clean(text));
    return match && Math.abs(+match[1]-909.95)<0.001 && +match[2]===500 && +match[3]>0;
  }
  async function tune(link) {
    const before = await link.localCommand('get tempradio');
    if (!inactive(before) && !active(before)) throw Error('Finish the other temporary radio session first');
    if (!/^OK\b/.test(clean(await link.localCommand('tempradio '+profile+',120,128'))))
      throw Error('Companion rejected the migration channel');
    for (let i=0;i<15;i++) {
      await wait(1000);
      if (active(await link.localCommand('get tempradio'))) return;
    }
    throw Error('Cannot confirm the Companion migration channel');
  }
  async function normal(link) {
    const before = await link.localCommand('get tempradio');
    if (inactive(before)) return;
    if (!active(before)) throw Error('Unexpected temporary channel. Verify the target on its saved channel.');
    await link.closeRadioSession();
    await link.localCommand('normalradio');
    for (let i=0;i<15;i++) {
      await wait(1000);
      if (inactive(await link.localCommand('get tempradio'))) return;
    }
    throw Error('Check that the Companion has returned to its saved channel');
  }
  function finalIdentity(self, status, ver) {
    if (ver.split(/\s/)[0] !== release || !/^self body=662016 image=662072 base_hash=b68553935bb1f91c\b/i.test(self)
        || !/\bhw=RAK_3401\b/.test(status) || !/\btarget:2FA509C1\b/i.test(status))
      throw Error('The target did not report the expected 1.19.0.2 Reduced image');
  }
  async function verify(link,key,password) {
    await link.resetRemoteSession(key,password);
    await link.verifyPeer(key,password);
    const read = async text => clean(await link.remoteCommand(key,password,text));
    finalIdentity(await read('ota self'),await read('ota status'),await read('ver'));
  }
  async function prepare(version, local) {
    if (!sources.some(s => s.version===version)) throw Error('Unsupported RAK3401 release');
    const request = await fetch('../_data/rak3401-migration-v1.b64',{redirect:'error'});
    if (!request.ok) throw Error('Cannot load migration receiver');
    const encoded = await request.text();
    if (encoded.length > 12000) throw Error('Oversized migration receiver');
    const receiver = Uint8Array.from(atob(encoded),c => c.charCodeAt(0));
    let target = local;
    if (!target) {
      try {
        const dest = {targetId:0x2fa509c1,hwId:'RAK_3401',version:0x01100700};
        target = (await globalThis.LoraOtaCatalog.load({name,url,version:release},dest)).bytes;
      } catch (_) { throw Error('Cannot load the pinned release. Choose its original Reduced OTA ZIP below.'); }
    }
    return build(version,target,receiver);
  }

  // Resume only serves the existing chain. In particular it never sends
  // ota install, cancels a download or writes another administrative command.
  async function migrate({link,key,password,mode,local,confirm,log,signal}) {
    if (!link.otaSupported || !link.localCliSupported || !(link.usbRawFrameMax>=188) ||
        link.otaRadioProfile || link.usesUsbFolderFallback || link.serving || link.failure)
      throw Error('Use an idle, guarded USB Companion with primary radio and 188-byte raw commands');
    if (mode==='verify') {
      await normal(link);
      await verify(link,key,password);
      return true;
    }
    if (mode!=='start' && mode!=='resume') throw Error('Invalid migration mode');
    const resume = mode==='resume';
    let version = sources[0].version; // All three routes share the exact same five remaining packages.
    if (!resume) {
      await link.verifyPeer(key,password);
      const read = async text => clean(await link.remoteCommand(key,password,text));
      const ver = await read('ver');
      version = identify(await read('ota self'),await read('ota status'),ver);
      const peer = (await read('get radio')).split(',').map(Number);
      const radio = clean(await link.localCommand('get radio')).split(',').map(Number);
      if (radio.length!==4 || peer.length!==4 || !(radio[0]>=902 && radio[0]<=928) ||
          !radio.every((n,i)=>Math.abs(n-peer[i])<0.001))
        throw Error('Use matching saved 902-928 MHz primary settings for the final check');
    }
    const before = await link.localCommand('get tempradio');
    if (!inactive(before) && !active(before)) throw Error('Finish the other temporary radio session first');
    if (!/^off\b/i.test(clean(await link.localCommand('get radio.rxps'))))
      throw Error('Turn off RX power saving on the USB Companion first');
    log('Checking all six packages locally');
    const plan = await prepare(version, local);
    if (signal?.aborted || !confirm(resume ? 'Resume the five pinned receiver transfers' :
        'Install 1.19.0.2 Reduced from '+version+' in six stages')) return false;
    if (resume) {
      await link.closeRadioSession();
      await tune(link);
    } else await bootstrap(plan,link,key,password,log,{tune:true,signal});
    await serveRemaining(plan,link,log,signal);
    log('Waiting for the final bootloader apply. Keep power connected.');
    await normal(link);
    // DATA requests and completion hints are public. Only an authenticated
    // response from the selected public key can establish success.
    for (let i=0;i<110;i++) {
      await wait(1000);
      if (signal?.aborted || !link.running) throw Error('Final verification pending');
    }
    log('Checking the selected repeater on its saved radio settings');
    await verify(link,key,password);
    return true;
  }
  return {build,bootstrap,serveRemaining,identity,identify,download,prepare,migrate,verify,finalIdentity,active};
});
