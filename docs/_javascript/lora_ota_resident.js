/* GP37 only. Never expose a simulated layout to the transfer or install path. */
(function(root,factory){
  const node=typeof module==='object' && module.exports;
  const api=factory(node?require('./lora_ota_checks.js'):root.LoraOtaChecks,
    node?require('./lora_ota_tiers.js'):root.LoraOtaTiers,
    node?require('./lora_ota_package.js'):root.MeshCoreMotaPackage,
    node?require('./lora_ota_session.js'):root.LoraOtaSession,
    node?require('./lora_ota_radio_setup.js'):root.LoraOtaRadioSetup);
  if(node)module.exports=api;else root.LoraOtaResident=api;
})(typeof globalThis!=='undefined'?globalThis:this,function(checks,tiers,mota,sessions,radio){
  'use strict';
  const pause=ms=>new Promise(resolve=>setTimeout(resolve,ms));
  const labels={normal:'Keep the current stack',packed:'Compress S140 locally',gp24:'Use Zephyr',gp37:'Borrow all S140 pages'};
  const clean=text=>String(text).trim().replace(/^>\s*/,'');
  const activeGfsk=job=>Array.isArray(job.tempRadio)
    ? !!radio.gfskProfile(job.tempRadio) || job.tempRadio[2]===0 : null;
  function describe(result){
    return result.tiers.map(t=>{
      const size=t.capacityBytes?' ('+t.capacityBytes/1024+' KiB)':'';
      const parts=t.transfers.map(step=>({app:'app',zephyr:'Zephyr',s140:'S140 restore'})[step.kind]+
        ' '+step.estimate.rfTransmissions.toLocaleString());
      const estimate=t.available && t.fits ? t.rfTransmissions.toLocaleString()+' estimated packets'+
        (parts.length>1?' ('+parts.join(' + ')+')':t.id==='packed'?' (local restore)':'') : t.reason;
      return (t===result.selected?'Selected - ':'')+labels[t.id]+size+' - '+estimate;
    }).join('\n');
  }
  async function files(inputs,dest,signer){
    const out={};
    for(const file of inputs){
      if(file.size>152354)throw Error('Select the signed Bluetooth .mota packages for this board.');
      const info=await mota.parseResidentMota(await file.arrayBuffer(),dest,signer);
      if(out[info.residentKind])throw Error('Select only one file for each Bluetooth stack.');
      info.digest=await sessions.installHash(info.blob);
      out[info.residentKind]=info;
    }
    return out;
  }
  async function checkPins(job,residentFiles){
    const pins=/^s140=([a-f0-9]{64}) zephyr=([a-f0-9]{64})$/i.exec(clean(await job.remote('ota resident pins')));
    if(!pins)throw Error('Cannot verify the paired loader Bluetooth hashes.');
    for(const [kind,info] of Object.entries(residentFiles)){
      if(info.digest!==pins[kind==='s140'?1:2].toLowerCase())
        throw Error('The signed '+kind+' file does not match the hash in this loader.');
    }
  }
  async function prepare(job,live,{inputs,override,render}){
    const state=tiers.profile(live);
    const residentFiles=state.profile==='GP37'&&!state.packMarker?await files(inputs,live.dest,job.info.signer):{};
    if(state.threeTiers && Object.keys(residentFiles).length)await checkPins(job,residentFiles);
    const result=tiers.plan({...live,plan:job.inplacePlan,info:job.info,residentFiles,override,
      gfsk:activeGfsk(job),relays:job.link.relays?.length||0});
    render(describe(result));
    const choice=result.selected;
    if(!choice)throw Error(result.reason+'. Check the capacity and signed Bluetooth files under Update path options.');
    if((choice.requiresSwap||choice.requiresLoan||choice.requiresRestore||choice.requiresPack||choice.requiresUnpack) &&
        (job.link.relays?.length||job.link.usesUsbFolderFallback))
      throw Error('Changing Bluetooth storage needs a direct connection with a current Companion.');
    if((choice.requiresLoan||choice.requiresSwap)&&!state.threeTiers)
      throw Error('Automatic stack changes require a paired three-level loader with readable return hashes.');
    const projected={};
    const suffix=state.lowRam?' lowram=20480':'';
    if(choice.requiresPack||choice.requiresUnpack){
      const on=choice.requiresPack;
      projected.ramReply=state.normalRamReply+(on?' preapp=49152'+suffix:'');
      projected.residentReply=(on?'resident=packed loan=on preapp=49152':'resident=s140 loan=off preapp=0')+
        (state.lowRam?' lowram='+(on?state.lowRam:0):'')+' restore=local MCRFSD37 '+state.packMarker;
    }else if(choice.requiresSwap){
      projected.ramReply=state.normalRamReply+' preapp=98304'+suffix;
      projected.residentReply='resident=zephyr loan=off preapp=98304 restore=0A058357 MCRFSD37 tiers=3'+(state.recovery?' dfu=1':'')+(state.lowRam?' MCRFLR20':'');
    }else if(choice.requiresLoan){
      projected.ramReply=state.normalRamReply+' preapp=151552'+suffix;
      if(state.lowRam)projected.residentReply='resident=s140 loan=on preapp=151552 restore=0A058357 MCRFSD37 tiers=3 dfu=1 MCRFLR20';
    }
    else if(choice.requiresLoanOff)projected.ramReply=state.normalRamReply;
    const changes=choice.requiresRestore||choice.requiresSwap||choice.requiresLoan||choice.requiresLoanOff||
      choice.requiresPack||choice.requiresUnpack||choice.id==='packed';
    return {choice,state,live,override,residentFiles,projected,changes,summary:labels[choice.id]+
      ' ('+choice.capacityBytes/1024+' KiB), about '+choice.rfTransmissions.toLocaleString()+' packets including stack transfers.'+
      (choice.requiresRestore?' Keep this page open through S140 recovery.':
       choice.id==='packed'?' Bluetooth pauses until the loader restores S140 locally.':'')};
  }
  async function current(job,dest){
    const residentReply=await job.remote('ota resident');
    const ramReply=await job.remote('ota ram');
    return {residentReply,ramReply,dest};
  }
  async function confirmStack(job,stack,hash,channel,wait,loan){
    if(channel.change)await job.reconnectChannel(channel);
    const limit=Date.now()+300000;
    do {
      await wait(3000);job.requireActive();
      let live;
      try {
        if(job.link.resetRemoteSession)await job.link.resetRemoteSession(job.key,job.password);
        else await job.link.verifyPeer(job.key,job.password);
        const {status,self}=await checks.readReceiver(cmd=>job.remote(cmd));
        const dest=checks.destination(status,self,await job.remote('ver'));
        live=await current(job,dest);
      }catch(error){job.requireActive();if(job.link.failure)throw error;continue;}
      if(live.dest.baseHash!==hash||live.dest.targetId!==job.info.targetId||live.dest.hwId!==job.info.hwId)
        throw Error('The running application changed during Bluetooth stack installation.');
      const state=tiers.profile(live);
      if(state.stack===stack && (loan===undefined || (state.recovery && state.loan===loan)))return;
    }while(Date.now()<limit);
    throw Error('Could not verify '+stack+' after restart. Check ota resident before retrying.');
  }
  const uncertain=e=>e?.loraReplyTimeout||/time[ d]*out|result is unknown/i.test(e?.message||'');
  async function transferStack(job,info,hash,report,wait=pause){
    const stack=info.residentKind,mid=checks.hex(info.merkleRoot);
    const automatic=stack==='s140';
    const channel=await job.planRebootChannel();
    const read=async()=>{
      const d=await job.readDownload();
      if(d.state!=='idle'&&d.id!==mid)throw Error('A different update is staged. It was left untouched.');
      if(d.state==='failed')throw Error('Bluetooth transfer failed. Inspect ota status before retrying.');
      return d;
    };
    let d=await read(),rebooting=false;
    report(automatic?'Restoring the original S140 over the update channel...':'Sending the signed Zephyr stack...');
    if(d.state!=='ready'){
      let serving=false;
      try {
        await job.link.serve(info,info.blob,null,{resume:d.state==='active'});serving=true;
        const limit=Date.now()+30*60000;
        if(d.state==='idle'){
          // S140 recovery normally starts on the first TempRadio tick. Give
          // that request priority and never replace someone else's session.
          if(automatic)await wait(3500);
          d=await read();
          if(d.state==='idle'){
            const reply=await job.remote('ota resident pull '+mid);
            if(!/^OK\b/i.test(reply))throw Error('The repeater declined the Bluetooth package.');
          }
        }
        let seen=d.state==='active';
        while(Date.now()<limit && d.state!=='ready'){
          await wait(4000);job.requireActive();
          try{d=await read();}
          catch(error){
            if(!automatic||!seen||!uncertain(error)||job.link.failure)throw error;
            rebooting=true;break;
          }
          if(d.state==='idle'&&automatic&&seen){rebooting=true;break;}
          if(d.state==='active')seen=true;
          const progress=/\bdownload:[^|]*?(\d+\/\d+)/i.exec(d.status||'');
          if(progress)report('Receiving '+stack+' on the repeater, '+progress[1]+' blocks');
        }
        if(!rebooting&&d.state!=='ready')throw Error('Bluetooth transfer did not finish in the update window.');
      } finally {if(serving)await job.link.stopServing();}
    }
    if(!rebooting){
      job.requireActive();
      try{
        // Allow receiver-side automatic verification to finish before a
        // manual approval. Never repeat an install with an uncertain reply.
        if(automatic)await wait(5000);
        const ready=await read();
        if(ready.state==='ready'){
          const reply=await job.remote('ota resident install '+info.digest);
          if(!/^OK\b/i.test(reply))throw Error('The repeater declined Bluetooth installation.');
        }else if(!automatic)throw Error('Bluetooth package is no longer ready.');
      }catch(error){if(!uncertain(error))throw error;}
    }
    report('Checking '+stack+' after reboot...');
    await confirmStack(job,stack,hash,channel,wait);
  }
  async function changeLoan(job,live,state,enable,setup,report,wait=pause){
    const reboot=!!state.packMarker || state.recovery && state.stack==='s140';
    const channel=reboot && await job.planRebootChannel();
    let reply;
    try{reply=await job.remote('ota resident '+(state.packMarker?'pack ':'loan ')+(enable?'on':'off'));}
    catch(error){if(!reboot||!uncertain(error))throw error;}
    if(reply!==undefined && !/^OK\b/i.test(reply))throw Error('The repeater declined the Bluetooth storage mode.');
    if(reboot){
      report('Verifying Bluetooth storage mode after reboot...');
      await confirmStack(job,state.packMarker&&enable?'packed':'s140',live.dest.baseHash,channel,wait,
        state.packMarker?undefined:enable);
      await setup();
    }
  }
  async function before(job,context,setup,report){
    const {live,state,choice,override,residentFiles}=context;
    job.requireActive();
    // Recheck target, board, exact app pin, signer, idle state and link
    // immediately before a layout change, in case the user prepared earlier.
    await job.inspect({previewStorage:async()=>context.projected});
    const now=await current(job,live.dest);
    const verified=tiers.plan({...now,plan:job.inplacePlan,info:job.info,residentFiles,override,gfsk:activeGfsk(job)});
    if(verified.selected?.id!==choice.id || clean(now.residentReply)!==clean(live.residentReply) ||
        clean(now.ramReply)!==clean(live.ramReply))
      throw Error('Radio or storage conditions changed. Prepare the update again.');
    if(state.threeTiers && Object.keys(residentFiles).length)await checkPins(job,residentFiles);
    if(!context.changes)return;
    if((await job.readDownload()).state!=='idle')throw Error('Changing the Bluetooth layout needs an idle repeater.');
    if(choice.requiresLoanOff||choice.requiresLoan||choice.requiresPack||choice.requiresUnpack){
      await changeLoan(job,live,state,choice.requiresLoan||choice.requiresPack,setup,report);
    }
    if(choice.requiresSwap){
      await transferStack(job,residentFiles.zephyr,live.dest.baseHash,report);
      await setup();
    }
    const actual=tiers.profile(await current(job,live.dest));
    if(actual.lowRam!==state.lowRam||actual.packMarker!==state.packMarker||
       choice.id==='packed'&&actual.stack!=='packed'||choice.requiresUnpack&&actual.stack!=='s140'||
       choice.requiresLoan&&(!actual.loan||actual.preapp!==151552)||
       choice.requiresSwap&&actual.stack!=='zephyr'||choice.requiresLoanOff&&actual.loan)
      throw Error('The receiver did not confirm the selected staging layout.');
  }
  async function after(job,context,result,setup,report){
    if(context?.choice.id==='packed'){
      const now=tiers.profile(await current(job,result));
      if(now.packMarker!==context.state.packMarker||now.stack!=='s140'||now.loan)
        throw Error('The repeater has not confirmed local S140 restoration. Check ota resident.');
      report('Local S140 restoration verified.');
      return;
    }
    if(!context?.choice.requiresRestore)return;
    const now=tiers.profile(await current(job,result));
    if(now.stack==='s140')return;
    if(now.threeTiers)await checkPins(job,context.residentFiles);
    await setup();
    await job.inspectRadios();
    await transferStack(job,context.residentFiles.s140,result.baseHash,report);
  }
  return {prepare,before,after,describe,files,checkPins,transferStack,changeLoan};
});
