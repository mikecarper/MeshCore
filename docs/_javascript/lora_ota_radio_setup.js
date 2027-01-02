/* Explicit, guarded temporary-channel setup. Importing performs no I/O. */
(function (root, factory) {
  const profiles = typeof module === 'object' && module.exports ? require('./lora_ota_region_profiles.js') : root.LoraOtaRegionProfiles;
  const api = factory(profiles);
  if (typeof module === 'object' && module.exports) module.exports = api;
  else root.LoraOtaRadioSetup = api;
})(typeof globalThis !== 'undefined' ? globalThis : this, function (profiles) {
  'use strict';
  const bandwidths = [7.8, 10.4, 15.6, 20.8, 31.25, 41.7, 62.5, 125, 250, 500];
  const gfskSpeeds = [
    {level: 1, bitRate: 80000, bandwidth: 187.2},
    {level: 2, bitRate: 150000, bandwidth: 234.3},
    {level: 3, bitRate: 300000, bandwidth: 467}
  ];
  const gfskProfiles = [
    {id: 'eu-gfsk', name: 'EU', frequency: 869.525, maxLevel: 2},
    {id: 'gfsk-433', name: '433', frequency: 433.175, maxLevel: 2},
    {id: 'gfsk-864', name: '864', frequency: 864.100, maxLevel: 2},
    {id: 'gfsk-915', name: '915', frequency: 915.000, maxLevel: 3}
  ];
  const gfskSpeed = bandwidth => gfskSpeeds.find(speed => speed.bandwidth === bandwidth);
  const gfskProfile = ([frequency, bandwidth, sf, cr]) => sf === 0 && cr === 0 &&
    gfskProfiles.find(profile => profile.frequency === frequency && gfskSpeed(bandwidth)?.level <= profile.maxLevel);
  function recommendGfsk(savedTuple) {
    const known = profiles?.recommend(savedTuple);
    // Use a recognized mesh preset as a hint. Both devices still have to
    // advertise qualification for the exact GFSK profile and rate.
    const id = {'eu868': 'eu-gfsk', 'eu433': 'gfsk-433', 'us-ca': 'gfsk-915'}[known?.id];
    return gfskProfiles.find(profile => profile.id === id);
  }
  const fullKey = value => typeof value === 'string' && /^[0-9a-f]{64}$/i.test(value);
  const bare = value => String(value).trim().replace(/^>\s*/, '').trim();
  const same = (a, b) => a.length === b.length && a.every((v, i) => Math.abs(v - b[i]) <= (i === 0 ? 0.001 : 0.00001));
  const formatRadio = tuple => [Number(tuple[0]).toFixed(3), ...tuple.slice(1)].join(',');
  const diagnostic = value => String(value).replace(/[^\x20-\x7e]/g, ' ').replace(/\s+/g, ' ').trim().slice(0, 160);
  function need(ok, message) { if (!ok) throw Error(message); }
  function settings(value) {
    need(value && typeof value === 'object' && !Array.isArray(value), 'Choose temporary radio settings.');
    const {frequency, bandwidth, sf, cr, minutes, preamble} = value;
    need([frequency, bandwidth, sf, cr, minutes, preamble].every(n => typeof n === 'number' && Number.isFinite(n)),
      'Temporary radio settings must be finite numbers.');
    const gfsk = gfskProfile([frequency, bandwidth, sf, cr]);
    if (gfsk) {
      need(Number.isInteger(minutes) && minutes >= 1 && minutes <= 120 && preamble === 32,
        'GFSK needs a window of 1 to 120 minutes and a 32-bit preamble.');
      const gfskLevel = value.gfskLevel ?? gfskSpeed(bandwidth).level;
      need(gfskLevel === 0 || gfskLevel === gfskSpeed(bandwidth).level, 'GFSK speed does not match the radio settings.');
      return {frequency, bandwidth, sf, cr, minutes, preamble, gfskLevel};
    }
    need(frequency >= 150 && frequency <= 2500 && bandwidths.includes(bandwidth) &&
      Number.isInteger(sf) && sf >= 5 && sf <= 12 && Number.isInteger(cr) && cr >= 4 && cr <= 8 &&
      Number.isInteger(minutes) && minutes >= 1 && minutes <= 10080 &&
      Number.isInteger(preamble) && preamble >= 1 && preamble <= 65535, 'Temporary radio settings are outside the supported ranges.');
    return {frequency, bandwidth, sf, cr, minutes, preamble};
  }
  function commands(value, {sourceProfile = 0, targetProfile = 0} = {}) {
    const v = settings(value);
    need([sourceProfile, targetProfile].every(n => n === 0 || n === 1), 'Invalid OTA radio profile.');
    const tuple = [v.frequency.toFixed(3), v.bandwidth, v.sf, v.cr];
    need(!gfskProfile([v.frequency, v.bandwidth, v.sf, v.cr]) || !(sourceProfile || targetProfile),
      'GFSK uses the primary radio.');
    const primaryCommand = 'tempradio ' + [...tuple, v.minutes, v.preamble].join(',');
    const secondaryCommand = 'set tempradio2 ' + [...tuple, 'rxtx', v.minutes, v.preamble].join(',');
    return {target: targetProfile ? secondaryCommand : primaryCommand,
      source: sourceProfile ? secondaryCommand : primaryCommand, manual: primaryCommand};
  }
  // Older firmware may not implement this read, or its browser gateway may
  // reject the command. A transport failure is not an unsupported command.
  async function readFhssStrict(read) {
    try {
      return /^on$/i.test(bare(await read('get fhss.strict')));
    } catch (error) {
      if (error?.companionErrorCode === 1) return false;
      throw error;
    }
  }
  function automaticBandwidth(primaryBandwidth, fhssStrict) {
    return primaryBandwidth === 500 || fhssStrict === true ? 500 : 250;
  }
  function recommend(savedTuple, fhssStrict = false) {
    if (!Array.isArray(savedTuple) || savedTuple.length !== 4 || savedTuple.some(n => typeof n !== 'number' || !Number.isFinite(n)) ||
        savedTuple[0] < 902 || savedTuple[0] > 928 || !bandwidths.includes(savedTuple[1]) ||
        !Number.isInteger(savedTuple[2]) || savedTuple[2] < 5 || savedTuple[2] > 12 ||
        !Number.isInteger(savedTuple[3]) || savedTuple[3] < 4 || savedTuple[3] > 8) return null;
    // A North American example, separated from the saved channel's
    // occupied bandwidth. This does not establish regional permission or RF quiet.
    const separation = (savedTuple[1] + automaticBandwidth(savedTuple[1], fhssStrict)) / 2000 + 0.025;
    return [909.95, 908.5, 907.5, 911.5].find(f => Math.abs(f - savedTuple[0]) > separation) ?? null;
  }
  function offsetProfile(savedTuple, bandwidth, known) {
    if (!known?.bounds) return null;
    const frequency = Math.round((savedTuple[0] + 0.200) * 1000) / 1000;
    const shifted = {frequency, bandwidth, sf:savedTuple[2], cr:savedTuple[3]};
    if (!profiles.fitsBand({...known, ...shifted})) return null;
    return {...shifted, id:'offset', label:'Current primary + 200 kHz',
      selection:'offset', matched:false, ambiguous:known.ambiguous};
  }
  function recommendProfile(savedTuple, options = {}) {
    try {
      if (!options || typeof options !== 'object' || Array.isArray(options)) return null;
      // Retain the previous (savedTuple, activeReadback) call shape for pages
      // already using the temporary-channel helper.
      const region = options.region === undefined ? 'auto' : options.region;
      const active = options.active === undefined && options.state ? options : options.active;
      if (region !== 'auto') return profiles?.recommend(savedTuple, {region,hardware:options.hardware}) || null;
      if (active?.state === 'active') {
        const tuple = active.tuple;
        if (!Array.isArray(tuple) || tuple.length !== 4) return null;
        settings({frequency:tuple[0],bandwidth:tuple[1],sf:tuple[2],cr:tuple[3],minutes:1,preamble:active.preamble});
        return {id:'active',label:'Current temporary channel',frequency:tuple[0],bandwidth:tuple[1],sf:tuple[2],cr:tuple[3],
          preamble:active.preamble,selection:'active',matched:false,ambiguous:false};
      }
      const known = profiles?.recommend(savedTuple, {hardware:options.hardware});
      if (!known) return null;
      const bandwidth = automaticBandwidth(savedTuple[1], options.fhssStrict);
      const offset = options.stagedOffset && offsetProfile(savedTuple, bandwidth, known);
      if (offset) return offset;
      if (known.selection === 'saved' && bandwidth !== known.bandwidth) known.label = 'Saved primary frequency';
      return {...known, bandwidth};
    } catch (_) { return null; }
  }
  function primary(reply) {
    const m = bare(reply).match(/^(\d+(?:\.\d+)?),(\d+(?:\.\d+)?),(\d+),(\d+)$/);
    need(m, 'Cannot verify saved primary radio settings.');
    const tuple = m.slice(1).map(Number);
    need(!gfskProfile(tuple), 'Cannot verify saved primary radio settings.');
    settings({frequency: tuple[0], bandwidth: tuple[1], sf: tuple[2], cr: tuple[3], minutes: 1, preamble: 1});
    return tuple;
  }
  function temporary(reply) {
    const text = bare(reply);
    if (/^(?:off|inactive|TempRadio inactive)$/i.test(text)) return {state: 'off'};
    if (/^(?:pending|TempRadio pending:)(?:\s|$)/i.test(text)) return {state: 'pending'};
    // CommonCLI returns five numeric fields; Full Companion names the
    // preamble after its active-window text. Neither may omit the preamble.
    const m = text.match(/^(\d+(?:\.\d+)?),(\d+(?:\.\d+)?),(\d+),(\d+),(\d+)$/) ||
      text.match(/^(?:TempRadio active:\s*)?(\d+(?:\.\d+)?),(\d+(?:\.\d+)?),(\d+),(\d+)(?:\s+\d+s left)?,preamble=(\d+)$/i);
    need(m, 'Cannot verify temporary radio state and preamble.');
    const tuple = m.slice(1, 5).map(Number), preamble = Number(m[5]);
    settings({frequency: tuple[0], bandwidth: tuple[1], sf: tuple[2], cr: tuple[3], minutes: 1, preamble});
    return {state: 'active', tuple, preamble};
  }
  function off(reply) { return /^(?:off(?: \((?:manual|automatic allowed)\))?|inactive)$/i.test(bare(reply)); }
  function emptySchedule(reply) { return /^(?:-none-|none|slots:)$/i.test(bare(reply)); }
  function policy(reply) {
    const text = bare(reply), result = {};
    for (const name of ['hops', 'autofetch', 'autoinstall']) {
      const values = [...text.matchAll(new RegExp('\\b' + name + '=([a-z0-9]+)\\b', 'gi'))];
      need(values.length === 1, 'Cannot verify the OTA ' + name + ' policy.');
      result[name] = values[0][1].toLowerCase();
    }
    need(/^[0-8]$/.test(result.hops) && ['off', 'any', 'signed'].includes(result.autofetch) &&
      ['off', 'trusted'].includes(result.autoinstall), 'Unknown OTA policy; setup cannot continue.');
    return result;
  }
  function keyProof(reply, key) {
    const text = bare(reply);
    need(fullKey(text) && text.toLowerCase() === key, 'The selected target did not prove its complete public key.');
  }
  function unsupported(reply, command = '') {
    const text = bare(reply).toLowerCase();
    return /^(?:error: (?:unsupported|radio profiles unsupported|profiles unsupported)|err:? unsupported|unsupported|unknown command)$/.test(text) ||
      !!command && (text === 'unknown config' || text === 'unknown config: ' + command.replace(/^get /, '').toLowerCase());
  }
  function requiredReply(reply, command, source = false) {
    if (unsupported(reply, command)) {
      const error = Error((source ? 'USB ' + (source === 'repeater' ? 'Repeater' : 'Companion') : 'Target') + ' firmware cannot report ' + command +
        '. Update its firmware using USB or another supported method before using automatic LoRa updates.');
      if (source) error.sourceUpdateRequired = source === 'repeater' ? 'repeater' : 'companion';
      throw error;
    }
    return reply;
  }
  function secondary(reply, command = 'get radio2') {
    const text = bare(reply);
    if (unsupported(reply, command)) return {state: 'unsupported'};
    if (off(reply)) return {state: 'off', intent: text.toLowerCase()};
    const m = text.match(/^(\d+(?:\.\d+)?),(\d+(?:\.\d+)?),(\d+),(\d+),(rx|rxtx),(\d+)( \(auto\))?((?:;[^\r\n]*)?)$/i);
    need(m, 'Cannot verify secondary radio settings.');
    const tuple = m.slice(1, 5).map(Number), preamble = Number(m[6]);
    settings({frequency: tuple[0], bandwidth: tuple[1], sf: tuple[2], cr: tuple[3], minutes: 1, preamble});
    return {state: 'configured', tuple, mode: m[5].toLowerCase(), preamble,
      automatic: !!m[7], autoOwned: /; auto-owned(?:;|$)/i.test(m[8])};
  }
  async function readTemporary(read, profile) {
    need(profile === 0 || profile === 1, 'Invalid OTA radio profile.');
    const raw = await read(profile ? 'get tempradio2' : 'get tempradio');
    if (unsupported(raw, profile ? 'get tempradio2' : 'get tempradio')) return {state: 'unsupported', profile, raw};
    if (!profile) {
      let state;
      try { state = temporary(raw); }
      catch (error) { error.message += ' Readback: ' + diagnostic(raw); throw error; }
      return {...state, radio: state.tuple, profile, raw};
    }
    const config = secondary(raw, 'get tempradio2');
    if (config.state === 'off') return {state: 'off', profile, raw};
    need(config.state === 'configured' && config.mode === 'rxtx', 'Temporary secondary radio must use RXTX mode.');
    const liveStatus = await read('get radio2.status'), text = bare(liveStatus);
    if (/^radio2 change pending (?:storage commit \(retrying\)|reply transmission); previous channel retained$/i.test(text))
      return {state: 'pending', profile, raw, liveStatus};
    const m = text.match(/^(off|rx|rxtx); RX=\d+,\d+ TX=\d+,\d+ switches=\d+ errors=\d+ max=\d+us preamble=(\d+),(\d+)(?:;[^\r\n]*)?$/i);
    need(m, 'Cannot verify live secondary radio state.');
    // The temporary getter can already show a pending configuration. Only an
    // unused-off -> live-RXTX transition with its effective preamble is credited.
    // These cached CLI fields do not prove a hardware frequency or generation.
    const active = m[1].toLowerCase() === 'rxtx' && Number(m[3]) === config.preamble;
    return {state: active ? 'active' : 'pending', tuple: config.tuple, radio: config.tuple, preamble: config.preamble, profile, raw, liveStatus};
  }
  function schedule(reply, command) {
    if (unsupported(reply, command)) return {unsupported: true};
    if (emptySchedule(reply)) return {empty: true};
    const text = bare(reply);
    need(/^slots:(?: \d+@\d+)*$/.test(text) || /^\d+:[0-9.,@ -]+$/.test(text), 'Cannot verify scheduled radio settings.');
    return {empty: false, value: text};
  }
  function secondarySignature(config) {
    if (config.state !== 'configured') return JSON.stringify(config);
    return JSON.stringify({...config, preamble: config.automatic ? 0 : config.preamble});
  }
  function crossing(reply) {
    if (unsupported(reply, 'get radio2.cross')) return 'unsupported';
    const result = bare(reply).toLowerCase();
    need(['off', 'on', 'auto'].includes(result), 'Cannot verify secondary crossing policy.');
    return result;
  }
  const defaultWait = ms => new Promise(resolve => setTimeout(resolve, ms));
  function rfTimeout(error, link) {
    return !link.failure && !link.peerFailure && !error?.otaUsbTimeout &&
      !['USB Companion', 'USB Repeater'].includes(error?.otaEndpoint) &&
      error?.loraReplyTimeout === true;
  }
  async function prepare(link, key, password, value, options = {}) {
    const v = settings(value);
    if (v.gfskLevel !== 0) return prepareOnce(link, key, password, v, options);

    const {progress = () => {}, canContinue, wait = defaultWait, now = Date.now,
      fallbackPreamble = 128, fallbackRadio} = options;
    const sourceKey = link?.sourceKey;
    need(fullKey(key), 'Select the complete target public key before preparing the channel.');
    const active = () => need(link && !link.failure && !link.peerFailure && !link.serving &&
      link.sourceKey === sourceKey && link.knownRepeater?.toLowerCase() === key.toLowerCase() &&
      (!canContinue || canContinue() === true), 'The channel probe stopped before the next radio change.');
    const changedSettings = [];
    try {
      for (const speed of [gfskSpeeds[1], gfskSpeeds[0]]) {
        active();
        const trial = {};
        try {
          const result = await prepareOnce(link, key, password, {...v, bandwidth: speed.bandwidth, gfskLevel: speed.level},
            {...options, gfskTrial: trial});
          return {...result, changedSettings: [...changedSettings, ...result.changedSettings]};
        } catch (error) {
          changedSettings.push(...(error.changedSettings || []));
          active();
          if (error.gfskUnavailable) {
            progress('Skipping GFSK at ' + speed.bitRate / 1000 + ' kb/s. Both radios must report the rate ready.');
            continue;
          }
          if (!trial.restoreAt || !(error.gfskTrialFailed || rfTimeout(error, link))) throw error;
          progress('GFSK at ' + speed.bitRate / 1000 + ' kb/s did not pass. Waiting for the short test windows to expire.');
          while (now() < trial.restoreAt) {
            active();
            await wait(Math.min(1000, trial.restoreAt - now()));
          }
          active();
          const local = command => link.localCommand(command);
          const remote = command => link.remoteCommand(key, password, command);
          need((await readTemporary(local, 0)).state === 'off' && same(primary(await local('get radio')), trial.source),
            'The source has not returned to its original LoRa channel.');
          await link.closeRadioSession();
          active();
          await link.selectOtaRadio(0);
          link.otaTargetProfile = 0;
          await link.verifyPeer(key, password);
          keyProof(await remote('get public.key'), key.toLowerCase());
          need((await readTemporary(remote, 0)).state === 'off' && same(primary(await remote('get radio')), trial.target),
            'The target has not returned to its original LoRa channel.');
          progress('Both radios are back on their original LoRa channels.');
        }
      }
      active();
      progress('GFSK did not qualify. Preparing the LoRa update channel.');
      const [frequency, bandwidth, sf, cr] = primary(await link.localCommand('get radio'));
      const sourceTemp = await readTemporary(command => link.localCommand(command), 0);
      active();
      const lora = fallbackRadio || {frequency, bandwidth, sf, cr, minutes: v.minutes, preamble: fallbackPreamble};
      const autoBandwidth = (!fallbackRadio || options.stagedOffset) && sourceTemp.state === 'off' && !options.resumeDownload;
      const stagedOffset = autoBandwidth && (!!fallbackRadio || v.minutes === 120);
      const result = await prepareOnce(link, key, password, lora,
        {...options, useActivePrimary: fallbackRadio ? options.useActivePrimary : true, stagedOffset, autoBandwidth});
      return {...result, gfskFallback: true, changedSettings: [...changedSettings, ...result.changedSettings]};
    } catch (error) {
      error.changedSettings = [...changedSettings, ...(error.changedSettings || []).filter(change => !changedSettings.includes(change))];
      throw error;
    }
  }
  async function prepareOnce(link, key, password, value, {progress = () => {}, useActivePrimary = false,
      secondaryPreamble, resumeDownload, stagedOffset = false, autoBandwidth = stagedOffset, canContinue,
      wait = defaultWait, now = Date.now, gfskTrial} = {}) {
    let v = settings(value), expected = [v.frequency, v.bandwidth, v.sf, v.cr];
    const gfsk = gfskProfile(expected);
    if(!gfsk&&secondaryPreamble!==undefined)settings({...v,preamble:secondaryPreamble});
    const companion = link?.browserRawSource === true, legacy = companion && link.otaSupported === false && link.usesUsbFolderFallback !== true;
    const unprobedLegacy = legacy && link.usesUsbFolderFallback !== true;
    need(link && !link.serving && !link.failure && (!link.relays || (Array.isArray(link.relays) && link.relays.length === 0)) &&
      (!companion || (link.localCliSupported === true && (legacy || link.usesUsbFolderFallback === true || (link.otaSupported === true && (link.otaMode === undefined || link.otaMode === 'guarded'))))),
      'Automatic channel setup requires an idle direct connection with USB radio controls.');
    need(fullKey(key) && fullKey(link.sourceKey) && fullKey(link.knownRepeater) && key.toLowerCase() === link.knownRepeater.toLowerCase() &&
      key.toLowerCase() !== link.sourceKey.toLowerCase(), 'Select the complete target public key before preparing the channel.');
    for (const method of ['localCommand', 'remoteCommand', 'verifyPeer', 'closeRadioSession', 'resetRemoteSession', 'selectOtaRadio',
      ...(companion ? ['applyTemporaryRadio'] : [])]) need(typeof link[method] === 'function', 'This connection cannot safely prepare a temporary channel.');
    key = key.toLowerCase();
    const remote = (command, options) => link.remoteCommand(key, password, command, options), local = command => link.localCommand(command);
    const checkGfskContinuation = () => {
      if (gfsk && canContinue) need(canContinue() === true, 'The GFSK setup was stopped before the next radio change.');
    };
    const stagedId=status=>{
      const section=/\bdownload:\s*([^|\r\n]+)/i.exec(status)?.[1]||'',ids=[...section.matchAll(/\bid=([a-f0-9]{8})\b/gi)];
      return ids.length===1?ids[0][1].toLowerCase():null;
    };
    let targetAttempted = false, sourceAttempted = false, targetSwitchWrites = 0, pausedTargetSecondary = null, stagedAttempted = false;
    const changedSettings = [];
    async function baseline(label, read, saved) {
      if (!saved) saved = primary(await read('get radio'));
      const temporaryPrimary = await readTemporary(read, 0);
      const sourceKind = label === 'source' && (companion ? 'companion' : 'repeater');
      requiredReply(temporaryPrimary.raw, 'get tempradio', sourceKind);
      need(['off', 'active'].includes(temporaryPrimary.state), label + ' has a pending or unverified primary temporary radio.');
      if (!gfsk && temporaryPrimary.state === 'active')
        need(!gfskProfile(temporaryPrimary.tuple), label + ' is still on GFSK. Wait for its temporary window to expire before using LoRa.');
      const config = await read('ota config');
      const otaPolicy = unprobedLegacy && label === 'source' && unsupported(config) ? null : policy(config);
      let existingDownload = false, idleSourceVerified = false, downloadId = null;
      if (label === 'source') {
        const stats = bare(await read('ota stats')), fetch = [...stats.matchAll(/\bfetch\s+([a-z]+)\b/gi)];
        need(unprobedLegacy && unsupported(stats) || fetch.length === 1 && fetch[0][1].toLowerCase() === 'idle', 'Source has an active or unverified OTA download.');
        const folder = bare(await read('ota folder'));
        need(unprobedLegacy && unsupported(folder) || /^folder=off(?:\s|$)/i.test(folder), 'Source has an attached or unverified OTA folder.');
        idleSourceVerified = fetch.length === 1 && fetch[0][1].toLowerCase() === 'idle' && /^folder=off(?:\s|$)/i.test(folder);
      } else {
        const status = bare(await read('ota status'));
        const idle = /\bno download\b/i.test(status) && !/\bdownload:/i.test(status);
        existingDownload = !idle && /\bdownload:\s*[^|\r\n]+/i.test(status) && !/\bno download\b/i.test(status);
        need(idle || existingDownload, 'Target OTA download state cannot be verified.');
        downloadId=stagedId(status);
      }
      const savedSecondary = secondary(await read('get radio2'));
      const temporarySecondary = secondary(await read('get tempradio2'), 'get tempradio2');
      const cross = crossing(await read('get radio2.cross'));
      need(cross !== 'on', 'Automatic setup cannot use existing radio2 crossing on; turn crossing off or use manual setup.');
      need(cross !== 'auto' || temporarySecondary.state !== 'configured',
        'Automatic crossing with an existing temporary radio2 would duplicate OTA traffic; turn crossing off or use manual setup.');
      const schedules = {};
      for (const command of ['get radioat', 'get tempradioat', 'get radioat2', 'get tempradioat2']) {
        const reply = await read(command), status = schedule(reply, command);
        // Full Companion implements no primary scheduler. Its exact shared
        // callback rejection is a known absence, not an unknown-state bypass.
        const absentPrimary = companion && label === 'source' && (command === 'get radioat' || command === 'get tempradioat') && unsupported(reply, command);
        if (command === 'get radioat' || command === 'get tempradioat')
          need(absentPrimary || status.empty === true, label + ' has scheduled or unverified primary settings.');
        else need(!status.unsupported || savedSecondary.state === 'unsupported' || temporarySecondary.state === 'unsupported',
          label + ' secondary schedules cannot be verified.');
        schedules[command] = status;
      }
      const secondaryFree = savedSecondary.state === 'off' && temporarySecondary.state === 'off' && cross === 'off' &&
        schedules['get radioat2'].empty === true && schedules['get tempradioat2'].empty === true;
      // Borrow only an ordinary saved profile. A temporary override pauses its
      // normal traffic without rewriting its tuple, preamble or permission.
      // Firmware restores that saved profile on reboot or lease expiry. Never
      // replace a timed session, schedule or another automatic runtime owner.
      const secondaryRestorable = label === 'target' && savedSecondary.state === 'configured' && !savedSecondary.autoOwned;
      const secondaryBorrowable = secondaryRestorable && temporarySecondary.state === 'off' && cross === 'off' &&
        schedules['get radioat2'].empty === true && schedules['get tempradioat2'].empty === true;
      const matchingSecondary = temporarySecondary.state === 'configured' && same(temporarySecondary.tuple.slice(0, 3), expected.slice(0, 3));
      const overlappingSecondary = [savedSecondary, temporarySecondary].some(config => config.state === 'configured' &&
        Math.abs(config.tuple[0] - v.frequency) <= (config.tuple[1] + v.bandwidth) / 2000 + 0.001);
      let adoptSecondary = false;
      if (matchingSecondary && (savedSecondary.state === 'off' || secondaryRestorable) && cross === 'off' &&
          schedules['get radioat2'].empty === true && schedules['get tempradioat2'].empty === true &&
          same(temporarySecondary.tuple, expected) && temporarySecondary.preamble === v.preamble && temporarySecondary.mode === 'rxtx') {
        adoptSecondary = (await readTemporary(read, 1)).state === 'active';
      }
      const adoptPrimary = temporaryPrimary.state === 'active' && same(temporaryPrimary.tuple, expected) && temporaryPrimary.preamble === v.preamble;
      const overlapsPrimary = Math.abs(saved[0] - v.frequency) <= (saved[1] + v.bandwidth) / 2000 + 0.001;
      return {saved, temporaryPrimary, savedSecondary, temporarySecondary, cross, schedules, secondaryFree, secondaryBorrowable, secondaryRestorable, matchingSecondary, overlappingSecondary,
        overlapsPrimary, adoptPrimary, adoptSecondary, otaPolicy, existingDownload, idleSourceVerified, downloadId};
    }
    function sameSaved(a, b) {
      return same(a.saved, b.saved) && secondarySignature(a.savedSecondary) === secondarySignature(b.savedSecondary) && a.cross === b.cross &&
        JSON.stringify(a.schedules) === JSON.stringify(b.schedules);
    }
    async function expiredOwnedDownload(source,target) {
      const record=resumeDownload?.record,info=resumeDownload?.info;
      if(!record||!['pull attempted','ready'].includes(record.phase)||
        record.source?.toLowerCase()!==link.sourceKey.toLowerCase()||record.target?.toLowerCase()!==key||
        !/^[a-f0-9]{8}$/.test(record.id||'')||record.id!==target.downloadId||
        !/^[a-f0-9]{64}$/.test(record.packageHash||'')||!(info?.blob instanceof Uint8Array)||
        !(info.merkleRoot instanceof Uint8Array)||Array.from(info.merkleRoot,b=>b.toString(16).padStart(2,'0')).join('')!==record.id||
        !source.idleSourceVerified||!Number.isSafeInteger(record.radio?.expiresAt)||record.radio.expiresAt>now()||
        [source,target].some(state=>state.temporaryPrimary.state!=='off'||state.temporarySecondary.state!=='off'||!required(state)))return false;
      const cryptoApi=globalThis.crypto?.subtle||(typeof require==='function'?require('node:crypto').webcrypto.subtle:null);
      if(!cryptoApi)return false;
      const digest=new Uint8Array(await cryptoApi.digest('SHA-256',info.blob));
      return Array.from(digest,b=>b.toString(16).padStart(2,'0')).join('')===record.packageHash;
    }
    function required(state) {
      return state.otaPolicy === null || state.otaPolicy.hops === '0' &&
        state.otaPolicy.autofetch === 'off' && state.otaPolicy.autoinstall === 'off';
    }
    async function prerequisites(endpoint, read, before) {
      const changes = [];
      // RXPS is a user preference, not an OTA prerequisite. Radio2 suspends
      // duty cycling itself; primary updates use the verified temporary link.
      // Older firmware may expose RXPS differently or reject a live setter.
      for (const name of before.otaPolicy ? ['autofetch', 'autoinstall', 'hops'] : []) {
        const desired = name === 'hops' ? '0' : 'off';
        if (before.otaPolicy[name] !== desired) changes.push({setting: 'ota.' + name, before: before.otaPolicy[name], after: desired,
          command: 'ota config ' + name + ' ' + desired, restoreCommand: 'ota config ' + name + ' ' + before.otaPolicy[name]});
      }
      for (const change of changes) {
        const entry = {...change, endpoint, key: endpoint === 'source' ? link.sourceKey.toLowerCase() : key, confirmed: false};
        changedSettings.push(entry);
        progress('Changing saved ' + endpoint + ' setting ' + change.setting + ' to ' + change.after + '. Setup changes will be retained.');
        // A lost or differently worded acknowledgement does not tell us
        // whether a setter applied. Send it once, then resolve using GETs.
        try { await read(change.command); } catch (_) { /* Read back below. */ }
        for (let attempt = 0; attempt < 3 && !link.failure; attempt++) {
          if (attempt) await wait(250);
          try {
            const observed = policy(await read('ota config'))[change.setting.slice(4)];
            if (observed === change.after) { entry.confirmed = true; break; }
          } catch (_) { /* Only read-only verification may be retried. */ }
        }
        if (!entry.confirmed) {
          entry.uncertain = true;
          throw Error('Could not verify ' + (endpoint === 'source' ? 'USB source' : 'target') + ' ' + change.setting +
            '=' + change.after + ' using ota config. ' + (link.failure ? 'Reconnect the USB source, then select Prepare update.' :
              'Select Prepare update to recheck the current settings.'));
        }
        progress((endpoint === 'source' ? 'USB source' : 'Target') + ' ' + change.setting + '=' + change.after + ' verified.');
      }
    }
    async function verifyActive(read, profile, label, trialEnd = null) {
      const start = now();
      need(Number.isFinite(start), 'Invalid temporary-channel clock.');
      let previous = start, state;
      const details = () => ' Requested: ' + formatRadio(expected) + ',preamble=' + v.preamble +
        '. Reported: ' + (state.state === 'active' ? formatRadio(state.tuple) + ',preamble=' + state.preamble : state.state) +
        '. Readback: ' + diagnostic(state.raw);
      for (let attempt = 0; attempt < 71; attempt++) {
        const before = now();
        need(Number.isFinite(before) && before >= previous, 'Invalid temporary-channel clock.');
        if (attempt && before - start >= 35000) break;
        state = await readTemporary(read, profile);
        const after = now();
        need(Number.isFinite(after) && after >= before, 'Invalid temporary-channel clock.');
        previous = after;
        if (state.state === 'active' && same(state.tuple, expected) && state.preamble === v.preamble) return state;
        if (trialEnd !== null && after >= trialEnd && state.state === 'off')
          throw Error(label + ' temporary trial window expired before verification.' + details());
        // Older targets cannot report a pending primary mutation: they keep
        // showing off or the previous active tuple until queued TX drains.
        // Poll only GETs, including old active readbacks; never repeat a setter
        // or accept a different tuple/preamble as proof of the new channel.
        if (!attempt) progress('Waiting for ' + label.toLowerCase() + ' temporary radio to apply the requested settings.' + details());
        if (after - start >= 35000) break;
        await wait(Math.min(500, 35000 - (after - start)));
      }
      throw Error(label + ' selected temporary radio differs from the requested settings after 35 seconds.' + details());
    }
    function samePrimary(a, b) {
      return a.state === b.state && (a.state === 'off' || same(a.tuple, b.tuple) && a.preamble === b.preamble);
    }
    async function preserved(read, before, chosen, label) {
      need(same(primary(await read('get radio')), before.saved) &&
        secondarySignature(secondary(await read('get radio2'))) === secondarySignature(before.savedSecondary) &&
        crossing(await read('get radio2.cross')) === before.cross,
        label + ' saved primary, secondary or crossing settings changed.');
      if (!chosen) need(secondarySignature(secondary(await read('get tempradio2'), 'get tempradio2')) === secondarySignature(before.temporarySecondary),
        label + ' existing temporary secondary settings changed.');
    }
    try {
      progress('Checking both radios before changing the temporary channel.');
      if (typeof link.probeOtaRadio === 'function') await link.probeOtaRadio();
      await link.verifyPeer(key, password); keyProof(await remote('get public.key'), key);
      if (gfsk) {
        if (companion && link.otaSupported !== true)
          throw Object.assign(Error('GFSK needs a current Companion with guarded OTA support.'), {gfskUnavailable: true});
        const command = gfsk.name === 'EU' ? 'get ota.gfsk' : 'get ota.gfsk ' + gfsk.name;
        const pattern = new RegExp('^GFSK ' + gfsk.name + ' (80000|150000|300000) (?:ready|active)(?: levels=([1-7]))?$');
        const validMask = (1 << gfsk.maxLevel) - 1;
        const levelBit = speed => 1 << (speed.level - 1);
        const mask = reply => {
          const match = pattern.exec(bare(reply));
          if (!match) return 0;
          const advertised = gfskSpeeds.find(speed => speed.bitRate === Number(match[1]));
          // Older EU level 1 used a different filter in command readback.
          if (!match[2] && gfsk.name === 'EU' && advertised.level === 1) return 0;
          const levels = match[2] ? Number(match[2]) : levelBit(advertised);
          return (levels & levelBit(advertised)) && !(levels & ~validMask) ? levels : 0;
        };
        const localLevels = mask(await local(command));
        const requestedBit = 1 << (v.gfskLevel - 1);
        const common = gfskTrial && !(localLevels & requestedBit) ? 0 : localLevels & mask(await remote(command));
        const speed = gfskSpeeds.slice().reverse().find(speed => (common & levelBit(speed)) &&
          (!v.gfskLevel || speed.level === v.gfskLevel));
        if (!speed) throw Object.assign(Error('Both radios need the selected GFSK profile ready at the same rate. Check firmware, radio2 and the airtime startup guard, or choose a LoRa profile.'),
          {gfskUnavailable: true});
        v.bandwidth = speed.bandwidth;
        expected = [v.frequency, v.bandwidth, v.sf, v.cr];
        progress(gfsk.frequency.toFixed(3) + ' MHz GFSK level ' + speed.level + ' at ' + speed.bitRate / 1000 + ' kb/s.');
        useActivePrimary = false;
        stagedOffset = false;
      }
      // Legacy raw-packet transmission is tied to the saved primary tuple.
      // Align both temporary windows automatically; never rewrite that tuple.
      // Modern sources can keep a user's already-active temporary channel.
      const current = useActivePrimary && !legacy ? await readTemporary(local, 0) : null;
      if (legacy || current?.state === 'active') {
        expected = legacy ? primary(await local('get radio')) : current.tuple;
        need(!gfskProfile(expected), 'The source is still on GFSK. Wait for its temporary window to expire before using LoRa.');
        v = settings({...v, frequency: expected[0], bandwidth: expected[1], sf: expected[2], cr: expected[3],
          preamble: legacy ? v.preamble : current.preamble});
      }
      // Pick one transfer width before calculating overlaps or adopting a
      // lease. The remote end may require BW500 even when the preview did not.
      const automatic = autoBandwidth && !gfsk && !legacy && !resumeDownload && current?.state !== 'active';
      let sourceSaved, targetSaved;
      if (automatic) {
        sourceSaved = primary(await local('get radio'));
        targetSaved = primary(await remote('get radio'));
        const widest = Math.max(sourceSaved[1], targetSaved[1]);
        const strict = widest !== 500 && (await readFhssStrict(local) || await readFhssStrict(remote));
        v.bandwidth = automaticBandwidth(widest, strict);
        expected[1] = v.bandwidth;
        const known = profiles?.recommend(sourceSaved);
        need(!known?.bounds || profiles.fitsBand({...known, ...v}),
          'The automatic LoRa bandwidth would exceed this profile’s band. Choose a suitable update channel manually.');
      }
      progress('Preparing both radios on ' + formatRadio(expected) + (legacy ? ' (Companion compatibility channel).' : '.'));
      const source = await baseline('source', local, sourceSaved), target = await baseline('target', remote, targetSaved);
      progress('Target saved primary: ' + formatRadio(target.saved) + '; temporary primary: ' +
        (target.temporaryPrimary.state === 'active' ? formatRadio(target.temporaryPrimary.tuple) + ',preamble=' + target.temporaryPrimary.preamble : target.temporaryPrimary.state) +
        '; temporary radio2: ' + (target.temporarySecondary.state === 'configured' ?
          formatRadio(target.temporarySecondary.tuple) + ',preamble=' + target.temporarySecondary.preamble : target.temporarySecondary.state) + '.');
      need(!legacy || same(source.saved, expected), 'Companion saved channel changed during setup.');
      // Default handoff: keep the admitted primary route alive while creating
      // the two temporary secondaries, then shift them in target/source order.
      // Never borrow an existing secondary or alter either primary lease.
      const effective = state => state.temporaryPrimary.state === 'active' ? state.temporaryPrimary.tuple : state.saved;
      const sourcePrimary=effective(source), targetPrimary=effective(target);
      const knownRegion=profiles?.recommend(sourcePrimary);
      const offset=offsetProfile(sourcePrimary,v.bandwidth,knownRegion);
      if(stagedOffset&&!offset)progress(knownRegion?.bounds
        ? 'The +200 kHz update channel falls outside this recognized radio band; using compatible channel setup.'
        : 'The current channel has no recognized band for an automatic offset; using compatible channel setup.');
      const canStage = stagedOffset && offset && !legacy && !target.existingDownload && !link.serving &&
        link.supportsOtaRadio2 === true && (link.otaRadioProfile ?? 0) === 0 &&
        source.secondaryFree && target.secondaryFree && source.temporaryPrimary.state==='off' &&
        target.temporaryPrimary.state==='off' && same(sourcePrimary,targetPrimary);
      // FHSS suspends Radio2 even if its saved profile reads as off. Only a
      // primary TempRadio window can pause hopping for a fixed-channel update.
      const hopping = async (state, read) => (canStage || !state.overlapsPrimary) &&
        (state.secondaryFree || state.secondaryBorrowable) &&
        /^off \(FHSS active\)$/i.test(bare(await read('get radio2.status')));
      const primaryOnly = automatic && (await hopping(source,local) || await hopping(target,remote));
      if(primaryOnly)progress('FHSS is active. Using temporary primary channels on both radios.');
      if(canStage && !primaryOnly) {
        stagedAttempted=true;
        const sourceKey=link.sourceKey;
        const active=()=>{
          need(!link.serving&&!link.failure&&!link.peerFailure&&link.sourceKey===sourceKey&&
            link.knownRepeater?.toLowerCase()===key&&(!canContinue||canContinue()===true),
            'The connection or update preparation changed; no further radio setting was sent.');
        };
        const checked=async action=>{active();const result=await action();active();return result;};
        const stageLocal=command=>checked(()=>local(command));
        const stageRemote=command=>checked(()=>remote(command));
        const originalPrimary={source:source.temporaryPrimary,target:target.temporaryPrimary};
        const mirror=sourcePrimary.slice(), shifted=[offset.frequency,offset.bandwidth,offset.sf,offset.cr];
        const preamble=secondaryPreamble===undefined?v.preamble:secondaryPreamble;
        settings({frequency:shifted[0],bandwidth:shifted[1],sf:shifted[2],cr:shifted[3],minutes:120,preamble});
        if(Math.abs(shifted[0]-mirror[0]) <= (shifted[1]+mirror[1])/2000+0.006)
          progress('The requested +200 kHz update channel overlaps the normal channel bandwidth; radio1 remains available and interference may remain.');
        await checked(()=>prerequisites('target',stageRemote,target));
        await checked(()=>link.closeRadioSession());await checked(()=>prerequisites('source',stageLocal,source));
        await checked(()=>link.verifyPeer(key,password));keyProof(await stageRemote('get public.key'),key);
        async function primaryStillMatches(read,old,saved,label) {
          const current=await readTemporary(read,0);
          need(samePrimary(current,old)&&same(primary(await read('get radio')),saved),
            label+' primary settings changed during handoff.');
        }
        let targetSettledAt=0;
        async function settleTarget() {
          const t=now();need(Number.isFinite(t),'Invalid temporary-channel clock.');
          const remaining=targetSettledAt-t;if(remaining>0)await checked(()=>wait(remaining));
        }
        async function setSecondary(read,tuple,label,isSource) {
          need(!link.serving&&!link.failure,'The update source changed while preparing the channel.');
          const command=commands({frequency:tuple[0],bandwidth:tuple[1],sf:tuple[2],cr:tuple[3],minutes:120,preamble},
            {sourceProfile:1,targetProfile:1}).source;
          expected=tuple.slice();v={...v,frequency:tuple[0],bandwidth:tuple[1],sf:tuple[2],cr:tuple[3],minutes:120,preamble};
          let failure;
          if(isSource)sourceAttempted=true;else targetAttempted=true;
          try {
            const reply=await (isSource&&companion?checked(()=>link.applyTemporaryRadio(command)):read(command));
            need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(reply).trim()),label+' temporary radio2 was not acknowledged.');
          } catch(error) {
            if(isSource||link.failure||link.peerFailure||!error?.loraReplyTimeout)throw error;
            failure=error;
          }
          try { await verifyActive(read,1,label); }
          catch(error) { throw failure||error; }
          if(!isSource){const t=now();need(Number.isFinite(t),'Invalid temporary-channel clock.');targetSettledAt=t+2500;}
          if(failure)progress(label+' radio2 acknowledgement was lost; its requested state was read back without repeating the write.');
        }
        await primaryStillMatches(stageRemote,originalPrimary.target,target.saved,'Target');
        await primaryStillMatches(stageLocal,originalPrimary.source,source.saved,'Source');
        progress('Preparing temporary radio2 at the current primary channel on the target.');
        await setSecondary(stageRemote,mirror,'Target',false);
        await primaryStillMatches(stageRemote,originalPrimary.target,target.saved,'Target');
        keyProof(await stageRemote('get public.key'),key);
        await checked(()=>link.closeRadioSession());
        await primaryStillMatches(stageLocal,originalPrimary.source,source.saved,'Source');
        progress('Preparing temporary radio2 at the current primary channel on the USB source.');
        await setSecondary(stageLocal,mirror,'Source',true);
        await settleTarget();
        await checked(()=>link.verifyPeer(key,password));keyProof(await stageRemote('get public.key'),key);
        await primaryStillMatches(stageRemote,originalPrimary.target,target.saved,'Target');
        await primaryStillMatches(stageLocal,originalPrimary.source,source.saved,'Source');
        progress('Moving target temporary radio2 to '+shifted[0].toFixed(3)+' MHz while retaining the primary channel.');
        await setSecondary(stageRemote,shifted,'Target',false);
        await primaryStillMatches(stageRemote,originalPrimary.target,target.saved,'Target');
        await checked(()=>link.closeRadioSession());
        await primaryStillMatches(stageLocal,originalPrimary.source,source.saved,'Source');
        progress('Moving source temporary radio2 to '+shifted[0].toFixed(3)+' MHz.');
        await setSecondary(stageLocal,shifted,'Source',true);
        await checked(()=>link.closeRadioSession());link.otaTargetProfile=1;await checked(()=>link.selectOtaRadio(1));
        if(companion&&link.otaSupported===true)await checked(()=>link.resetRemoteSession(key,password));
        await settleTarget();
        await checked(()=>link.verifyPeer(key,password));keyProof(await stageRemote('get public.key'),key);
        await verifyActive(stageRemote,1,'Target');await verifyActive(stageLocal,1,'Source');
        await primaryStillMatches(stageRemote,originalPrimary.target,target.saved,'Target');
        await primaryStillMatches(stageLocal,originalPrimary.source,source.saved,'Source');
        await preserved(stageLocal,source,1,'Source');await preserved(stageRemote,target,1,'Target');
        link.otaStagedOffset=true;
        link.otaLeaseProof={source:link.sourceKey,target:key,tuple:shifted.slice(),preamble,
          sourceProfile:1,targetProfile:1,explicitProfiles:[true,true]};
        progress('Both temporary radio2 channels and target identity verified; primary reception stays available.');
        return {ready:true,source:shifted.slice(),target:shifted.slice(),savedSource:source.saved,savedTarget:target.saved,
          savedSourceSecondary:source.savedSecondary,savedTargetSecondary:target.savedSecondary,
          sourceProfile:1,targetProfile:1,preamble,minutes:120,changedSettings,stagedOffset:true};
      }
      // Raw-only legacy Companions cannot perform a radio2 handoff. Their
      // compatibility path below must still adopt or trial the saved primary
      // channel, including when manual temporary windows are already active.
      if(stagedOffset&&!legacy&&(source.temporaryPrimary.state==='active'||target.temporaryPrimary.state==='active'))
        throw Error('An existing primary temporary window cannot be replaced for the automatic radio2 handoff. Keep the current channel or wait for that window to expire.');
      if(stagedOffset)progress('The staged radio2 handoff is unavailable for this source or existing radio state; using the compatible channel setup.');
      const sourceProfile = !gfsk && !primaryOnly && !legacy && source.temporaryPrimary.state === 'off' && link.supportsOtaRadio2 === true &&
        (source.adoptSecondary || source.secondaryFree && !source.overlapsPrimary) ? 1 : 0;
      const targetProfile = !gfsk && !primaryOnly && target.temporaryPrimary.state === 'off' &&
        (target.adoptSecondary || (target.secondaryFree || target.secondaryBorrowable) && !target.overlapsPrimary) ? 1 : 0;
      const adoptSource = sourceProfile ? source.adoptSecondary : source.adoptPrimary;
      const adoptTarget = targetProfile ? target.adoptSecondary : target.adoptPrimary;
      if (gfskTrial) {
        need(adoptSource && adoptTarget || source.temporaryPrimary.state === 'off' && target.temporaryPrimary.state === 'off',
          'An existing primary temporary window is active. Use the confirmed matching channel or wait for it to expire before probing GFSK.');
        if (!adoptSource && !adoptTarget && !target.existingDownload) {
          gfskTrial.source = source.saved;
          gfskTrial.target = target.saved;
        }
      }
      if (targetProfile && target.secondaryRestorable)
        pausedTargetSecondary = {...target.savedSecondary, tuple: target.savedSecondary.tuple.slice()};
      for (const [label, state, profile] of [['USB source', source, sourceProfile], ['Target', target, targetProfile]]) {
        if (label === 'Target' && pausedTargetSecondary)
          progress('Target: pausing normal radio2 traffic during the update; its saved settings return on reboot or temporary-window expiry.');
        else if (profile) progress(label + ': using temporary radio2; the normal channel stays available.');
        else progress(label + ': using a primary-channel trial (' + (state.temporaryPrimary.state === 'active' ? 'primary temporary channel already active' :
          state.overlapsPrimary ? 'update channel overlaps the normal channel' :
          state.savedSecondary.state === 'unsupported' || state.temporarySecondary.state === 'unsupported' ? 'radio2 unsupported' :
          label === 'USB source' && link.supportsOtaRadio2 !== true ? 'firmware cannot select radio2 for OTA' : 'radio2 already in use') + ').');
      }
      need(!source.matchingSecondary || (sourceProfile === 1 && source.adoptSecondary), 'An existing matching source secondary must be confirmed and selected; no duplicate primary window was created.');
      need(!target.matchingSecondary || (targetProfile === 1 && target.adoptSecondary), 'An existing matching target secondary must be confirmed and selected; no duplicate primary window was created.');
      need(sourceProfile !== 0 || !source.overlappingSecondary, 'The chosen channel overlaps an existing source secondary; choose another channel before setup.');
      need(targetProfile !== 0 || !target.overlappingSecondary, 'The chosen channel overlaps an existing target secondary; choose another channel before setup.');
      // Reconnecting native USB can reset only the RAM profile selector while
      // the leases and download survive. Adopt those exact live leases without
      // changing a setting; package/journal matching remains Session.inspect's
      // separate allowExisting check before any data is sent.
      const resumingExpired=target.existingDownload&&await expiredOwnedDownload(source,target);
      need(!target.existingDownload || (adoptSource && adoptTarget && required(source) && required(target)) || resumingExpired,
        'Target has an existing OTA download. Reuse its verified active channel, or select the same saved package to recover its expired window.');
      if(resumingExpired)progress('Restoring the channel for this browser\'s exact staged package after window expiry; downloaded blocks are retained.');
      // Use a common preamble at both ends of a new radio2 window, including
      // mixed primary/radio2 pairs. Retain proved live windows for recovery.
      if(secondaryPreamble!==undefined&&(sourceProfile||targetProfile)&&!adoptSource&&!adoptTarget)
        v={...v,preamble:secondaryPreamble};
      else if(secondaryPreamble!==undefined&&(sourceProfile||targetProfile)&&v.preamble!==secondaryPreamble)
        progress('Keeping the verified active window at preamble '+v.preamble+' for recovery; the radio2 preference applies to the next new window.');
      const write = commands(v, {sourceProfile, targetProfile});
      // A failed primary-channel trial must return the remote to its normal
      // channel promptly. Radio2 retains the normal channel throughout.
      const trialMinutes = gfskTrial ? 1 : Math.min(2, v.minutes);
      const recordTrial = () => {
        if (gfskTrial?.source) gfskTrial.restoreAt = now() + trialMinutes * 60000 + 5000;
      };
      const short = commands({...v, minutes: trialMinutes}, {sourceProfile, targetProfile});
      const trial = {target: targetProfile ? write.target : short.target, source: sourceProfile ? write.source : short.source};
      // Both complete baselines and the selected full key precede every saved
      // prerequisite write. Target changes come first; source changes cannot
      // invalidate a still-needed guarded remote exchange.
      await prerequisites('target', remote, target);
      await link.closeRadioSession();
      await prerequisites('source', local, source);
      await link.verifyPeer(key, password); keyProof(await remote('get public.key'), key);
      need(required({otaPolicy: policy(await remote('ota config'))}), 'Target prerequisite settings changed before radio setup.');
      if(resumingExpired)need(stagedId(await remote('ota status'))===target.downloadId,
        'The staged download changed before channel recovery; no temporary radio was changed.');
      const dualProbe = companion && !legacy && sourceProfile === 1 && typeof link.probePeerRadio === 'function';
      if (dualProbe) {
        // Keep the admitted primary session intact until the target's first
        // switch request. Enabling source radio2 changes receive dwell times
        // and can change its automatic primary preamble even when the saved
        // primary tuple is unchanged. Do not invalidate our only working link
        // and then demand another old-channel proof before sending the request.
        const sourceFresh = await baseline('source', local);
        need(sameSaved(sourceFresh, source) && samePrimary(sourceFresh.temporaryPrimary, source.temporaryPrimary) &&
          secondarySignature(sourceFresh.temporarySecondary) === secondarySignature(source.temporarySecondary) &&
          (sourceFresh.secondaryFree || sourceFresh.adoptSecondary) && required(sourceFresh),
          'Source radio or prerequisite settings changed before setup; no source write was sent.');
        let oldPreamble = Number(/\bpreamble=(\d+),/i.exec(String(await local('get radio2.status')))?.[1] || 128);
        const started = now(), deadline = started + 90000;
        need(Number.isFinite(started), 'Invalid temporary-channel clock.');
        let previous = started, lastSwitch = started, misses = 0, verified = false, lastProbeError = null;
        const clock = () => {
          const at = now();
          need(Number.isFinite(at) && at >= previous, 'Invalid temporary-channel clock.');
          previous = at; return at;
        };
        const matches = state => state?.state === 'active' && Array.isArray(state.tuple) &&
          same(state.tuple, expected) && state.preamble === v.preamble;
        const originalRead = command => {
          const remaining = deadline - clock();
          need(remaining > 0, 'The 90-second setup deadline expired before the next original-channel read; no read was sent.');
          return remote(command, {maxDurationMs:remaining});
        };
        const probe = async profile => {
          const remaining = deadline - clock();
          if (remaining <= 0) return {reachable:false};
          const label = profile ? 'temporary OTA radio2' : 'original primary';
          progress('Checking CLI on ' + label + ' settings ' + formatRadio(profile ? expected : source.saved) +
            ': full target identity, then ' + (targetProfile ? 'get tempradio2 / get radio2.status' : 'get tempradio') + '.');
          const result = await link.probePeerRadio(key, password, profile, {
            radio: profile ? expected : source.saved, preamble: profile ? v.preamble : oldPreamble,
            maxDurationMs: remaining, readback: read => readTemporary(read, targetProfile)
          });
          need(!link.failure, link.failure?.message || 'USB communication stopped during the channel check.');
          need(result && typeof result.reachable === 'boolean', 'Cannot verify the temporary-channel probe result.');
          if (!result.reachable && result.error) {
            if (!result.error.loraReplyTimeout || ['USB Companion', 'USB Repeater'].includes(result.error.otaEndpoint))
              throw result.error;
            lastProbeError = result.error;
          }
          if (clock() > deadline) {
            const message = 'Temporary-channel link check exceeded 90 seconds.';
            const error = Object.assign(Error(message), result.error || {});
            error.message = message + (result.error?.message ? ' ' + result.error.message : '');
            throw error;
          }
          progress(result.reachable ? 'Target CLI answered on ' + label + ' settings; reported temporary state: ' + result.reply?.state + '.' :
            'No target CLI reply on ' + label + ' settings; no setting write is authorized by this timeout.');
          return result;
        };
        const requestSwitch = async () => {
          need(clock() < deadline && targetSwitchWrites < 3, 'Temporary-channel switch retry limit reached.');
          targetAttempted = true; targetSwitchWrites++; lastSwitch = clock();
          progress((targetSwitchWrites === 1 ? 'Requesting' : 'Requesting again after a fresh check of the old channel:') +
            ' target temporary settings on ' + formatRadio(expected) + '.');
          try {
            const reply = typeof link.requestRemoteRadio === 'function'
              ? await link.requestRemoteRadio(key, password, trial.target,
                {radio:source.saved, preamble:oldPreamble, maxDurationMs:Math.max(0, deadline - clock())})
              : await remote(trial.target, {replyTimeoutMs: Math.min(5000, deadline - clock())});
            need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(reply).trim()), 'Target temporary setup was not confirmed: ' + diagnostic(reply));
          } catch (error) {
            // A lost RF reply can mean that the switch already happened. Test
            // the requested channel before considering another deliberate set.
            if (link.failure || !error?.loraReplyTimeout) throw error;
            progress('The switch reply was not received. Checking the requested channel before any further switch request.');
          }
        };
        if (!adoptTarget) {
          // Identity was just proved above on the admitted source profile.
          // Reuse that working guard instead of closing it for a short probe.
          // A stale selector must be explicitly returned to primary and proved
          // there before it can authorize a new temporary-channel request.
          if ((link.otaRadioProfile ?? 0) !== 0) {
            await link.closeRadioSession();
            await link.selectOtaRadio(0);
            await link.verifyPeer(key, password);
            keyProof(await originalRead('get public.key'), key);
          }
          progress('Reading target temporary state on the already-proven primary channel before enabling source radio2.');
          const state = await readTemporary(originalRead, targetProfile);
          need(clock() < deadline, 'Original-channel verification exceeded the 90-second setup deadline; no target switch request was sent.');
          need(['off', 'pending', 'active'].includes(state.state), 'Target temporary state on its original channel is unknown.');
          if (!matches(state) && state.state !== 'pending') await requestSwitch();
        }
        // Matching target leases are already live and must not be contacted
        // through an old primary channel they may no longer use. Both fresh
        // requests (including lost acknowledgements) and adoption next prove
        // the requested channel before considering any further target write.
        need(clock() < deadline, 'Temporary-channel setup exceeded 90 seconds.');
        await link.closeRadioSession();
        const sourceBeforeActivation = await baseline('source', local);
        need(sameSaved(sourceBeforeActivation, source) && samePrimary(sourceBeforeActivation.temporaryPrimary, source.temporaryPrimary) &&
          secondarySignature(sourceBeforeActivation.temporarySecondary) === secondarySignature(source.temporarySecondary) &&
          (sourceBeforeActivation.secondaryFree || sourceBeforeActivation.adoptSecondary) && required(sourceBeforeActivation),
          'Source radio or prerequisite settings changed before activation; no source write was sent.');
        need(clock() < deadline, 'Temporary-channel setup exceeded 90 seconds before source activation.');
        progress('Preparing temporary radio2 on the USB Companion after the target request; saved primary settings stay unchanged.');
        if (!adoptSource) {
          sourceAttempted = true;
          need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(await link.applyTemporaryRadio(trial.source)).trim()),
            'Source temporary setup was not confirmed.');
        }
        const sourceLive = await verifyActive(local, sourceProfile, 'Source');
        oldPreamble = Number(/\bpreamble=(\d+),/i.exec(String(sourceLive.liveStatus))?.[1] || oldPreamble);
        need(clock() < deadline, 'Source activation exceeded the 90-second setup deadline.');
        progress('Checking the requested frequency through temporary radio2 before checking the original channel again.');
        while (clock() < deadline) {
          const requested = await probe(1);
          if (requested.reachable && matches(requested.reply)) { verified = true; break; }
          misses++;
          if (misses % 3 === 0 && clock() < deadline) {
            const original = await probe(0);
            if (original.reachable) {
              const state = original.reply;
              need(state && ['off', 'pending', 'active'].includes(state.state), 'Target temporary state on its original channel is unknown.');
              // A positive pending response is progress. Repeating the setter
              // would continually restart the target's deferred switch timer.
              if (!adoptTarget && !matches(state) && state.state !== 'pending' &&
                  clock() - lastSwitch >= 5000 && targetSwitchWrites < 3) await requestSwitch();
            }
          }
          if (clock() < deadline) await wait(Math.min(250, deadline - clock()));
        }
        if (!verified) {
          const message = 'The target did not confirm the requested frequency and preamble within 90 seconds.';
          const error = Object.assign(Error(message), lastProbeError || {});
          error.message = message + (lastProbeError?.message ? ' ' + lastProbeError.message : '');
          throw error;
        }
        link.otaTargetProfile = targetProfile;
        progress('The requested frequency is confirmed by the target.');
        // probePeerRadio left the exact target authenticated on source radio2.
        // Do not replace that positive proof with another long login exchange.
        await verifyActive(local, sourceProfile, 'Source');
      } else {
        // The ordinary commands are deliberately sent once. A lost reply never
        // authorizes a second command, another profile or guessed restoration.
        if (!adoptTarget) {
          checkGfskContinuation();
          targetAttempted = true;
          progress(targetProfile ? 'Opening the target temporary radio2 update window.' : 'Testing the target primary channel with a ' + trialMinutes + '-minute temporary window.');
          need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(await remote(trial.target)).trim()), 'Target temporary setup was not confirmed.');
          recordTrial();
        }
        const acknowledgedAt = now(); need(Number.isFinite(acknowledgedAt), 'Invalid temporary-channel clock.');
        await link.closeRadioSession();
        const sourceFresh = await baseline('source', local);
        need(sameSaved(sourceFresh, source) && samePrimary(sourceFresh.temporaryPrimary, source.temporaryPrimary) &&
          secondarySignature(sourceFresh.temporarySecondary) === secondarySignature(source.temporarySecondary) &&
          (!sourceProfile || sourceFresh.secondaryFree || sourceFresh.adoptSecondary) && required(sourceFresh), 'Source radio or prerequisite settings changed before setup; no source write was sent.');
        progress('Preparing the source on the selected temporary profile.');
        if (!adoptSource) {
          checkGfskContinuation();
          sourceAttempted = true;
          let reply;
          try { reply = await (companion ? link.applyTemporaryRadio(trial.source) : local(trial.source)); }
          finally { recordTrial(); }
          need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(reply).trim()), 'Source temporary setup was not confirmed.');
        }
        const start = now(); need(Number.isFinite(start) && start >= acknowledgedAt, 'Invalid temporary-channel clock.');
        let previous = start, active = false;
        for (let attempt = 0; attempt < 71; attempt++) {
          const before = now(); need(Number.isFinite(before) && before >= previous && before - start < 35000, 'Source temporary radio did not become active within 35 seconds.');
          previous = before;
          const state = await readTemporary(local, sourceProfile), after = now();
          need(Number.isFinite(after) && after >= previous && after - start <= 35000, 'Source temporary-radio read exceeded 35 seconds.'); previous = after;
          if (state.state === 'active') {
            need(same(state.tuple, expected) && state.preamble === v.preamble, 'Source temporary radio differs from the selected settings.');
            active = true; break;
          }
          need(state.state === 'pending' || state.state === 'off', 'Source temporary radio state is unknown.');
          await wait(Math.min(500, 35000 - (after - start)));
        }
        need(active, 'Source temporary radio did not become active within 35 seconds.');
        const beforeSettle = now(), left = Math.max(0, acknowledgedAt + 2500 - beforeSettle);
        need(Number.isFinite(beforeSettle) && beforeSettle >= previous && beforeSettle - start + left <= 35000, 'Temporary-channel settling exceeded 35 seconds.');
        if (left) await wait(left);
        const settled = now(); need(Number.isFinite(settled) && settled >= beforeSettle && settled >= acknowledgedAt + 2500 && settled - start <= 35000, 'Target settling was not confirmed.');
        await link.closeRadioSession();
        link.otaTargetProfile = targetProfile;
        await link.selectOtaRadio(sourceProfile);
        // Closing a Repeater peer relinquishes ownership; its verifyPeer()
        // performs a fresh login. resetRemoteSession() requires that old owner.
        // Older encrypted CLI authorization survives a radio-only change.
        // Its login acknowledgement may use the normal primary radio, so
        // retain that verified ACL and prove the full key on the new channel.
        if (companion && link.otaSupported === true) await link.resetRemoteSession(key, password);
        if (gfskTrial?.restoreAt) {
          progress('Probing GFSK at ' + gfskSpeed(v.bandwidth).bitRate / 1000 + ' kb/s: checking three authenticated round trips.');
          const probe = (command, first = false) => {
            checkGfskContinuation();
            return remote(command, {maxDurationMs: first ? 12000 : 6000, allowReacquire: first, singleAttempt: true});
          };
          keyProof(await probe('get public.key', true), key);
          const state = await readTemporary(probe, targetProfile);
          if (state.state === 'off' || state.state === 'pending')
            throw Object.assign(Error('The target GFSK trial did not become active.'), {gfskTrialFailed: true});
          need(state.state === 'active' && same(state.tuple, expected) && state.preamble === v.preamble,
            'Target did not confirm the GFSK trial settings.');
          need(/\bno download\b/i.test(bare(await probe('ota status'))),
            'The target OTA download state changed during the GFSK trial.');
        } else {
          await link.verifyPeer(key, password);
          keyProof(await remote('get public.key'), key);
          await verifyActive(remote, targetProfile, 'Target', !targetProfile && !adoptTarget ? acknowledgedAt + trialMinutes * 60000 : null);
        }
        await verifyActive(local, sourceProfile, 'Source');
      }
      if (targetProfile) need((await readTemporary(remote, 0)).state === 'off', 'Target primary temporary radio changed.');
      if (sourceProfile) need((await readTemporary(local, 0)).state === 'off', 'Source primary temporary radio changed.');
      await preserved(local, source, sourceProfile, 'Source'); await preserved(remote, target, targetProfile, 'Target');
      // Only a fresh authenticated round trip on the new channel permits a
      // longer primary lease. These are deliberate extensions, not retries.
      if (v.minutes > trialMinutes && ((!targetProfile && !adoptTarget) || (!sourceProfile && !adoptSource))) {
        checkGfskContinuation();
        // After extending either lease, a failed confirmation is no longer
        // covered by the one-minute trial rollback.
        if (gfskTrial) gfskTrial.restoreAt = null;
        progress('Link test passed. Extending the primary update window to ' + v.minutes + ' minutes.');
        if (!targetProfile && !adoptTarget)
          need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(await remote(write.target)).trim()), 'Target update-window extension was not confirmed.');
        await link.closeRadioSession();
        if (!sourceProfile && !adoptSource) {
          checkGfskContinuation();
          const reply = await (companion ? link.applyTemporaryRadio(write.source) : local(write.source));
          need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(reply).trim()), 'Source update-window extension was not confirmed.');
        }
        await wait(2500);
        if (companion && link.otaSupported === true) await link.resetRemoteSession(key, password);
        await link.verifyPeer(key, password); keyProof(await remote('get public.key'), key);
        await verifyActive(remote, targetProfile, 'Target'); await verifyActive(local, sourceProfile, 'Source');
      }
      let refreshedSourcePrimary = false;
      if (!unprobedLegacy && !sourceProfile && adoptSource && source.idleSourceVerified) {
        // A matching source window can be left over from installation with
        // only a few minutes remaining. It is our idle USB radio; refresh only
        // that exact tuple with an explicit preamble before handing it a file.
        const fresh = await baseline('source', local);
        need(fresh.idleSourceVerified && fresh.adoptPrimary && sameSaved(fresh, source) &&
          samePrimary(fresh.temporaryPrimary, source.temporaryPrimary) &&
          secondarySignature(fresh.temporarySecondary) === secondarySignature(source.temporarySecondary),
          'Source changed or became busy before its matching update window could be refreshed.');
        await link.closeRadioSession();
        checkGfskContinuation();
        sourceAttempted = true;
        progress('Refreshing the idle USB source update window to ' + v.minutes + ' minutes.');
        const reply = await (companion ? link.applyTemporaryRadio(write.source) : local(write.source));
        need(/^(?:>\s*)?OK(?:\s|$)/i.test(String(reply).trim()), 'Source update-window refresh was not confirmed.');
        await verifyActive(local, sourceProfile, 'Source');
        await link.verifyPeer(key, password); keyProof(await remote('get public.key'), key);
        await verifyActive(remote, targetProfile, 'Target');
        await preserved(local, source, sourceProfile, 'Source'); await preserved(remote, target, targetProfile, 'Target');
        refreshedSourcePrimary = true;
      }
      progress('Both temporary profiles verified. Saved radio channels are unchanged.');
      const prior=link.otaLeaseProof,previouslyOwned=!!(prior&&prior.source===link.sourceKey&&prior.target===key&&
        same(prior.tuple||[],expected)&&prior.preamble===v.preamble&&prior.sourceProfile===sourceProfile&&prior.targetProfile===targetProfile);
      link.otaLeaseProof={source:link.sourceKey,target:key,tuple:expected.slice(),preamble:v.preamble,
        sourceProfile,targetProfile,explicitProfiles:[!adoptSource||refreshedSourcePrimary||previouslyOwned&&prior.explicitProfiles?.[0]===true,
          targetAttempted||previouslyOwned&&prior.explicitProfiles?.[1]===true]};
      const paused = pausedTargetSecondary || (previouslyOwned ? prior.pausedTargetSecondary : null);
      if (paused) link.otaLeaseProof.pausedTargetSecondary = {...paused, tuple:paused.tuple.slice()};
      return {ready: true, source: expected.slice(), target: expected.slice(), savedSource: source.saved, savedTarget: target.saved,
        savedSourceSecondary: source.savedSecondary, savedTargetSecondary: target.savedSecondary,
        sourceProfile, targetProfile, preamble: v.preamble, minutes: v.minutes, changedSettings,
        adoptedSource: adoptSource, adoptedTarget: adoptTarget, refreshedSourcePrimary, pausedTargetSecondary: paused};
    } catch (error) {
      const partial = targetAttempted || sourceAttempted ? stagedAttempted
        ? ' A temporary radio2 window may remain on '+(targetAttempted&&sourceAttempted?'both devices':targetAttempted?'the target':'the source')+
          ' for up to 120 minutes. Saved radio settings remain unchanged and resume after expiry or reboot. Check both radios before retrying; no uncertain write was repeated.'
        : ' Temporary setup may be partially active; check both radios before any further write. ' +
          (targetSwitchWrites > 1 ? 'Further switch requests followed fresh checks on the original channel; no settings were automatically restored.' : 'No write was retried or automatically restored.') : '';
      const policies = changedSettings.some(change => !change.confirmed) ? ' Unverified setting changes are listed in the diagnostic log.' : '';
      const paused = targetAttempted && pausedTargetSecondary ? ' The target saved radio2 settings were not changed; its normal radio2 returns on reboot or temporary-window expiry.' : '';
      const message = (error?.message || 'Temporary channel setup failed.') + partial + policies + paused;
      const result = Object.assign(Error(message), error);
      result.message = message;
      if (error.sourceUpdateRequired) result.sourceUpdateRequired = error.sourceUpdateRequired;
      result.changedSettings = changedSettings;
      result.targetSetupAttempted = targetAttempted; result.sourceSetupAttempted = sourceAttempted; throw result;
    }
  }
  return {recommend, recommendProfile, readFhssStrict, recommendGfsk, regions:profiles?.profiles || [], gfskProfiles, gfskSpeeds, gfskProfile,
    commands, prepare, readTemporary, formatRadio, primary, same, requiredReply,
    settings, temporary, secondary, secondarySignature, crossing, schedule};
});
