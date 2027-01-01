/* Compare already verified in-place packages. No radio commands or install
 * authorization here. Recheck the live layout after every resident swap. */
(function (root, factory) {
  const node = typeof module === 'object' && module.exports;
  const api = factory(node ? require('./lora_ota_checks.js') : root.LoraOtaChecks,
                      node ? require('./lora_ota_plan.js') : root.LoraOtaPlan);
  if (node) module.exports = api;
  else root.LoraOtaTiers = api;
})(typeof globalThis !== 'undefined' ? globalThis : this, function (checks, planner) {
  'use strict';
  const PAGE = 4096, GAP = 24 * PAGE, STACK = 37 * PAGE, LIMIT = 696 * 1024;
  const S140_SHA = '2e31ca4bcb7d24368e9ccc1c26b6d0f40b7aea268961fe8836f93a70be576695';
  // OtaResident.h pins the padded payloads as well as their discovery IDs.
  const ZEPHYR = {
    GAT562_30S_Mesh_Kit: ['c6908727','f6f818944756b5f5e532dd954df2be353e654d2ecbe852f47fcf4418c786197f'],
    Heltec_tower_v2: ['76e75024','291a8262351e10ecd2abdbb5c1606f6f00069a8d5f1f15948e7155e377e9c053'],
    RAK_3401: ['210f7d49','5918cf060802bf979abd2159a02f72f134ca4bab01bb793cfae0081da0c067b4'],
    Heltec_t096: ['360d997c','eee08c323e08f7af3887efc657a9503b5131ca07cc3c11b056f7a7337bde04cd']
  };
  // GP37 recovery profiles use a different pinned receiver than UART probes.
  const RECOVERY = {
    RAK_3401: ['7a822467','642775d05f59b164cca602606515c9327c4ae57672104c773eeef321a77f6986'],
    Heltec_t096: ['291071ab','1797e8dec45c3585ee7a531fa601831f54aaa419fa396a56383e4d73a74cabb3'],
    GAT562_30S_Mesh_Kit: ['fca6329b','6dc8c8c6a335117a0882e7ee82b345b6e45fdd54ed9e5588fe40a1b8f0779761'],
    Heltec_tower_v2: ['40dddf25','c47d0a78a0275d52672adad152a0a9cc111533dd6940c2d532a009bd1b4e1a9f'],
  };
  const align = size => Math.ceil(size / PAGE) * PAGE;
  const same = (a,b,n) => a instanceof Uint8Array && b instanceof Uint8Array &&
    a.length === n && b.length === n && a.every((v,i) => v === b[i]);

  function profile({dest, ramReply, residentReply}) {
    if (!dest?.nrf || dest.external || dest.sd) throw Error('Expected an internal nRF52 receiver');
    const gp = checks.gpProfile(dest.targetId, dest.hwId, dest.roleBoard);
    const ram = ramReply == null ? null : checks.confirmHybridRam(ramReply);
    const preapp = Number(/\bpreapp=(\d+)\b/i.exec(ram)?.[1] || 0);
    const retained = /[ \t]lowram=20480$/i.test(ram);
    const result = {profile:gp?.name || null, stack:null, threeTiers:false, loan:false, preapp,
      normalRamReply:ram && ram.replace(/[ \t]+preapp=\d+(?:[ \t]+lowram=20480)?$/i, '')};
    if (!gp) {
      if (preapp) throw Error('This receiver has no matching pre-application storage profile');
      return result;
    }
    const text = String(residentReply || '').trim().replace(/^>\s*/, '');
    const pack=checks.localPack(dest,text);
    if(pack){
      if(preapp!==(pack.active?49152:0)||retained!==(pack.active&&pack.extended))
        throw Error('Local S140 storage disagrees with ota ram');
      return {...result,stack:pack.active?'packed':'s140',loan:pack.active,packMarker:pack.marker,
        lowRam:pack.extended?5*PAGE:0};
    }
    const old = /^resident=(s140|zephyr) preapp=(0|98304) next=([0-9a-fA-F]{8}) MCRFSD24$/.exec(text);
    const current = /^resident=(s140|zephyr|absent) loan=(on|off) preapp=(0|98304|151552) restore=0A058357 MCRFSD37( tiers=3( dfu=1( MCRFLR20)?)?)?$/.exec(text);
    if (gp.name === 'GP24' && !retained && old && +old[2] === preapp &&
        parseInt(old[3],16) === dest.targetId + (old[1] === 's140' ? 1 : 2) &&
        preapp === (old[1] === 's140' ? 0 : GAP))
      return {...result, stack:old[1]};
    if (gp.name === 'GP37' && current && +current[3] === preapp) {
      const stack = current[1], loan = current[2] === 'on', threeTiers = !!current[4];
      if (retained === (!!current[6] && !!preapp) && (stack !== 'zephyr' || (threeTiers && !loan)) &&
          preapp === (loan || stack === 'absent' ? STACK : stack === 'zephyr' ? GAP : 0))
        return {...result, stack, loan, threeTiers, recovery:!!current[5],lowRam:current[6] ? 5 * PAGE : 0};
    }
    throw Error('Check the matching ota resident and ota ram replies again');
  }

  function capacity(dest, layout, info, state) {
    const {app, fromSize, memorySize, layoutCeiling, layoutFlags} = layout;
    const minimum = Math.max(align(fromSize) + 2 * PAGE, align(info.imageSize));
    if (layout.storage !== 'internal' || !Number.isSafeInteger(app) || app <= 0 || app % PAGE ||
        !Number.isSafeInteger(layoutCeiling) || layoutCeiling > 0xED000 || layoutCeiling % PAGE ||
        !Number.isSafeInteger(fromSize) || fromSize <= 0 || !Number.isSafeInteger(info.imageSize) ||
        info.imageSize <= 0 || !Number.isSafeInteger(memorySize) || memorySize % PAGE || memorySize < minimum ||
        info.isFull || !checks.internalDelta(info) || info.targetId !== dest.targetId || info.hwId !== dest.hwId ||
        info.blockSize > dest.maxBlock)
      throw Error('Invalid internal application delta or workspace');
    const gp = checks.gpProfile(dest.targetId, dest.hwId, dest.roleBoard);
    if (state.profile && (app !== (gp?.app || 0x26000) || layoutCeiling !== 0xED000 || !checks.gpLayout(layoutFlags,gp) ||
        fromSize > (gp?.limit || LIMIT) || info.imageSize > (gp?.limit || LIMIT) ||
        (info.signed && info.signer?.length !== 32))) throw Error('Expected a GP24/GP37 application delta');
    const normal = checks.stagingCapacity(layoutFlags, layoutCeiling, state.normalRamReply,
      {minimum, workspace:memorySize, available:layoutCeiling - app - memorySize});
    // Both extra regions require the minimum rewrite workspace and the
    // two confirmed work pages in spill. Never add the work pages twice.
    const spill = Number(/\bspill=(\d+)$/i.exec(state.normalRamReply)?.[1] || 0);
    const extra = state.profile && normal > 0 && memorySize === minimum && spill >= 2 * PAGE;
    const inactive = normal + (state.lowRam || 0);
    if(state.packMarker){
      if(layout.packMarker!==state.packMarker)throw Error('Expected a matching local S140 application');
      return {normal,packed:extra?inactive+12*PAGE:0};
    }
    if(layout.packMarker)throw Error('The installed loader does not support this local S140 application');
    return {normal, gp24:extra ? inactive + GAP : 0, gp37:extra ? inactive + STACK : 0};
  }

  // The parser has already verified the signatures. Match the exact stack
  // direction, board and trusted app signer as well as the resident ABI.
  function residentMatches(kind, file, app, recovery = false) {
    const s140 = kind === 's140', size = s140 ? STACK : STACK - GAP;
    const [mid, hash] = s140 ? ['0a058357', S140_SHA] : (recovery ? RECOVERY : ZEPHYR)[app.hwId];
    return !!file && (file.flags & ~2) === 1 && file.isFull && file.codecId === 0 &&
      file.targetId === app.targetId + (s140 ? 2 : 1) && file.fwVersion === 1 &&
      file.hwId === checks.gp37ResidentId(app.targetId, app.hwId) &&
      file.imageSize === size && file.payloadSize === size && file.blockSize === 1024 &&
      (!file.signed || !app.signed || same(file.signer, app.signer, 32)) && same(file.baseHash, new Uint8Array(8), 8) &&
      checks.hex(file.merkleRoot || []) === mid && checks.hex(file.imageHash || []) === hash;
  }

  function transfer(kind, info, options) {
    const {payloadSize, blockSize, encodedBlockSizes} = info;
    if (info.blob?.length !== 210 + payloadSize + 4 * Math.ceil(payloadSize / blockSize))
      throw Error('Package size does not match its payload and Merkle leaves');
    const pipeline = options.dest.hwId === 'RAK_3401' ? 4 : 2;
    const estimate = planner.estimateEdge({payloadSize, blockSize, encodedBlockSizes},
      options.caps || {wireProfile:'v2', pipeline, deflate:false}, {relays:options.relays ?? 0});
    return {kind, info, estimate};
  }

  // plan({dest, plan:gpPlan, info, ramReply, residentReply, residentFiles:{s140,zephyr},
  //       gfsk:false, caps:{wireProfile:'v2',pipeline:2,deflate:false}, override:'auto'})
  // Optional steps is a separately verified normal chain [{plan,info}, ...].
  // All counts assume a clean transfer, excluding administration and retries.
  function plan(options) {
    const {dest, plan:layout, info, residentFiles = {}, gfsk, override = 'auto', steps} = options;
    if (!['auto','normal','gp24','gp37','packed'].includes(override)) throw Error('Unknown OTA tier');
    const state = profile(options);
    const capacities = capacity(dest, layout, info, state);
    const app = transfer('app', info, options);
    const tiers = [];
    function candidate(id, apps, fits) {
      const capacityBytes = capacities[id];
      const requiresSwap = id === 'gp24' && state.stack === 's140';
      const requiresLoan = id === 'gp37' && state.preapp !== STACK;
      const requiresLoanOff = !state.packMarker && state.loan && id !== 'gp37';
      const requiresPack = id==='packed' && !state.loan;
      const requiresUnpack = !!state.packMarker && state.loan && id==='normal';
      // Zephyr covers app failures during the delta. Count the signed
      // S140 return transfer so a configured bridge can resume afterwards.
      const requiresRestore = requiresSwap || (!state.packMarker && state.profile === 'GP37' &&
        (state.stack !== 's140' || (id === 'gp37' && info.blob.length > capacities.normal)));
      let reason = '';
      if (!capacityBytes) reason = 'No extra space for this workspace or live RAM layout';
      else if (id === 'gp37' && override === 'auto' && gfsk !== false && state.stack === 's140')
        reason = 'Automatic Bluetooth stack loan disabled with active or unconfirmed GFSK';
      else if (requiresSwap && !residentMatches('zephyr', residentFiles.zephyr, info, state.recovery)) reason = 'Matching Zephyr package required';
      // An explicit full loan still needs a recovery file, even if this
      // particular delta is small enough to leave S140 untouched.
      else if ((requiresRestore || id === 'gp37') && !residentMatches('s140', residentFiles.s140, info))
        reason = 'Matching S140 return package required';
      const available = !reason, transfers = [];
      if (available) {
        if (requiresSwap) transfers.push(transfer('zephyr', residentFiles.zephyr, options));
        transfers.push(...apps);
        if (requiresRestore) transfers.push(transfer('s140', residentFiles.s140, options));
      }
      const sum = key => available ? transfers.reduce((n,t) => n + t.estimate[key], 0) : null;
      return {id, capacityBytes, fits:!!fits, available, requiresLoan, requiresLoanOff, requiresSwap, requiresRestore,
        requiresPack,requiresUnpack,transfers,
        reason:reason || (fits ? '' : 'Delta exceeds available staging space'),
        logicalPackets:sum('logicalPackets'), rfTransmissions:sum('rfTransmissions'), radioDataBytes:sum('transmittedMeshBytes')};
    }
    const direct = id => candidate(id, [app], info.blob.length <= capacities[id]);
    let normal = direct('normal');
    if (steps?.length) {
      const chain = candidate('normal', steps.map(step => transfer('app', step.info, options)),
        steps.every(step => step.info.blob.length <= capacity(dest, step.plan, step.info, state).normal));
      if (chain.fits && (!normal.fits || chain.rfTransmissions < normal.rfTransmissions)) normal = chain;
    }
    tiers.push(normal);
    if (state.stack === 'zephyr' || (state.threeTiers && state.stack === 's140')) tiers.push(direct('gp24'));
    if(state.packMarker)tiers.push(direct('packed'));
    else if (state.profile === 'GP37' && state.stack !== 'zephyr') tiers.push(direct('gp37'));
    // Stable ties keep the less disruptive route. A blocked explicit choice
    // never falls back silently, even if another option is safe.
    const eligible = tiers.filter(t => t.available && t.fits && (override === 'auto' || t.id === override));
    const selected = eligible.sort((a,b) => a.rfTransmissions - b.rfTransmissions)[0] || null;
    const reason = selected ? '' : override === 'auto' ? 'No available OTA tier fits this delta' :
      tiers.find(t => t.id === override)?.reason || 'This loader does not support the selected OTA tier';
    return {tiers, selected, reason};
  }
  return {profile, plan};
});
