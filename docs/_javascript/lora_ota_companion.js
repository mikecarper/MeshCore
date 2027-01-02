/* Exclusive USB Binary Companion transport. Zero-hop only. */
(function(root,factory){
  const node=typeof module==='object'&&module.exports;
  const api=factory(node?require('./lora_ota_port.js'):root.LoraOtaPort);if(node)module.exports=api;else root.LoraOtaCompanion=api;
})(typeof globalThis!=='undefined'?globalThis:this,function(portHelper){
  'use strict';
  const enc=new TextEncoder(),dec=new TextDecoder(),sleep=ms=>new Promise(r=>setTimeout(r,ms));
  const radioSetup=()=>typeof module==='object'&&module.exports?require('./lora_ota_radio_setup.js'):globalThis.LoraOtaRadioSetup;
  const serialFolder=()=>typeof module==='object'&&module.exports?require('./lora_ota_serial.js'):globalThis.LoraOtaSerial;
  const hex=b=>Array.from(b,x=>x.toString(16).padStart(2,'0')).join('');
  function unhex(s){if(!/^[a-f0-9]{64}$/i.test(s))throw Error('Enter the complete target public key');return Uint8Array.from(s.match(/../g),x=>parseInt(x,16));}
  function deviceText(frame,offset,length){
    if(frame.length<offset+length)return null;
    const bytes=frame.subarray(offset,offset+length),end=bytes.indexOf(0);
    const value=dec.decode(end<0?bytes:bytes.subarray(0,end)).replace(/[\x00-\x1f\x7f]/g,'').trim();
    return value||null;
  }
  function join(...chunks){const out=new Uint8Array(chunks.reduce((n,c)=>n+c.length,0));let at=0;for(const c of chunks){out.set(c,at);at+=c.length;}return out;}
  // Keep one pending copy of an exact DATA request while a burst is in flight.
  // A changed missing-fragment mask or a later retry is a distinct request.
  function isOtaDataRequest(packet){
    if(!(packet instanceof Uint8Array)||packet.length<11||![0x31,0x32].includes(packet[0])||packet[1]!==0||packet[2]!==6)return false;
    const body=packet.length-2;
    return (body-5)%4===0&&(body-5)/4<=4;
  }
  function samePacket(a,b){return !!a&&a.length===b.length&&a.every((value,index)=>value===b[index]);}
  function u32(n){const b=new Uint8Array(4);new DataView(b.buffer).setUint32(0,n,true);return b;}
  function packet(payload){if(!payload.length||payload.length>300)throw Error('Invalid Companion frame size');return join(Uint8Array.of(60,payload.length&255,payload.length>>8),payload);}
  const INBOX_KEY='meshcore-lora-ota-preserved-inbox-v1';
  // A reconnect may follow a lost folder acknowledgement on ESP32 HWCDC,
  // where closing the host port does not always reset the firmware owner.
  // Only this page's own exact SerialPort object may be recovered this way.
  const OWNED_USB_FOLDERS=new WeakMap();
  // This page may reconnect the exact same SerialPort after a poisoned USB
  // stream without the firmware observing a host-close edge. Never infer a
  // guard owner from a busy status alone, and never persist this authority.
  const OWNED_DIRECT_GUARDS=new WeakMap();
  const RADIO_PROBE_READS=new Set(['get public.key','get tempradio','get tempradio2','get radio2.status']);
  function loraTimeout(message){const error=Error(message);error.loraReplyTimeout=true;return error;}
  // Diagnostic metadata never changes the message: retry decisions elsewhere
  // intentionally match the original transport error. Keep the same object.
  function errorContext(error,fields){
    if(error && (typeof error==='object'||typeof error==='function'))for(const [name,value] of Object.entries(fields)){
      if(value!==undefined&&error[name]===undefined)try{error[name]=value;}catch(_){}
    }
    return error;
  }
  const ERROR_CONTEXT_FIELDS=['otaStep','otaCommand','otaEndpoint','otaTimeoutMs','otaAttempt','otaMaxAttempts','otaRequestCommand','otaRequestStep','otaPath','otaRadio','otaRequestRadio'];
  function inheritedContext(error){return Object.fromEntries(ERROR_CONTEXT_FIELDS.map(name=>[name,error?.[name]]));}
  function targetPath(link,guarded=false){
    if(guarded)return 'direct (0 hops; enforced by guarded session)';
    const hops=link.contactList.find(contact=>contact.publicKey===link.knownRepeater)?.hops;
    return Number.isInteger(hops)&&hops>=0&&hops<=63?(hops===0?'stored route: direct (0 hops; not verified)':'stored route: '+hops+' hops (not verified)'):'path unknown';
  }
  function requestRadio(link){
    const source=link.supportsOtaRadio2&&[0,1].includes(link.otaRadioProfile)?(link.otaRadioProfile===1?'Radio 2':'primary radio')+' (selected OTA profile)':'LoRa profile not confirmed';
    return 'Source: '+source+'; target: profile not confirmed';
  }
  function safeCommand(text){
    if(typeof text!=='string')return 'CLI command <arguments hidden>';
    if(isReadOnly(text)||['get ota.direct','get ota.direct.capabilities','get ota.direct.radio','ota folder'].includes(text))return text;
    if(/^get ota\.direct\.reply(?: \d+)?$/.test(text))return 'get ota.direct.reply <arguments hidden>';
    if(/^ota (?:pull|installhash|config|key)\b/.test(text))return text.split(' ').slice(0,2).join(' ')+' <arguments hidden>';
    const setting=/^set (tempradio2|radio2(?:\.cross)?|radio\.rxps)(?: |$)/.exec(text);
    if(setting)return 'set '+setting[1]+' <arguments hidden>';
    if(/^(?:set|login|tempradio)\b/.test(text))return text.split(' ')[0]+' <arguments hidden>';
    return 'CLI command <arguments hidden>';
  }
  function remoteError(error,text,fields={}){
    const command=safeCommand(text),step=text==='get public.key'?'Verifying target identity':'Waiting for remote command reply';
    if(error?.otaStep!==undefined&&(error.otaCommand!==command||error.otaEndpoint!=='remote target'||error.otaStep!==step))
      errorContext(error,{otaRequestCommand:command,otaRequestStep:step,otaRequestRadio:fields.otaRadio});
    return errorContext(error,{otaStep:step,otaCommand:command,otaEndpoint:'remote target',...fields});
  }
  function usbContext(payload,timeoutMs,radio){
    const command=payload[0]===66?dec.decode(payload.subarray(1)):'';
    const guardStep=payload[0]===52?({1:'Preparing guarded admin session',2:'Sending direct return path',3:'Closing guarded admin session',4:'Arming source reply mailbox'})[payload[1]]:null;
    const localRead=payload[0]===66?(isReadOnly(command)||['get ota.direct','get ota.direct.capabilities','get ota.direct.radio','ota folder'].includes(command)||/^get ota\.direct\.reply(?: \d+)?$/.test(command)):[1,4,5,10,22].includes(payload[0]);
    return {otaStep:guardStep||(command.startsWith('get ota.direct.reply ')?'Reading source reply mailbox':'Waiting for USB command reply'),
      otaCommand:command?safeCommand(command):usbOperation(payload),otaEndpoint:'USB Companion',otaTimeoutMs:timeoutMs,
      otaRadio:[2,26,65].includes(payload[0])||payload[0]===52&&payload[1]===2?radio:localRead||guardStep?'USB/local command (no LoRa transmission)':'USB/local command (LoRa transmission not confirmed)'};
  }
  function radioProbeTimeout(radio,preamble){
    if(!Array.isArray(radio)||radio.length!==4)throw Error('Choose the radio settings for the link probe');
    const [frequency,bandwidth,sf,cr]=radio;
    radioSetup().commands({frequency,bandwidth,sf,cr,preamble,minutes:1});
    const symbol=2**sf/(bandwidth*1000),de=symbol>=.016?1:0;
    const airtime=(preamble+4.25+8+Math.max(0,Math.ceil((8*186-4*sf+44)/(4*(sf-2*de))))*cr)*symbol;
    return Math.max(5000,Math.ceil((2*airtime+.5)*1000));
  }
  const READ_ONLY=new Set(['get public.key','ota status','ota self','ota ram','ota defrag','ota resident','ota resident pins','ota resident apps','ver','board','get bootloader.ver','get usb.raw.max',
    'ota bootloader status','ota config','ota key list','get tempradio','get ota.gfsk','get ota.gfsk 433','get ota.gfsk 864','get ota.gfsk 915',
    'get radio','get radio.rxps','get system.watchdog','ota installhash','ota qspi','ota stats','ota ls',
    'get radio2','get tempradio2','get radio2.cross','get radio2.status','get radioat','get tempradioat','get radioat2','get tempradioat2',
    'get repeat','get radio.flood','get radio2.flood','get radio2.only','get fhss.strict']);
  function isReadOnly(text) {
    // The OTA catalog is bounded by the protocol's 255 entries (two per page).
    return READ_ONLY.has(text) || /^ota ls (?:[1-9]|[1-9][0-9]|1[01][0-9]|12[0-8])$/.test(text);
  }
  function usbOperation(payload){
    // Never include arbitrary command text, passwords, keys or packet bytes in
    // diagnostics. Only these fixed operation names and exact read-only verbs
    // are safe to copy from an error report.
    if(payload[0]===66){
      const command=dec.decode(payload.subarray(1));
      return isReadOnly(command)?'reading local '+command:'running a local CLI command';
    }
    return ({1:'reading the Companion identity',2:'sending an admin command',
      5:'reading the Companion clock',10:'reading a queued message',22:'reading device information',
      26:'sending an admin login',52:'setting up the OTA session',65:'sending a raw OTA packet'})[payload[0]]||'waiting for a USB command reply';
  }
  // Legacy OTA commands are deliberately narrow; changing operations are
  // sent at most once and the target must still verify the staged image.
  function legacyOtaCommand(text){
    if(isReadOnly(text)||/^ota pull [a-f0-9]{8} flash$/i.test(text)||
      /^ota installhash [a-f0-9]{64}$/i.test(text)||text==='ota install'||text==='ota cancel'||text==='set radio.rxps off'||
      /^ota config (?:(?:autofetch|autoinstall) off|hops 0)$/.test(text))return true;
    const temp=/^(?:tempradio |set tempradio2 )(\d+(?:\.\d+)?),(\d+(?:\.\d+)?),(\d+),(\d+),(?:rxtx,)?(\d+),(\d+)$/.exec(text);
    if(!temp)return false;
    try{
      const [frequency,bandwidth,sf,cr,minutes,preamble]=temp.slice(1).map(Number), profile=text.startsWith('set ')?1:0;
      const expected=radioSetup().commands({frequency,bandwidth,sf,cr,minutes,preamble},{targetProfile:profile}).target;
      return text===expected;
    }catch(_){return false;}
  }
  function sourceTemp(text){
    const s=String(text).trim().replace(/^>\s*/, '').replace(/^TempRadio active:\s*/i,'');
    const m=s.match(/^(\d+(?:\.\d+)?),(\d+(?:\.\d+)?),(\d+),(\d+)(?:,(\d+))?/);
    const p=/\bpreamble=(\d+)\b/i.exec(s);
    const preamble=Number(p?p[1]:m?.[5]);
    if(!m||!Number.isInteger(preamble)||preamble<1||preamble>65535)throw Error('Cannot confirm an active primary temporary radio and preamble');
    return {radio:m.slice(1,5).map(Number),preamble};
  }
  function inboxRecords(){
    const raw=localStorage.getItem(INBOX_KEY);if(raw===null)return [];
    const records=JSON.parse(raw);if(!Array.isArray(records)||records.length>256||records.some(r=>!r||typeof r!=='object'||!/^([a-f0-9]{64})$/i.test(r.sourceKey||'')||typeof r.at!=='string'||(r.pending?!/^[a-f0-9]{32}$/i.test(r.id||''):!/^([a-f0-9]{2}){1,300}$/i.test(r.frameHex||''))))throw Error('Saved inbox is invalid or full; export it before continuing');
    return records;
  }
  function decodedInbox(record){
    if(record.pending)return {at:record.at,sourceKey:record.sourceKey,kind:'interrupted',text:'A queued message may have been removed before it could be saved.'};
    if(!/^(?:[a-f0-9]{2}){1,300}$/i.test(record.frameHex||''))return {...record,kind:'unknown',text:'Unrecognized saved frame'};
    const f=Uint8Array.from(record.frameHex.match(/../g),x=>parseInt(x,16));
    const offset=(f[0]===16||f[0]===17)?4:1;
    if((f[0]===7||f[0]===16)&&f.length>=offset+12){
      return {...record,kind:'contact',sender:hex(f.slice(offset,offset+6)),timestamp:new DataView(f.buffer,f.byteOffset+offset+8,4).getUint32(0,true),text:dec.decode(f.slice(offset+12))};
    }
    if((f[0]===8||f[0]===17)&&f.length>=offset+7){
      return {...record,kind:'channel',channel:f[offset],timestamp:new DataView(f.buffer,f.byteOffset+offset+3,4).getUint32(0,true),text:dec.decode(f.slice(offset+7))};
    }
    return {...record,kind:'binary',text:'Binary or unrecognized message; raw frame retained.'};
  }
  function preservedMessages(){return inboxRecords().map(decodedInbox);}
  function preservedSnapshot(){const token=localStorage.getItem(INBOX_KEY)??'[]';return {token,messages:inboxRecords().map(decodedInbox)};}
  function reservePreservedInbox(sourceKey){
    const rows=inboxRecords();if(rows.length>=256)throw Error('Saved inbox is full; export messages before continuing');
    const id=hex(crypto.getRandomValues(new Uint8Array(16)));
    rows.push({at:new Date().toISOString(),sourceKey,pending:true,id,reserve:'x'.repeat(2048)});
    try{localStorage.setItem(INBOX_KEY,JSON.stringify(rows));}catch(_){throw Error('Cannot reserve browser storage for queued messages');}
    return id;
  }
  function finishPreservedInbox(sourceKey,id,frame,preserve){
    const rows=inboxRecords(),index=rows.findIndex(r=>r.pending&&r.id===id&&r.sourceKey===sourceKey);
    if(index<0)throw Error('Saved inbox reservation changed; stopping to protect messages');
    if(preserve)rows[index]={at:rows[index].at,sourceKey,frameHex:hex(frame)};else rows.splice(index,1);
    try{localStorage.setItem(INBOX_KEY,JSON.stringify(rows));}catch(_){throw Error('Could not save a removed inbox message; stop and export saved messages');}
    return preserve?{message:decodedInbox(rows[index]),count:rows.filter(r=>r.sourceKey===sourceKey&&!r.pending).length}:null;
  }
  async function readPreservingInbox(sourceKey,read,take){
    if(!/^[a-f0-9]{64}$/i.test(sourceKey))throw Error('Connect a Companion before reading its inbox');
    if(!globalThis.navigator?.locks?.request)throw Error('This browser cannot safely coordinate saved inbox messages');
    return navigator.locks.request(INBOX_KEY,{mode:'exclusive'},async()=>{
      const id=reservePreservedInbox(sourceKey);
      const frame=await read();
      const empty=frame[0]===10;
      // Save ordinary chat before releasing the lock, including messages that
      // look like an app payload but failed validation.
      let event=null;
      if(!empty)try{event=take(frame);}catch(_){/* Keep the original frame. */}
      const saved=finishPreservedInbox(sourceKey,id,frame,!empty&&!event);
      return {empty,event,saved};
    });
  }
  async function clearPreservedMessages(expectedToken,allowInterrupted=false){
    if(!globalThis.navigator?.locks?.request)throw Error('This browser cannot safely coordinate saved inbox messages');
    return navigator.locks.request(INBOX_KEY,{mode:'exclusive',ifAvailable:true},lock=>{
      if(!lock)throw Error('Saved inbox is in use by another tab; try again after it finishes');
      const rows=inboxRecords();if(typeof expectedToken!=='string'||(localStorage.getItem(INBOX_KEY)??'[]')!==expectedToken)throw Error('Saved messages changed since export; export them again before clearing');
      if(rows.some(r=>r.pending)&&!allowInterrupted)throw Error('Confirm the interrupted message warning before clearing');
      localStorage.removeItem(INBOX_KEY);return rows.length;
    });
  }
  class Decoder{
    constructor(){this.data=[];}
    feed(input){const frames=[];for(const b of input){
      if(!this.data.length&&b!==62)continue;
      this.data.push(b);
      if(this.data.length===3){const n=this.data[1]+256*this.data[2];if(!n||n>300){this.data=[];continue;}}
      if(this.data.length>=3&&this.data.length===3+this.data[1]+256*this.data[2]){frames.push(Uint8Array.from(this.data.slice(3)));this.data=[];}
    }return frames;}
  }
  class CompanionTransport{
    constructor(port,options={}){
      this.port=port;this.options=options;this.portOpened=false;this.knownRepeater=String(options.knownRepeater||'').toLowerCase();if(this.knownRepeater)unhex(this.knownRepeater);
      this.aclOnly=false;this.supportsRoutedPath=false;this.sourceKey=null;this.reader=null;this.writer=null;this.running=false;
      this.failure=null;this.decoder=new Decoder();this.pending=null;this.loginWaiter=null;this.queue=Promise.resolve();this.admin=Promise.resolve();
      this.authenticated=false;this.authenticatedPassword=null;this.guard=false;this.investigationEnabled=false;this.investigationCancelled=false;this.investigationAuthenticated=false;this.investigationVerified=false;this.investigationProofPending=false;this.investigationPassword=null;this.investigationPermission='unknown';this.used=new Set();this.timestamp=0;this.serving=false;this.seeder=null;this.radioQueue=[];this.radioRunning=false;this.nextTx=0;this.txQueue=Promise.resolve();this.contactList=[];this.peerType=2;
      this.radioProbeAdmission=null;
      this.otaSupported=false;this.wifiGuardSupported=false;this.bleGuardSupported=false;this.localCliSupported=false;this.otaMode='legacy';this.rawPacketSupport='unverified';
      this.usbRawFrameMax=176;this.radioProbeNextRequestAt=0;
      this.usbFolderSupported=false;this.usbFolderProbePending=false;this.usbFolderSource=null;this.usbFolderAttached=false;
      this.folderAdmission=null;
      this.pendingPullTag=null;this.pendingPullReply=null;this.pendingPullMid=null;this.pullTargetAcknowledged=false;
      this.folderQueue=Promise.resolve();this.stopServingOperation=null;
      this.otaRadioProfile=0;this.otaTargetProfile=0;this.supportsOtaRadio2=false;
      this.sourceUpdateRequired=null;
      this.failureIdentityCache=null;
      this.firmwareVersion=null;this.firmwareBuildDate=null;this.firmwareBoardName=null;this.firmwareProtocol=null;this.firmwareVersionTruncated=false;
      this.otaUnavailableReason='This Companion needs firmware with guarded zero-hop CLI and radio support';
      // Normal sources use raw packets. Older Full sources can instead read
      // bounded host-file slices and assemble OTA packets in their firmware.
      this.browserRawSource=true;
    }
    async open(){
      try{
        const adopted=portHelper.adoptDetectedSource(this,'companion');
        if(!adopted)await portHelper.openSerialPort(this.port,{signal:this.options.openSignal,onAttempt:this.options.onOpenAttempt,onSuccess:this.options.onOpenSuccess,onAcquired:()=>{this.portOpened=true;},onReleased:()=>{this.portOpened=false;},delayMs:this.options.openRetryDelayMs});
        this.portOpened=true;
        if(this.options.openSignal?.aborted)throw new DOMException('Connection canceled','AbortError');
        if(!adopted){this.reader=this.port.readable.getReader();this.writer=this.port.writable.getWriter();}this.running=true;
        this.readTask=this.readLoop();await sleep(this.options.openSettle??750);
        const recovered=await this.recoverUsbFolder();
        const info=await this.command(Uint8Array.of(1,3,32,32,32,32,32,32,109,99,99,108,105),5);
        if(info.length<58)throw Error('Invalid Companion identity response');this.sourceKey=hex(info.slice(4,36));
        if(recovered){
          OWNED_USB_FOLDERS.delete(this.port);
          if(this.sourceKey!==recovered)throw Error('The reconnected USB source has a different identity');
        }
        const v=new DataView(info.buffer,info.byteOffset,info.byteLength);
        this.radio=[v.getUint32(48,true)/1000,v.getUint32(52,true)/1000,info[56],info[57]];
        // DEVICE_QUERY also declares the app protocol version; version 4
        // matches MeshCore Open and we decode both legacy and v3 inbox frames.
        try{
          const device=await this.commandAny(Uint8Array.of(22,4),[13],true);
          if(device[0]===13){
            if(device.length>=2)this.firmwareProtocol=device[1];
            this.firmwareBuildDate=deviceText(device,8,12);
            this.firmwareBoardName=deviceText(device,20,40);
            this.firmwareVersion=deviceText(device,60,20);
            this.firmwareVersionTruncated=!!this.firmwareVersion&&this.firmwareVersion.length>=19;
          }
        }catch(error){if(this.failure||error.message!=='Companion rejected the command')throw error;}
        // Contact browsing is available even on stock/older Companions. An
        // explicit unsupported response is harmless; an I/O timeout is not.
        try {
          // Older Companions use command 66 for a FEM read and may return OK,
          // not a CLI reply. Accept any response to this read-only probe.
          const frame=await this.commandAny(join(Uint8Array.of(66),enc.encode('get ota.direct')),[29],true);
          this.localCliSupported=frame[0]===29;
          let status=this.localCliSupported?dec.decode(frame.slice(1)).trim():'';
          if (/^>?\s*ota\.direct v=2 active=[01] busy=[01]\s*$/i.test(status)) {
            const cap=await this.localCommand('get ota.direct.capabilities');
            const capabilities=/^>?\s*ota\.direct\.cap guarded_cli=1 guarded_radio=1(?: guarded_wifi=([01]))?(?: guarded_ble=([01]))?\s*$/i.exec(cap);
            this.otaSupported=!!capabilities;
            this.wifiGuardSupported=capabilities?.[1]==='1';
            this.bleGuardSupported=capabilities?.[2]==='1';
            if(this.otaSupported)status=await this.recoverOwnedDirectGuard(status);
            if(this.otaSupported&&!/^>?\s*ota\.direct v=2 active=0 busy=0\s*$/i.test(status))
              this.otaUnavailableReason='The Companion OTA mailbox is already in use';
            else if(this.otaSupported)this.otaUnavailableReason='';
          }
        }catch(error){if(this.failure||error.message!=='Companion rejected the command')throw error;}
        this.otaMode=this.otaSupported?'guarded':'legacy';
        if(this.localCliSupported){
          try{
            const reply=(await this.localCommand('ver')).replace(/^>\s*/,'').trim();
            const full=reply.match(/^(v?\d+(?:\.\d+){1,4}[^\s()]*)(?:\s|$)/i)?.[1];
            if(full){this.firmwareVersion=full;this.firmwareVersionTruncated=false;}
          }catch(error){if(this.failure)throw error;}
          const limit=String(await this.localCommand('get usb.raw.max')).trim().replace(/^>\s*/,'');
          if(/^\d+$/.test(limit)&&Number(limit)>=2&&Number(limit)<=300)this.usbRawFrameMax=Math.min(188,Number(limit));
          else if(!/^(?:(?:err(?:or)?\s*:?\s*)?(?:unknown|unsupported)\b)/i.test(limit))
            throw Error('Cannot confirm the Companion USB raw-packet limit');
          if(this.usbRawFrameMax<188){
            const folder=String(await this.localCommand('ota folder')).trim().replace(/^>\s*/,'');
            this.usbFolderProbePending=/^ERR mOTA (?:needs 128 free queue slots\b|is out of memory\b)/i.test(folder);
            this.usbFolderSupported=/^folder=off\b/.test(folder)||this.usbFolderProbePending;
            if(/^folder=on\b/.test(folder))throw Error('The USB Companion already has an attached OTA folder');
            if(this.usbFolderSupported&&!this.usbFolderProbePending){
              const stats=await this.localCommand('ota stats');
              if(!/\bfetch idle\b/i.test(stats))throw Error('The USB Companion already has an OTA download');
            }
            if(this.usbFolderSupported){
              if(this.otaSupported&&this.otaUnavailableReason)
                throw Error(this.otaUnavailableReason);
              // Some development Full builds have the guarded API but the
              // older USB envelope. Their existing folder implementation is
              // used with the ordinary, preserved-inbox admin path instead.
              this.otaSupported=false;this.otaMode='legacy';
            }
          }
        }
        return this;
      }catch(e){await this.close();throw e;}
    }
    async readLoop(){try{while(this.running){const initial=this.sourceProbeBytes;this.sourceProbeBytes=null;const {value,done}=initial?.length?{value:initial,done:false}:await this.reader.read();if(done){if(this.running)throw Error('Companion disconnected');break;}for(const byte of value){
        const bytes=Uint8Array.of(byte);
        if(this.usbFolderSource?.ownsStream())this.usbFolderSource.feed(bytes);
        else for(const frame of this.decoder.feed(bytes))this.onFrame(frame);
      }}}
      catch(e){if(this.running){this.failure=e;this.usbFolderSource?.fail(e);this.pending?.reject(e);this.loginWaiter?.reject(e);}}}
    onFrame(frame){
      if(frame[0]===0x88&&frame.length>5&&this.serving){
        const packet=frame.slice(3);
        if(isOtaDataRequest(packet)&&this.radioQueue.some(queued=>samePacket(queued,packet)))return;
        if(this.radioQueue.length<64){this.radioQueue.push(packet);this.pumpRadio();}return;
      }
      if((frame[0]===0x85||frame[0]===0x86)&&this.loginWaiter&&frame.length>=8&&hex(frame.slice(2,8))===this.knownRepeater.slice(0,12)){
        const waiter=this.loginWaiter;this.loginWaiter=null;
        if(frame[0]!==0x85)waiter.reject(Error('Repeater rejected the login'));
        else if(waiter.standard){this.investigationPermission=frame.length>=13?({0:'guest',1:'read-only',2:'read-write',3:'admin',4:'region manager',5:'filter manager'}[frame[12]&7]||'unknown'):'unknown';waiter.resolve();}
        else if(frame.length<13||!(frame[1]&1)||(frame[12]&7)!==3)waiter.reject(Error('Repeater rejected the admin login'));else waiter.resolve();return;
      }
      if(this.pending?.contacts){
        const p=this.pending;
        if(frame[0]===1){this.failContactList(p,'Companion could not list contacts');return;}
        if(frame[0]===2){
          if(frame.length!==5){this.failContactList(p,'Invalid contact list');return;}
          const count=new DataView(frame.buffer,frame.byteOffset,frame.byteLength).getUint32(1,true);
          if(count>4096){this.failContactList(p,'Contact list exceeds the supported size');return;}
          // A live table change restarts the firmware's snapshot. Discard the
          // partial snapshot, not the connection; retain the original deadline.
          p.started=true;p.rows=[];p.keys=new Set();return;
        }
        if(frame[0]===3){
          if(!p.started||frame.length!==148||p.rows.length>=4096){this.failContactList(p,'Invalid contact record');return;}
          const type=frame[33],flags=frame[34],path=frame[35];
          if(path!==255&&(path>>6)===3){this.failContactList(p,'Invalid contact path');return;}
          const nameBytes=frame.slice(100,132),end=nameBytes.indexOf(0),key=hex(frame.slice(1,33));
          if(p.keys.has(key)){this.failContactList(p,'Duplicate contact in snapshot');return;}p.keys.add(key);
          p.rows.push({key,publicKey:key,type,favorite:!!(flags&1),hops:path===255?null:path&63,name:dec.decode(end<0?nameBytes:nameBytes.slice(0,end))});return;
        }
        if(frame[0]===4){clearTimeout(p.timer);this.pending=null;if(!p.started||frame.length!==5){this.failContactList(p,'Incomplete contact list');return;}
          p.rows.sort((a,b)=>Number(b.favorite)-Number(a.favorite)||a.type-b.type||(a.hops??Infinity)-(b.hops??Infinity)||a.name.localeCompare(b.name)||a.publicKey.localeCompare(b.publicKey));
          this.contactList=p.rows;p.resolve(p.rows.slice());return;}
      }
      if(this.pending&&(frame[0]===1||frame[0]===this.pending.code||this.pending.codes?.includes(frame[0])||(this.pending.anyResponse&&frame[0]<128))){
        const pending=this.pending;this.pending=null;clearTimeout(pending.timer);
        if(frame[0]===1){const error=Error('Companion rejected the command');if(frame.length>=2)error.companionErrorCode=frame[1];pending.reject(error);}else pending.resolve(frame);
      }
    }
    failContactList(p,message){
      clearTimeout(p.timer);this.pending=null;
      // The remaining stream has no request ID. Never let those records be
      // interpreted as the reply to a following inbox read or CLI command.
      this.failure=Error(message+'; reconnect the USB source');p.reject(this.failure);
    }
    command(payload,code){return this.commandAny(payload,[code]);}
    async advertPath(publicKey){
      if(!/^[a-f0-9]{64}$/i.test(publicKey||''))throw Error('Invalid contact public key');
      let frame;
      try{frame=await this.commandAny(join(Uint8Array.of(42,0),unhex(publicKey)),[22]);}
      catch(error){if(error.companionErrorCode===2)return null;throw error;}
      if(frame.length<6)throw Error('Invalid advertisement path response');
      const encoded=frame[5],hops=encoded&63,width=(encoded>>6)+1;
      if(width>3||hops*width>64||frame.length!==6+hops*width)throw Error('Invalid advertisement path response');
      const timestamp=new DataView(frame.buffer,frame.byteOffset,frame.byteLength).getUint32(1,true);
      const path=[];for(let i=0;i<hops;i++)path.push(hex(frame.slice(6+i*width,6+(i+1)*width)).toUpperCase());
      return {timestamp,hops,path};
    }
    commandAny(payload,codes,anyResponse=false,timeoutMs=this.options.commandTimeout??15000){
      if(this.diagnosticDeadline!==undefined)timeoutMs=Math.min(timeoutMs,Math.max(1,this.diagnosticDeadline-Date.now()));
      const operation=usbOperation(payload),radio=requestRadio(this);
      const run=this.queue.then(()=>new Promise((resolve,reject)=>{
        if(this.diagnosticCanContinue&&!this.diagnosticCanContinue())return reject(Error('Failure diagnostics canceled before the USB request'));
        if(!this.running||this.failure)return reject(this.failure||Error('Companion is disconnected'));
        if(this.usbFolderSource?.blocksAppCommands())return reject(Error('USB folder must return to Binary mode before an app command'));
        if(payload.length>this.usbRawFrameMax)return reject(Error('Companion command exceeds its USB receive limit'));
        const timer=setTimeout(()=>{this.pending=null;this.failure=Error('Companion response timed out while '+operation+'; reconnect before retrying');this.failure.otaUsbTimeout=true;reject(this.failure);},timeoutMs);
        this.pending={codes,anyResponse,resolve,reject,timer};this.writer.write(packet(payload)).catch(e=>{clearTimeout(timer);this.pending=null;this.failure=e;reject(e);});
      })).catch(error=>{throw errorContext(error,usbContext(payload,timeoutMs,radio));});this.queue=run.catch(()=>{});return run;
    }
    contacts(){
      if(this.usbFolderSource?.ownsStream())return this.withFolderPaused(()=>this.contactsBinary(),false);
      return this.contactsBinary();
    }
    contactsBinary(){
      const run=this.queue.then(()=>new Promise((resolve,reject)=>{
        if(!this.running||this.failure)return reject(this.failure||Error('Companion is disconnected'));
        if(this.usbFolderSource?.blocksAppCommands())return reject(Error('USB folder must return to Binary mode before a contact refresh'));
        const timer=setTimeout(()=>{this.pending=null;this.failure=Error('Contact list timed out; reconnect before retrying');reject(this.failure);},this.options.contactsTimeout??60000);
        this.pending={contacts:true,started:false,rows:[],resolve,reject,timer};
        this.writer.write(packet(Uint8Array.of(4))).catch(e=>{clearTimeout(timer);this.pending=null;this.failure=e;reject(e);});
      })).catch(error=>{throw errorContext(error,{otaStep:'Loading source contacts',otaCommand:'contacts',otaEndpoint:'USB Companion',otaTimeoutMs:this.options.contactsTimeout??60000,otaRadio:'USB/local command (no LoRa transmission)'});});this.queue=run.catch(()=>{});return run;
    }
    selectTarget(key){
      key=String(key).toLowerCase();unhex(key);
      if(this.guard||this.authenticated||this.serving)throw Error('Close the active OTA session before changing target');
      if(this.investigationEnabled||this.investigationAuthenticated)throw Error('Disconnect before changing the investigation target');
      const match=this.contactList.find(c=>c.publicKey===key);
      if(this.knownRepeater!==key)this.failureIdentityCache=null;
      this.knownRepeater=key;this.peerType=match?.type||2;this.radioProbeAdmission=null;
    }
    localCommand(text,{timeoutMs}={}){
      if(timeoutMs!==undefined&&(text!=='get ota.direct'||!Number.isFinite(timeoutMs)||timeoutMs<=0))
        throw Error('A finite positive local status duration is required');
      if(this.usbFolderSource?.ownsStream())return this.withFolderPaused(()=>this.localCommandBinary(text,timeoutMs),false);
      return this.localCommandBinary(text,timeoutMs);
    }
    async localCommandBinary(text,timeoutMs){
      try{
      if(!this.localCliSupported)throw Error('This Companion cannot report local CLI settings over USB');
      if(typeof text!=='string'||!text.length||/[\r\n\0]/.test(text)||enc.encode(text).length>180)throw Error('Invalid Companion command');
      const reply=dec.decode((await this.commandAny(join(Uint8Array.of(66),enc.encode(text)),[29],false,
        timeoutMs??this.options.commandTimeout??15000)).slice(1)).trim();
      if(text==='get radio'){
        const m=reply.match(/^>?\s*(\d+(?:\.\d+)?),(\d+(?:\.\d+)?),(\d+),(\d+)\s*$/);
        if(!m)throw Error('Cannot read current Companion radio settings');
        this.radio=m.slice(1).map(Number);return reply;
      }
      // Companion reports these exact messages only when its radio driver has
      // no RXPS implementation. Unknown settings and other errors stay errors.
      if(text==='get radio.rxps'&&/^Error: RX power saving (?:is unsupported on this radio|unsupported on radio)$/.test(reply))return '> off,unsupported';
      return reply;
      }catch(error){throw errorContext(error,{otaStep:'Reading local source setting',otaCommand:safeCommand(text),otaEndpoint:'USB Companion',otaTimeoutMs:this.options.commandTimeout??15000});}
    }
    withFolderPaused(fn,wait=true){
      const run=this.folderQueue.then(async()=>{
        const source=this.usbFolderSource;
        if(!source)return fn();
        if(source.ownsStream()){
          if(wait&&this.serving)await source.waitServeWindow();
          await this.stopUsbFolder();
        }
        if(!this.serving)throw Error('Stopped; no further USB folder commands were sent');
        try{return await fn();}
        finally{
          await this.queue;
          if(this.serving&&this.usbFolderAttached&&!this.failure){
            // A late reply or unrelated message may have arrived while the
            // folder was paused. Old firmware can drain its offline queue to
            // allocate the OTA context, so save the inbox before every resume.
            await this.preserveFolderInbox();
            if(this.serving&&!this.failure)await this.startUsbFolder();
          }
        }
      });
      this.folderQueue=run.catch(()=>{});return run;
    }
    async startUsbFolder(){
      clearTimeout(this.advertTimer);
      OWNED_USB_FOLDERS.set(this.port,{source:this.usbFolderSource,key:this.sourceKey});
      // Every entry begins at a known binary command boundary. Any old
      // unsolicited decoder prefix must not survive a protocol handoff.
      this.decoder=new Decoder();
      const reply=await this.usbFolderSource.start();
      // The firmware may attach the host yet omit the selected file because
      // its registry is full, the file is incompatible, or the MID already
      // exists. A duplicate can still be served, so report rather than assume
      // that zero host entries proves the manifest is unavailable.
      const match=/\badvertising\s+(\d+)\/(\d+)\s+host mOTAs\b/i.exec(String(reply||''));
      if(match){
        const advertised=Number(match[1]),offered=Number(match[2]),key=advertised+'/'+offered;
        if(Number.isSafeInteger(advertised)&&Number.isSafeInteger(offered)&&this.folderAdmission!==key){
          this.folderAdmission=key;
          try{this.options.onFolderAdmission?.({advertised,offered});}catch(_){}
        }
      }
    }
    async stopUsbFolder(){
      await this.usbFolderSource.stop();
      OWNED_USB_FOLDERS.delete(this.port);
    }
    async recoverUsbFolder(){
      const owned=OWNED_USB_FOLDERS.get(this.port);
      if(!owned)return null;
      const Folder=serialFolder()?.CompanionFolderSource;
      const previous=owned.source;
      const source=new Folder(bytes=>this.writer.write(bytes),previous.seeder.info,
        previous.seeder.blob,{compress:previous.seeder.compress,
          transitionTimeout:this.options.folderRecoveryTimeoutMs??5000});
      source.mode='folder';this.usbFolderSource=source;
      try{await source.stop();}
      catch(error){if(this.failure)throw error;}
      // The source may already have returned to Binary on physical disconnect.
      // A single read-only APP_START below proves the protocol and full key;
      // no folder-on write or remote command is repeated during recovery.
      source.interruptWait();source.mode='binary';this.usbFolderSource=null;
      this.decoder=new Decoder();return owned.key;
    }
    get usesUsbFolderFallback(){return this.usbRawFrameMax<188&&this.usbFolderSupported;}
    async preserveFolderInbox(expectedTag=null){
      let reply;
      for(let count=0;count<256;++count){
        const idle=await navigator.locks.request(INBOX_KEY,{mode:'exclusive',ifAvailable:true},async lock=>{
          if(!lock)throw Error('Saved inbox is in use by another tab; try again after it finishes');
          const reservation=this.reserveInbox();
          const frame=await this.commandAny(Uint8Array.of(10),[],true,this.options.inboxTimeout??30000);
          const idle=frame[0]===10;
          const offset=frame[0]===16?4:frame[0]===7?1:-1;
          const tag=expectedTag||this.pendingPullTag;
          const text=tag&&offset>=0&&frame.length>=offset+12&&
            hex(frame.slice(offset,offset+6))===this.knownRepeater.slice(0,12)&&frame[offset+7]===1
            ? dec.decode(frame.slice(offset+12)) : '';
          const matched=reply===undefined&&tag&&text.startsWith(tag);
          if(matched){
            reply=text.slice(tag.length);
            if(this.pendingPullTag===tag){this.pendingPullReply=reply;this.pendingPullTag=null;}
          }
          this.finishInbox(reservation,frame,!idle&&!matched);
          return idle;
        });
        if(idle)return reply;
      }
      throw Error('The Companion inbox is still busy; no USB folder was attached');
    }
    checkPendingPullReply(){
      if(this.pendingPullReply===null)return;
      const reply=this.pendingPullReply;this.pendingPullReply=null;
      if(/^(?:>\s*)?(?:err(?:or)?\b|unknown\b|unsupported\b)/i.test(reply.trim()))
        throw Error('Target rejected OTA pull: '+reply.replace(/[^\x20-\x7e]/g,' ').slice(0,160));
      const match=/^(?:>\s*)?OK\s+(?:pulling|resuming|paused)\b.*\bmid=([0-9a-f]{8})\b/i.exec(reply.trim());
      if(match&&match[1].toLowerCase()===this.pendingPullMid)this.pullTargetAcknowledged=true;
    }
    async ensureUsbFolderReady(){
      if(!this.usesUsbFolderFallback||!this.usbFolderProbePending)return;
      await this.preserveFolderInbox();
      const folder=String(await this.localCommand('ota folder')).trim().replace(/^>\s*/,'');
      if(!/^folder=off\b/.test(folder)){
        if(/^folder=on\b/.test(folder))throw Error('The USB Companion already has an attached OTA folder');
        const error=Error('The USB Companion firmware source is unavailable: '+folder);
        if(/^(?:(?:err(?:or)?\s*[:\-]?\s*)?(?:unknown|unsupported)\b|err\s+not\s+built\s+with\s+OTA_FOLDER_SERIAL\b)/i.test(folder))
          error.sourceUpdateRequired='companion';
        throw error;
      }
      const stats=await this.localCommand('ota stats');
      if(!/\bfetch idle\b/i.test(stats))throw Error('The USB Companion already has an OTA download');
      this.usbFolderProbePending=false;
    }
    async savedSourceRadio(){
      // CMD_APP_START cancels current serial operations on newer firmware.
      // For legacy units without a local CLI, use only the saved tuple already
      // obtained when opening the connection; it is not a live radio read.
      if(!this.radio||this.radio.length!==4||this.radio.some(v=>!Number.isFinite(v)||v<=0))throw Error('Cannot read the Companion saved radio settings');
      return this.radio.slice();
    }
    withAdmin(fn){const p=this.admin.then(fn);this.admin=p.catch(()=>{});return p;}
    async guardMode(mode,extra=new Uint8Array(),{password=this.authenticatedPassword}={}){
      const source=this.sourceKey,target=this.knownRepeater;
      const track=source&&/^[a-f0-9]{64}$/i.test(source)&&/^[a-f0-9]{64}$/i.test(target)&&
        this.port&&(typeof this.port==='object'||typeof this.port==='function');
      if(track&&mode===1){
        // Prove the absence of another owner before journaling an arm that may
        // be accepted even if its USB acknowledgement is subsequently lost.
        const status=String(await this.localCommand('get ota.direct')).trim();
        if(this.sourceKey!==source||this.knownRepeater!==target)
          throw Error('The USB source or target changed before arming its OTA guard');
        if(!/^>?\s*ota\.direct v=2 active=0 busy=[01]\s*$/i.test(status))
          throw Error('The Companion OTA mailbox is already in use; reconnect before retrying');
        OWNED_DIRECT_GUARDS.set(this.port,{source:source.toLowerCase(),target:target.toLowerCase(),transport:this,password,closeAttempted:false});
      }
      const owned=track?OWNED_DIRECT_GUARDS.get(this.port):null;
      if(mode===3&&owned&&owned.source===source.toLowerCase()&&owned.target===target.toLowerCase()){
        if(owned.closeAttempted)throw Error('The previous OTA guard close is unconfirmed; reconnect to check it without repeating the close');
        OWNED_DIRECT_GUARDS.set(this.port,{...owned,closeAttempted:true});
      }
      await this.command(join(Uint8Array.of(52,mode),unhex(this.knownRepeater),extra),0);
      if(mode===3&&owned&&owned.source===source.toLowerCase()&&owned.target===target.toLowerCase())
        OWNED_DIRECT_GUARDS.delete(this.port);
    }
    async waitForDirectIdle(status=null,{maxDurationMs=this.options.guardIdleTimeoutMs??5000}={}){
      const started=Date.now(),deadline=started+maxDurationMs;
      const context={otaStep:'Waiting for the USB source radio to become idle',otaCommand:'get ota.direct',
        otaEndpoint:'USB Companion',otaTimeoutMs:maxDurationMs,otaRadio:'USB/local command (no LoRa transmission)'};
      if(!Number.isFinite(started)||!Number.isFinite(maxDurationMs)||maxDurationMs<=0||!Number.isFinite(deadline))
        throw errorContext(Error('Invalid Companion radio-idle deadline'),context);
      let previous=started;
      const remaining=()=>{
        const now=Date.now();if(!Number.isFinite(now)||now<previous)throw errorContext(Error('Invalid Companion radio-idle clock'),context);
        previous=now;return deadline-now;
      };
      for(;;){
        let left=remaining();
        if(left<=0)throw errorContext(Error('The USB Companion radio is still busy; no OTA session was cleared or radio command retried'),context);
        if(status===null){
          status=await this.localCommand('get ota.direct',{timeoutMs:Math.min(this.options.commandTimeout??15000,left)});
          if(remaining()<=0)throw errorContext(Error('The USB Companion radio-idle check exceeded its deadline'),context);
        }
        const match=/^>?\s*ota\.direct v=2 active=([01]) busy=([01])\s*$/i.exec(String(status).trim());
        if(!match)throw errorContext(Error('Cannot verify the Companion OTA mailbox state'),context);
        if(match[1]==='1')throw errorContext(Error('The Companion OTA mailbox is already in use'),context);
        if(match[2]==='0')return status;
        left=remaining();if(left>0)await sleep(Math.min(100,left));status=null;
      }
    }
    async recoverOwnedDirectGuard(status){
      const owned=OWNED_DIRECT_GUARDS.get(this.port);
      if(!owned)return status;
      if(!/^[a-f0-9]{64}$/i.test(this.sourceKey||''))throw Error('Verify the complete USB source identity before recovering its OTA guard');
      if(owned.source!==this.sourceKey.toLowerCase()){
        OWNED_DIRECT_GUARDS.delete(this.port);return status;
      }
      const parse=value=>/^>?\s*ota\.direct v=2 active=([01]) busy=([01])\s*$/i.exec(String(value).trim());
      let current=parse(status);
      if(!current)throw Error('Cannot verify the previous Companion OTA guard state');
      if(current[1]==='1'){
        if(owned.closeAttempted)
          throw Error('The previous Companion OTA guard close is unconfirmed. Reconnect or restart the USB source; its close was not repeated');
        OWNED_DIRECT_GUARDS.set(this.port,{...owned,closeAttempted:true});
        // Mode 3 is local-only and the firmware compares the complete old
        // target key. A different active peer is rejected, never reset.
        await this.command(join(Uint8Array.of(52,3),unhex(owned.target)),0);
        status=null;
      }
      status=await this.waitForDirectIdle(status,{maxDurationMs:this.options.guardRecoveryTimeoutMs??5000});
      OWNED_DIRECT_GUARDS.delete(this.port);return status;
    }
    async ensureGuardedSession(password,investigation=false,{maxIdleDurationMs,allowReacquire=true}={}){
      const context={otaStep:'Checking the current guarded target session',otaCommand:'get ota.direct',
        otaEndpoint:'USB Companion',otaRadio:'USB/local command (no LoRa transmission)'};
      const source=this.sourceKey,target=this.knownRepeater,port=this.port;
      const clear=()=>{this.guard=false;this.authenticated=false;this.authenticatedPassword=null;this.radioProbeAdmission=null;};
      const current=()=>{
        this.assertInvestigationRunning();
        if(this.failure)throw this.failure;
        if(!this.running||this.port!==port||this.sourceKey!==source||this.knownRepeater!==target){
          clear();
          throw errorContext(Error('The guarded USB source or target changed; reconnect before continuing'),context);
        }
      };
      if(typeof password!=='string'||enc.encode(password).length>15||/[\r\n\0]/.test(password))throw Error('Admin password must fit in 15 bytes');
      current();
      if(this.authenticated&&this.authenticatedPassword!==password)
        throw Error('Disconnect and reconnect before changing the admin password');
      if(this.authenticated||this.guard){
        const owned=OWNED_DIRECT_GUARDS.get(port);
        if(!owned||owned.transport!==this||owned.source!==source?.toLowerCase()||owned.target!==target?.toLowerCase()||owned.closeAttempted){
          clear();throw errorContext(Error('Cannot confirm ownership of the current Companion OTA session; reconnect before continuing'),context);
        }
        if(owned.password!==password)throw Error('Disconnect and reconnect before changing the admin password');
        const started=Date.now(),deadline=maxIdleDurationMs===undefined?null:started+maxIdleDurationMs;
        const remaining=()=>{
          if(deadline===null)return Infinity;
          const now=Date.now();
          if(!Number.isFinite(now)||!Number.isFinite(started)||now<started||!Number.isFinite(deadline)||deadline<=now)
            throw errorContext(Error('The guarded target-session check exceeded its deadline'),context);
          return deadline-now;
        };
        const status=String(await this.localCommand('get ota.direct',
          {timeoutMs:Math.min(this.options.commandTimeout??15000,remaining())})).trim();
        current();remaining();
        if(OWNED_DIRECT_GUARDS.get(port)!==owned){clear();throw errorContext(Error('Companion OTA ownership changed during the session check'),context);}
        const match=/^>?\s*ota\.direct v=2 active=([01]) busy=([01])\s*$/i.exec(status);
        if(!match){clear();throw errorContext(Error('Cannot verify the Companion OTA mailbox state'),context);}
        if(match[1]==='1'){
          if(this.authenticated)return false;
        }
        if(!allowReacquire)throw errorContext(Error('The optional check needs an active verified Companion session; no login or radio command was sent'),
          {...context,otaOptionalUnavailable:true});
        // Firmware expires its five-minute guard independently of the page's
        // cached authentication; an initial login can also be unconfirmed.
        // Close only this exact owned old full target once: an expired owner
        // generation can otherwise reject re-arm. This is local cleanup,
        // never a replay of the requested radio command.
        clear();
        await this.guardMode(3);
        current();remaining();
        await this.login(password,investigation,deadline===null?undefined:{maxIdleDurationMs:remaining()});
        current();return true;
      }
      if(!allowReacquire)throw errorContext(Error('The optional check needs an active verified Companion session; no login or radio command was sent'),
        {...context,otaOptionalUnavailable:true});
      await this.login(password,investigation,{maxIdleDurationMs});
      current();return true;
    }
    async checkClock(){
      try{
      const read=async()=>{const f=await this.command(Uint8Array.of(5),9);if(f.length!==5)throw Error('Cannot verify Companion clock');return new DataView(f.buffer,f.byteOffset,f.byteLength).getUint32(1,true);};
      const current=await read(),now=Math.floor(Date.now()/1000);
      if(current>now+600||current+59<now)throw Error('Companion clock is out of sync. Correct its clock before retrying.');
      this.timestamp=Math.max(this.timestamp,current);
      }catch(error){throw errorContext(error,{otaStep:'Checking source clock',otaCommand:'get device time',otaEndpoint:'USB Companion'});}
    }
    assertStandardTarget(){
      if(!this.knownRepeater||!this.contactList.some(c=>c.publicKey===this.knownRepeater))throw Error('Select a stored contact before continuing');
      if(this.contactList.some(c=>c.publicKey!==this.knownRepeater&&c.publicKey.slice(0,12)===this.knownRepeater.slice(0,12)))throw Error('Contacts share this key prefix; cannot safely select the target');
    }
    investigationProgress(stage,command='',timeoutMs=0,message=''){
      const attempt=this.investigationAttempt||0;
      try{this.options.onInvestigationProgress?.({stage,command,timeoutMs,message,attempt,maxAttempts:attempt?this.investigationMaxAttempts:0});}catch(_){}
    }
    investigationReplyTimeout(){
      if(this.options.investigationTimeout!=null)return this.options.investigationTimeout;
      const contact=this.contactList.find(contact=>contact.publicKey===this.knownRepeater);
      return contact?.hops===0?7000:20000;
    }
    async inspectInvestigationClock(){
      this.investigationProgress('checking-clock');
      try{
        const frame=await this.command(Uint8Array.of(5),9);
        if(frame.length!==5)throw Error('Invalid clock response');
        const clock=new DataView(frame.buffer,frame.byteOffset,frame.byteLength).getUint32(1,true);
        const delta=clock-Math.floor(Date.now()/1000);
        if(delta>600||delta < -59){
          const difference=Math.abs(delta);
          this.investigationProgress('clock-warning','',0,'The Companion clock differs from this computer by about '+difference+' seconds ('+(delta<0?'behind':'ahead')+'). A wrong clock can cause the target to ignore commands. Check both clocks.');
        }
      }catch(error){
        if(this.failure)throw error;
        this.investigationProgress('clock-warning','',0,'Could not verify the Companion clock. A wrong clock can cause the target to ignore commands.');
      }
    }
    assertInvestigationRunning(){
      if(this.investigationCancelled)throw Error('Investigation canceled. Disconnect and reconnect before trying again.');
    }
    async retryInvestigation(text,run){
      if(!isReadOnly(text))throw Error('Only approved read-only investigation commands are allowed');
      // Until the identity check receives a response, keep probing bounded.
      // Thereafter the target has replied, so tolerate a weaker RF link.
      const maxAttempts=this.investigationAuthenticated?11:7;
      this.investigationMaxAttempts=maxAttempts;
      try{
        for(let attempt=1;attempt<=maxAttempts;attempt++){
          this.assertInvestigationRunning();this.investigationAttempt=attempt;
          try{const reply=await run();this.assertInvestigationRunning();return reply;}
          catch(error){
            errorContext(error,{otaAttempt:attempt,otaMaxAttempts:maxAttempts});
            this.assertInvestigationRunning();
            if(!error?.loraReplyTimeout||this.failure)throw error;
            if(attempt===maxAttempts){error.attempts=attempt;throw error;}
            this.investigationProgress('retrying-command',text);
          }
        }
      }finally{this.investigationAttempt=0;this.investigationMaxAttempts=0;}
    }
    cancelInvestigation(){
      if(!this.investigationEnabled)return;
      this.investigationCancelled=true;
      this.failure=Error('Investigation canceled. Reconnect the USB source before continuing.');
      // Let an in-flight inbox read finish and save its removed message.
      // Other work must wait for a fresh connection and identity check.
      if(this.pending?.contacts){
        const pending=this.pending;this.pending=null;clearTimeout(pending.timer);
        pending.reject(this.failure);
      }
      if(this.loginWaiter){const waiter=this.loginWaiter;this.loginWaiter=null;waiter.reject(Error('Investigation canceled. Disconnect and reconnect before trying again.'));}
    }
    enableStandardInvestigation(){
      if(this.otaSupported)throw Error('Standard inbox mode is only for older Companion firmware');
      this.assertInvestigationRunning();
      this.assertStandardTarget();
      // Every dequeue reserves storage under an origin-wide lock before it runs.
      if(!globalThis.navigator?.locks?.request)throw Error('This browser cannot safely coordinate saved inbox messages');
      inboxRecords();
      this.investigationEnabled=true;
    }
    getPreservedMessages(){return preservedMessages().filter(r=>r.sourceKey===this.sourceKey);}
    reserveInbox(){
      return reservePreservedInbox(this.sourceKey);
    }
    finishInbox(id,frame,preserve){
      const saved=finishPreservedInbox(this.sourceKey,id,frame,preserve);
      if(saved){try{this.options.onPreserved?.(saved.message,saved.count);}catch(_){}}
    }
    async standardReply(text,otaControl=false){
      const radio=requestRadio(this),path=targetPath(this);
      try{
      if(!this.investigationEnabled||!(otaControl?legacyOtaCommand(text):isReadOnly(text)))throw Error('Only approved OTA commands are allowed');
      if(!this.investigationAuthenticated&&!(text==='get public.key'&&this.investigationProofPending))throw Error('Verify the target before running investigation commands');
      if(otaControl&&!this.investigationVerified)throw Error('Verify the target full public key before updating');
      if(otaControl&&text==='ota status')this.checkPendingPullReply();
      this.assertInvestigationRunning();
      this.investigationProgress('refreshing-contacts',text,this.options.contactsTimeout??60000);
      await this.contacts();this.assertInvestigationRunning();this.assertStandardTarget();
      if(this.used.size>=7921)throw Error('Reconnect before sending more commands');
      let correlation;do{const r=crypto.getRandomValues(new Uint8Array(2));correlation=String.fromCharCode(33+r[0]%90,33+r[1]%90);}
      while(correlation.includes('|')||this.used.has(correlation));this.used.add(correlation);
      const tag=correlation+'|';this.timestamp=Math.max(Math.floor(Date.now()/1000),this.timestamp+1);
      this.investigationProgress('sending-command',text,this.options.commandTimeout??15000);
      await this.command(join(Uint8Array.of(2,1,0),u32(this.timestamp),unhex(this.knownRepeater).slice(0,6),enc.encode(tag+text)),6);
      this.investigationProgress('command-sent',text);
      this.assertInvestigationRunning();
      if(otaControl&&/^ota pull [a-f0-9]{8} flash$/i.test(text)&&this.usbFolderSource&&this.serving){
        // Do not leave the firmware source detached while waiting for a slow
        // remote acknowledgement. Consume an already queued matching reply;
        // otherwise the outcome is uncertain and the caller must read back
        // the target's exact manifest ID and state without repeating the pull.
        this.pendingPullTag=tag;this.pendingPullReply=null;this.pendingPullMid=text.match(/^ota pull ([a-f0-9]{8}) flash$/i)[1].toLowerCase();this.pullTargetAcknowledged=false;
        const reply=await this.preserveFolderInbox(tag);
        if(reply!==undefined){
          this.checkPendingPullReply();
          if(this.pullTargetAcknowledged){this.investigationProgress('command-result',text);return reply;}
        }
        const error=Error('Remote command timed out; result is unknown');error.loraReplyTimeout=true;throw error;
      }
      const replyTimeout=isReadOnly(text)?this.investigationReplyTimeout():(this.options.investigationTimeout??20000);
      const deadline=Date.now()+replyTimeout;
      this.investigationProgress('waiting-reply',text,replyTimeout);
      while(Date.now()<deadline){
        this.assertInvestigationRunning();
        const result=await navigator.locks.request(INBOX_KEY,{mode:'exclusive',ifAvailable:true},async lock=>{
          if(!lock)throw Error('Saved inbox is in use by another tab; try again after it finishes');
          // Pace destructive inbox reads on older/native-USB Companions. A
          // slow response stays attached to the same reservation and request;
          // never dequeue a second message to retry a missing first reply.
          await sleep(this.options.inboxPollDelay??20);
          this.assertInvestigationRunning();
          const reservation=this.reserveInbox();let frame;
          const waiting=setTimeout(()=>this.investigationProgress('waiting-inbox',text,this.options.inboxTimeout??30000),this.options.commandTimeout??15000);
          try{frame=await this.commandAny(Uint8Array.of(10),[],true,this.options.inboxTimeout??30000);}
          catch(e){throw errorContext(Error((e?.message||e)+'; a queued message may have been removed before it could be saved'),inheritedContext(e));}
          finally{clearTimeout(waiting);}
          if(frame[0]===10){this.finishInbox(reservation,frame,false);return {idle:true};}
          const offset=frame[0]===16?4:frame[0]===7?1:-1;
          if(offset>=0&&frame.length>=offset+12&&hex(frame.slice(offset,offset+6))===this.knownRepeater.slice(0,12)&&frame[offset+7]===1){
            const reply=dec.decode(frame.slice(offset+12));
            if(reply.startsWith(tag)){this.finishInbox(reservation,frame,false);return {reply:reply.slice(tag.length)};}
            if(this.pendingPullTag&&reply.startsWith(this.pendingPullTag)){
              this.pendingPullReply=reply.slice(this.pendingPullTag.length);this.pendingPullTag=null;
              this.finishInbox(reservation,frame,false);return {pullReply:true};
            }
          }
          this.finishInbox(reservation,frame,true);return {};
        });
        this.assertInvestigationRunning();
        if(result.pullReply)this.checkPendingPullReply();
        if(result.reply!==undefined){this.investigationProgress('command-result',text);this.rememberFailureIdentity(text,result.reply);return result.reply;}
        if(result.idle)await sleep(500);
      }
      this.investigationProgress('command-timeout',text);
      const error=Error('Remote command timed out; result is unknown');error.loraReplyTimeout=true;throw error;
      }catch(error){throw remoteError(error,text,{otaTimeoutMs:isReadOnly(text)?this.investigationReplyTimeout():(this.options.investigationTimeout??20000),otaPath:path,otaRadio:radio});}
    }
    async investigateVerifyPeer(key,password=''){
      const radio=requestRadio(this),path=targetPath(this,this.otaSupported);
      this.validate(key);return this.withAdmin(()=>this.withFolderPaused(async()=>{
        if(this.otaSupported){
          this.investigationEnabled=true;this.assertInvestigationRunning();
          if(this.investigationAuthenticated&&password!==this.investigationPassword)throw Error('Disconnect and reconnect before changing the admin password');
          await this.ensureGuardedSession(password,true);
          this.investigationPassword=password;this.investigationAuthenticated=true;this.investigationVerified=true;
          return this.knownRepeater;
        }
        if(!this.investigationEnabled)throw Error('Enable standard investigation first');
        this.assertInvestigationRunning();
        if(this.investigationAuthenticated){if(password!==this.investigationPassword)throw Error('Disconnect and reconnect before changing the admin password');return this.knownRepeater;}
        if(typeof password!=='string'||enc.encode(password).length>15||/[\r\n\0]/.test(password))throw Error('Admin password must fit in 15 bytes');
        await this.inspectInvestigationClock();this.assertInvestigationRunning();
        this.investigationProgress('refreshing-contacts',password ? 'login' : 'ACL',this.options.contactsTimeout??60000);
        await this.contacts();this.assertInvestigationRunning();this.assertStandardTarget();
        const loginTimeout=this.investigationReplyTimeout();
        const loginLabel=password?'login':'passwordless login';
        const response=new Promise((resolve,reject)=>{const timer=setTimeout(()=>{this.loginWaiter=null;reject(loraTimeout('Repeater login timed out'));},loginTimeout);this.loginWaiter={standard:true,resolve:()=>{clearTimeout(timer);resolve();},reject:e=>{clearTimeout(timer);reject(e);}};});
        response.catch(()=>{}); // Cancellation can precede the Companion's send acknowledgement.
        this.investigationProgress('sending-login',loginLabel,this.options.commandTimeout??15000);
        try{await this.command(join(Uint8Array.of(26),unhex(this.knownRepeater),enc.encode(password)),6);this.assertInvestigationRunning();this.investigationProgress('waiting-login',loginLabel,loginTimeout);await response;this.assertInvestigationRunning();}
        catch(e){
          this.loginWaiter?.reject(e);await response.catch(()=>{});this.assertInvestigationRunning();
          if(password||this.failure||!['Repeater login timed out','Repeater rejected the login'].includes(e?.message))throw e;
          // Blank login can refresh the reply path, but direct ACL access can
          // still work when that login is unsupported or its reply was lost.
          this.investigationPermission='unknown';
          this.investigationProgress('login-fallback','',0,'No confirmed passwordless login; trying existing ACL access.');
        }
        this.investigationProgress('identity','get public.key',this.investigationReplyTimeout());
        this.investigationProofPending=true;let proof;
        try{proof=await this.retryInvestigation('get public.key',()=>this.standardReply('get public.key'));}finally{this.investigationProofPending=false;}
        const normalized=proof.replace(/^>\s*/,'').trim();
        const unavailable=/^(?:unknown command\b|unsupported\b|error:\s*(?:unknown (?:setting|command)|unsupported)\b|err(?:or)?\s*[:-]?\s*(?:unknown|unsupported)\b)/i.test(normalized)
          || /^(?:(?:err|error)\s*:?\s*)?(?:permission denied|access denied|not authori[sz]ed)\.?$/i.test(normalized);
        if(normalized.toLowerCase()!==this.knownRepeater&&!unavailable)throw remoteError(Error('Target did not prove its full public key'),'get public.key');
        this.investigationVerified=!unavailable;
        this.investigationPassword=password;this.investigationAuthenticated=true;await this.ensureUsbFolderReady();return this.knownRepeater;
      })).catch(error=>{throw errorContext(error,{otaStep:'Logging in to target',otaCommand:'login <arguments hidden>',otaEndpoint:'remote target',otaTimeoutMs:this.investigationReplyTimeout(),otaPath:path,otaRadio:radio});});
    }
    async investigateCommand(key,password,text){this.validate(key);if(!this.investigationAuthenticated)throw Error('Verify the target before running investigation commands');if(password!==this.investigationPassword)throw Error('Disconnect and reconnect before changing the admin password');return this.withAdmin(()=>this.withFolderPaused(async()=>{if(this.otaSupported)await this.ensureGuardedSession(password,true);return this.retryInvestigation(text,()=>this.otaSupported?this.remoteReply(text):this.standardReply(text));}));}
    async login(password,investigation=false,{maxIdleDurationMs}={}){
      const radio=requestRadio(this),path=targetPath(this,true);
      try{
      if(typeof password!=='string'||enc.encode(password).length>15||/[\r\n\0]/.test(password))throw Error('Admin password must fit in 15 bytes');
      if(!this.knownRepeater)throw Error('Select a target first');
      if(!this.otaSupported)throw Error(this.otaUnavailableReason);
      await this.waitForDirectIdle(null,{maxDurationMs:Math.min(this.options.guardIdleTimeoutMs??5000,maxIdleDurationMs??Infinity,
        this.diagnosticDeadline===undefined?Infinity:Math.max(0,this.diagnosticDeadline-Date.now()))});
      await this.checkClock();await this.guardMode(1,Uint8Array.of(this.peerType),{password});this.guard=true;
      if(password||investigation){
        const loginTimeout=investigation?this.investigationReplyTimeout():(this.options.remoteTimeout??75000);
        const loginLabel=password?'login':'passwordless login';
        const response=new Promise((resolve,reject)=>{const timer=setTimeout(()=>{this.loginWaiter=null;reject(loraTimeout('Repeater login timed out'));},loginTimeout);this.loginWaiter={resolve:()=>{clearTimeout(timer);resolve();},reject:e=>{clearTimeout(timer);reject(e);}};});
        response.catch(()=>{});
        this.investigationProgress('sending-login',loginLabel,this.options.commandTimeout??15000);
        try{await this.command(join(Uint8Array.of(26),unhex(this.knownRepeater),enc.encode(password)),6);if(investigation)this.assertInvestigationRunning();this.investigationProgress('waiting-login',loginLabel,loginTimeout);await response;if(investigation)this.assertInvestigationRunning();}
        catch(e){
          this.loginWaiter?.reject(e);await response.catch(()=>{});if(investigation)this.assertInvestigationRunning();
          if(!investigation||password||this.failure||!['Repeater login timed out','Repeater rejected the login','Repeater rejected the admin login'].includes(e?.message))throw e;
          this.investigationProgress('login-fallback','',0,'No confirmed passwordless login; trying existing ACL access.');
        }
      }else{
        // The target may already grant this Companion access in its ACL.
        // Arm a direct return path and require the same full-key proof below.
        this.investigationProgress('checking-acl','ACL',this.options.remoteTimeout??75000);
      }
      if(investigation)this.assertInvestigationRunning();await this.guardMode(2);
      const deadline=Date.now()+(this.options.remoteTimeout??75000);while(Date.now()<deadline){
        if(investigation)this.assertInvestigationRunning();
        const status=await this.localCommand('get ota.direct');if(/^>?\s*ota\.direct v=2 active=1 busy=0\s*$/i.test(status))break;
        if(!/^>?\s*ota\.direct v=2 active=1 busy=1\s*$/i.test(status))throw Error('Companion direct session changed');await sleep(100);
      }
      if(Date.now()>=deadline)throw errorContext(loraTimeout('Return path timed out'),{otaStep:'Preparing direct return path',otaCommand:'get ota.direct',otaEndpoint:'USB Companion',otaTimeoutMs:this.options.remoteTimeout??75000});
      const proof=investigation?await this.retryInvestigation('get public.key',()=>this.remoteReply('get public.key')):await this.remoteReply('get public.key');
      if(proof.replace(/^>\s*/,'').trim().toLowerCase()!==this.knownRepeater)throw remoteError(Error('Repeater did not prove its full public key'),'get public.key');
      this.authenticated=true;this.authenticatedPassword=password;
      }catch(error){throw errorContext(error,{otaStep:'Logging in to target',otaCommand:'login <arguments hidden>',otaEndpoint:'remote target',otaTimeoutMs:investigation?this.investigationReplyTimeout():(this.options.remoteTimeout??75000),otaPath:path,otaRadio:radio});}
    }
    async remoteReply(text,{allowReacquire=true}={}){
      const radio=requestRadio(this),path=targetPath(this,true);
      try{
      if(!text||/[\r\n\0]/.test(text)||enc.encode(text).length>152)throw Error('Invalid remote command');
      if(this.investigationAttempt)this.assertInvestigationRunning();
      if(this.used.size>=7921)throw Error('Reconnect before sending more commands');
      let correlation;do{const r=crypto.getRandomValues(new Uint8Array(2));correlation=String.fromCharCode(33+r[0]%90,33+r[1]%90);}
      while(correlation.includes('|')||this.used.has(correlation));this.used.add(correlation);
      const tag=correlation+'|';
      try{await this.guardMode(4,enc.encode(tag));}
      catch(error){
        // The lease can expire while a local USB request is queued after the
        // action-boundary check. A rejected mailbox arm has not sent CMD2 to
        // the radio yet. Reacquire only our now-inactive session, then arm
        // once; an active/foreign owner or any unanswered USB write stops.
        if(error?.companionErrorCode!==4||!this.authenticated||!this.guard||this.failure)throw error;
        if(!allowReacquire){
          await this.ensureGuardedSession(this.authenticatedPassword,false,{allowReacquire:false,
            maxIdleDurationMs:Math.min(this.options.remoteTimeout??5000,5000)});
          throw error;
        }
        const reacquired=await this.ensureGuardedSession(this.authenticatedPassword,!!this.investigationAttempt);
        if(!reacquired)throw error;
        await this.guardMode(4,enc.encode(tag));
      }
      if(this.investigationAttempt)this.assertInvestigationRunning();
      this.timestamp=Math.max(Math.floor(Date.now()/1000),this.timestamp+1);
      if(isReadOnly(text))this.investigationProgress('sending-command',text,this.options.commandTimeout??15000);
      await this.command(join(Uint8Array.of(2,1,0),u32(this.timestamp),unhex(this.knownRepeater).slice(0,6),enc.encode(tag+text)),6);
      let replyTimeout=this.investigationAttempt?this.investigationReplyTimeout():(this.options.remoteTimeout??75000);
      if(this.diagnosticDeadline!==undefined)replyTimeout=Math.min(replyTimeout,Math.max(0,this.diagnosticDeadline-Date.now()));
      if(isReadOnly(text)){
        this.investigationProgress('command-sent',text);
        this.investigationProgress('waiting-reply',text,replyTimeout);
      }
      const deadline=Date.now()+replyTimeout;let result=[],total=null;
      while(Date.now()<deadline){
        if(this.investigationAttempt)this.assertInvestigationRunning();
        const reply=await this.localCommand('get ota.direct.reply '+result.length);
        if(this.investigationAttempt)this.assertInvestigationRunning();
        const m=reply.match(/^>?\s*ota\.reply req=([!-~]{2}) state=(idle|pending|ready) bytes=(\d+) off=(\d+) data=([a-f0-9]+|-)\s*$/i);
        if(!m||m[1]!==correlation||+m[3]>160||+m[4]!==result.length||m[2]==='idle')throw Error('Companion command mailbox changed');
        if(m[2]==='pending'){if(result.length||+m[3]||m[5]!=='-')throw Error('Invalid pending command mailbox');await sleep(this.diagnosticDeadline!==undefined?Math.min(100,Math.max(0,this.diagnosticDeadline-Date.now())):100);continue;}
        const n=+m[3],data=m[5]==='-'?[]:(m[5].match(/../g)||[]).map(x=>parseInt(x,16));
        if((m[5]!=='-'&&m[5].length%2)||data.length>40||result.length+data.length>n||(!data.length&&result.length!==n)||(total!==null&&n!==total))throw Error('Invalid Companion reply page');
        total=n;result.push(...data);if(result.length===total){if(isReadOnly(text))this.investigationProgress('command-result',text);const reply=dec.decode(Uint8Array.from(result));this.rememberFailureIdentity(text,reply);return reply;}
      }if(isReadOnly(text))this.investigationProgress('command-timeout',text);const error=Error('Remote command timed out; result is unknown');error.loraReplyTimeout=true;throw error;
      }catch(error){throw remoteError(error,text,{otaTimeoutMs:this.investigationAttempt?this.investigationReplyTimeout():(this.options.remoteTimeout??75000),otaPath:path,otaRadio:radio});}
    }
    validate(key){if(String(key).toLowerCase()!==this.knownRepeater)throw Error('Target differs from the selected repeater');}
    rememberFailureIdentity(command,reply){
      if(!['ver','board','ota status'].includes(command)||typeof reply!=='string')return;
      const value=reply.trim().replace(/^>\s*/,'');
      if(!value||value.length>160||/^(?:err(?:or)?\b|unknown\b|unsupported\b|permission denied\b|access denied\b)/i.test(value)||/^(?:[-?]|none|unset|null|n\/a)$/i.test(value)||!/^\S[\x20-\x7e]*$/.test(value))return;
      if(!/^[a-f0-9]{64}$/i.test(this.knownRepeater||'')||!/^[a-f0-9]{64}$/i.test(this.sourceKey||''))return;
      let cache=this.failureIdentityCache;
      if(!cache||cache.key!==this.knownRepeater||cache.sourceKey!==this.sourceKey)cache=this.failureIdentityCache={key:this.knownRepeater,sourceKey:this.sourceKey,replies:{}};
      if(command==='ota status'){
        const hardware=/\bhw=([a-z0-9][a-z0-9_.-]{0,63})(?=\s|$)/i.exec(value)?.[1];
        if(!hardware||/^(?:unknown|unset|none|null|0)$/i.test(hardware)||cache.boardOrigin==='earlier board reply')return;
        cache.board='hardware ID '+hardware+' (reported by ota status)';cache.boardOrigin='earlier OTA status hardware ID';cache.replies.board=cache.board;
      }else{
        const field=command==='ver'?'version':'board';cache[field]=value;cache.replies[command]=reply;
        if(command==='board')cache.boardOrigin='earlier board reply';
      }
    }
    cachedFailureIdentity(key){
      this.validate(key);const cache=this.failureIdentityCache;
      if(!cache||cache.key!==this.knownRepeater||cache.sourceKey!==this.sourceKey||(!cache.version&&!cache.board))return null;
      return {...(cache.version?{version:cache.version}:{}),...(cache.board?{board:cache.board,boardOrigin:cache.boardOrigin}:{}),origin:'earlier target reply in this session'};
    }
    async verifyPeer(key,password=''){
      this.validate(key);
      if(!this.otaSupported){
        if(!this.investigationEnabled)throw Error('Confirm the older Companion inbox warning and investigate the target first');
        await this.investigateVerifyPeer(key,password);
        await this.ensureUsbFolderReady();
        if(!this.investigationVerified)throw Error('Verify the target full public key before updating');
        return this.knownRepeater;
      }
      return this.withAdmin(async()=>{await this.ensureGuardedSession(password);this.radioProbeAdmission={key:this.knownRepeater,password};return this.knownRepeater;});
    }
    async probePeerRadio(key,password,profile,{radio,preamble,readback='get tempradio',maxDurationMs}={}){
      let context={otaStep:'Validating radio link probe',otaCommand:'radio link probe (read-only)',otaEndpoint:'browser',
        otaPath:targetPath(this,true),otaRadio:'Source: '+(profile===1?'Radio 2':profile===0?'primary radio':'unconfirmed profile')+
          ' (requested OTA probe profile; reception not confirmed); target: profile not confirmed'};
      const stage=(step,command,endpoint,timeoutMs)=>{
        context={...context,otaStep:step,otaCommand:command,otaEndpoint:endpoint,otaTimeoutMs:timeoutMs};
      };
      let timeout;
      try{
        this.validate(key);
        if(!this.otaSupported||!this.supportsOtaRadio2||this.serving||![0,1].includes(profile))
          throw Error('Radio link probes need an idle guarded Companion with selectable OTA radios');
        if(typeof readback!=='function'&&!RADIO_PROBE_READS.has(readback))throw Error('Only temporary-radio readbacks are allowed in a link probe');
        timeout=radioProbeTimeout(radio,preamble);
        if(maxDurationMs!==undefined&&(!Number.isFinite(maxDurationMs)||maxDurationMs<0))throw Error('Invalid radio probe duration');
      }catch(error){throw errorContext(error,context);}
      return this.withAdmin(async()=>{
        const admission=this.radioProbeAdmission;
        if(!admission||admission.key!==this.knownRepeater||admission.password!==password)
          throw Error('Verify this target and password before probing another radio channel');
        if(this.serving)throw Error('Stop the transfer before probing another radio channel');
        const options=this.options;
        stage('Checking radio probe deadline','radio link probe (read-only)','browser',maxDurationMs??timeout*5);
        const started=Date.now(),deadline=started+(maxDurationMs??timeout*5);
        if(!Number.isFinite(started)||started<0||!Number.isFinite(deadline))throw Error('Invalid radio probe clock');
        let previous=started;
        const clock=()=>{
          const at=Date.now();
          if(!Number.isFinite(at)||at<previous)throw Error('Invalid radio probe clock');
          previous=at;return at;
        };
        this.options={...options,remoteTimeout:timeout};
        const remaining=()=>{
          const left=deadline-clock();
          if(left<=0)throw loraTimeout('Radio link probe timed out');
          return left;
        };
        const closeGuard=async()=>{
          stage('Closing guarded radio probe','USB OTA guard close','USB Companion',options.commandTimeout??15000);
          if(this.guard&&!this.failure)await this.guardMode(3);
          this.guard=false;this.authenticated=false;
        };
        const waitIdle=async active=>{
          stage(active?'Waiting for source return-path transmission':'Waiting for source radio to become idle',
            'get ota.direct','USB Companion',Math.min(timeout,remaining()));
          const until=Math.min(deadline,clock()+timeout);
          while(clock()<until){
            const status=String(await this.localCommand('get ota.direct')).trim().replace(/^>\s*/,'');
            clock();
            const match=/^ota\.direct v=2 active=([01]) busy=([01])$/.exec(status);
            if(!match||Number(match[1])!==active)throw Error('Companion direct session changed during the radio probe');
            if(match[2]==='0')return;
            await sleep(Math.min(100,Math.max(0,until-clock())));
          }
          throw loraTimeout('Return path timed out during the radio probe');
        };
        const read=async command=>{
          stage('Validating radio-probe readback',safeCommand(command),'browser');
          if(!RADIO_PROBE_READS.has(command))throw Error('Only temporary-radio readbacks are allowed in a link probe');
          stage(command==='get public.key'?'Verifying target identity':'Waiting for remote command reply',
            safeCommand(command),'remote target',Math.min(timeout,remaining()));
          // Request timestamps are replay counters measured in whole seconds.
          // Do not make rapid channel probes push that counter into the future.
          const delay=this.radioProbeNextRequestAt-clock();
          if(delay>0){if(delay>=remaining())throw loraTimeout('Radio link probe timed out');await sleep(delay);}
          this.radioProbeNextRequestAt=clock()+1000;
          this.options.remoteTimeout=Math.min(timeout,remaining());
          context.otaTimeoutMs=this.options.remoteTimeout;
          const reply=await this.remoteReply(command);
          remaining();
          const text=String(reply).trim().replace(/^>\s*/,'');
          if(/^(?:err(?:or)?\b|unknown\b|unsupported\b)/i.test(text))throw Error('Target rejected the radio probe: '+text);
          return reply;
        };
        try{
          await closeGuard();
          stage('Checking radio probe deadline','radio link probe (read-only)','browser',maxDurationMs??timeout*5);
          remaining();await waitIdle(0);
          if(remaining()<timeout)throw loraTimeout('Not enough time remains for a radio link probe');
          stage('Selecting source radio for probe','set ota.direct.radio '+(profile?'radio2':'radio'),'USB Companion',options.commandTimeout??15000);
          await this.selectOtaRadio(profile);
          remaining();
          stage('Preparing guarded radio probe','USB OTA guard prepare','USB Companion',options.commandTimeout??15000);
          await this.guardMode(1,Uint8Array.of(this.peerType));this.guard=true;
          remaining();
          stage('Sending direct return path','USB OTA return path','USB Companion',timeout);
          await this.guardMode(2);await waitIdle(1);
          // The existing admin session was admitted on the old channel. Each
          // candidate channel still needs a fresh full-key proof, but no new
          // password login, contact dump or eleven-attempt investigation.
          const proof=String(await read('get public.key')).trim().replace(/^>\s*/,'');
          if(proof.toLowerCase()!==this.knownRepeater)throw Error('Repeater did not prove its full public key');
          const reply=typeof readback==='function'?await readback(read):await read(readback);
          this.authenticated=true;
          return {reachable:true,reply};
        }catch(error){
          errorContext(error,context);
          try{await closeGuard();}
          catch(cleanupError){
            errorContext(cleanupError,context);
            errorContext(cleanupError,{otaRequestCommand:error?.otaCommand,otaRequestStep:error?.otaStep,otaRequestRadio:error?.otaRadio});
            throw cleanupError;
          }
          if(error?.loraReplyTimeout&&!this.failure&&!['USB Companion','USB Repeater'].includes(error.otaEndpoint))
            return {reachable:false,error};
          throw error;
        }finally{this.options=options;}
      }).catch(error=>{throw errorContext(error,context);});
    }
    async requestRemoteRadio(key,password,text,{radio,preamble,maxDurationMs}={}){
      this.validate(key);
      if(!this.otaSupported||!this.supportsOtaRadio2||this.serving||
          !/^(?:tempradio |set tempradio2 )/.test(text)||!legacyOtaCommand(text))
        throw Error('Only a guarded temporary-radio request is allowed');
      const timeout=Math.max(2500,radioProbeTimeout(radio,preamble));
      if(maxDurationMs!==undefined&&(!Number.isFinite(maxDurationMs)||maxDurationMs<0))throw Error('Invalid radio request duration');
      return this.withAdmin(async()=>{
        const admission=this.radioProbeAdmission;
        if(!admission||admission.key!==this.knownRepeater||admission.password!==password||
            !this.guard||!this.authenticated||this.otaRadioProfile!==0||this.serving)
          throw Error('Prove the target on the primary radio before requesting temporary settings');
        if(maxDurationMs!==undefined&&maxDurationMs<timeout)throw loraTimeout('Not enough time remains for a temporary-radio request');
        await this.ensureGuardedSession(password,false,{maxIdleDurationMs:maxDurationMs});
        const options=this.options;
        this.options={...options,remoteTimeout:Math.min(timeout,maxDurationMs??timeout)};
        try{
          // One setter only. A lost RF acknowledgement is resolved by probing
          // both channels; it never authorizes a replay or a new login here.
          const reply=await this.remoteReply(text),result=String(reply).trim().replace(/^>\s*/,'');
          if(/^(?:err(?:or)?\b|unknown\b|unsupported\b)/i.test(result))throw Error('Target rejected temporary radio settings: '+result);
          return reply;
        }finally{this.options=options;}
      });
    }
    async remoteCommand(key,password,text,{maxDurationMs,allowReacquire=true,optionalReplyTimeoutMs,singleAttempt=false}={}){
      this.validate(key);
      const readOnly=isReadOnly(text),bounded=maxDurationMs!==undefined;
      const optionalWrite=optionalReplyTimeoutMs!==undefined;
      if(typeof allowReacquire!=='boolean'||!allowReacquire&&(!this.otaSupported||!readOnly&&!optionalWrite)||
          optionalWrite&&(!this.otaSupported||allowReacquire||!/^set (?:(?:repeat|radio\.flood) (?:on|off)|radio2\.only (?:on|off) [a-fA-F0-9]{16})$/.test(text)||
            !Number.isFinite(optionalReplyTimeoutMs)||optionalReplyTimeoutMs<1||optionalReplyTimeoutMs>10000))
        throw Error('Optional command limits require an approved forwarding setting and an existing guarded session');
      if(bounded&&(!this.otaSupported||!readOnly||!Number.isFinite(maxDurationMs)||maxDurationMs<=0))
        throw Error('A finite positive remote read duration requires a guarded read-only command');
      if(singleAttempt&&(!bounded||!readOnly))throw Error('Single-attempt probes require a bounded read-only command');
      const started=bounded?Date.now():null,deadline=bounded?started+maxDurationMs:null;
      let previous=started,completedAttempts=0,maxAttempts=this.authenticated||this.investigationAuthenticated?11:7;
      const context={otaPath:targetPath(this,true),otaRadio:requestRadio(this)};
      const remaining=()=>{
        if(!bounded)return Infinity;
        const now=Date.now();
        if(!Number.isFinite(now)||!Number.isFinite(started)||started<0||!Number.isFinite(deadline)||now<previous)
          throw remoteError(Error('Invalid remote read clock'),text,context);
        previous=now;return deadline-now;
      };
      const exhausted=cause=>{
        const error=cause?.loraReplyTimeout?cause:loraTimeout('Remote read time budget expired; result is unknown');
        errorContext(error,{otaAttempt:completedAttempts,otaMaxAttempts:maxAttempts});
        if(error.attempts===undefined)error.attempts=completedAttempts;
        error.otaBudgetExhausted=true;
        return remoteError(error,text,{...context,otaTimeoutMs:Math.max(0,deadline-previous)});
      };
      if(bounded&&remaining()<=0)throw exhausted();
      if(!this.otaSupported){
        if(!this.investigationAuthenticated||!this.investigationVerified)throw Error('Verify the target full public key before updating');
        if(password!==this.investigationPassword)throw Error('Disconnect and reconnect before changing the admin password');
        // Each read-only retry must release the USB folder separately so the
        // firmware source can serve the receiver between unanswered polls.
        if(isReadOnly(text))return this.withAdmin(()=>this.retryInvestigation(text,async()=>{
          const reply=await this.withFolderPaused(()=>this.standardReply(text,true));
          if(text==='ota status')this.checkPendingPullReply();
          return reply;
        }));
        return this.withAdmin(()=>this.withFolderPaused(async()=>{
          const pull=/^ota pull [a-f0-9]{8} flash$/i.test(text);
          try{return await this.standardReply(text,true);}
          finally{
            // Catalog discovery and the authenticated pull use small app
            // commands first. Once the pull has been attempted, hand the
            // existing Full firmware its host file stream. The target can
            // retry a manifest request that raced this protocol handoff.
            if(pull&&this.usbFolderSource&&this.serving&&!this.failure){
              clearTimeout(this.advertTimer);
              await this.preserveFolderInbox();
              this.usbFolderAttached=true;
              while(this.radioRunning)await sleep(1);
              await this.txQueue;
              this.radioQueue=[];
            }
          }
        }));
      }
      return this.withAdmin(async()=>{
        if(remaining()<=0)throw exhausted();
        await this.ensureGuardedSession(password,false,{allowReacquire,
          maxIdleDurationMs:bounded?remaining():optionalWrite?optionalReplyTimeoutMs:undefined});
        if(remaining()<=0)throw exhausted();
        if(!readOnly){
          if(!optionalWrite)return this.remoteReply(text);
          const options=this.options;this.options={...options,remoteTimeout:optionalReplyTimeoutMs};
          try{return await this.remoteReply(text,{allowReacquire:false});}finally{this.options=options;}
        }
        maxAttempts=singleAttempt?1:this.authenticated||this.investigationAuthenticated?11:7;
        const options=this.options;
        const timeout=Math.min(options.remoteTimeout??75000,this.investigationReplyTimeout(),20000);
        this.options={...options,remoteTimeout:timeout};
        try{
          for(let attempt=1;attempt<=maxAttempts;attempt++){
            this.assertInvestigationRunning();
            if(this.failure)throw this.failure;
            if(!this.running)throw Error('Companion is disconnected');
            const left=remaining();if(left<=0)throw exhausted();
            this.options.remoteTimeout=Math.min(timeout,left);
            completedAttempts=attempt;
            try{
              const reply=await this.remoteReply(text,{allowReacquire});
              if(remaining()<=0)throw exhausted();
              return reply;
            }
            catch(error){
              errorContext(error,{otaAttempt:attempt,otaMaxAttempts:maxAttempts});
              if(!error?.loraReplyTimeout||this.failure||!this.running||this.investigationCancelled||['USB Companion','USB Repeater'].includes(error.otaEndpoint))throw error;
              if(remaining()<=0)throw exhausted(error);
              if(attempt===maxAttempts){if(error.attempts===undefined)error.attempts=attempt;throw error;}
            }
          }
        }finally{this.options=options;}
      });
    }
    async diagnosticRead(key,password,command,{timeoutMs=5000,canContinue}={}){
      if(!['ver','board'].includes(command))throw Error('Failure diagnostics allow only ver or board');
      if(!Number.isInteger(timeoutMs)||timeoutMs<1||timeoutMs>5000)throw Error('Diagnostic read timeout must be between 1 and 5000 milliseconds');
      if(canContinue!==undefined&&typeof canContinue!=='function')throw Error('Invalid diagnostic continuation guard');
      const allowed=()=>{try{return !canContinue||canContinue()===true;}catch(_){return false;}};
      if(!allowed())throw Error('Failure diagnostics canceled before the USB request');
      this.validate(key);
      const port=this.port,sourceKey=this.sourceKey;
      return this.withAdmin(async()=>{
        if(!allowed())throw Error('Failure diagnostics canceled before the USB request');
        this.assertInvestigationRunning();this.validate(key);
        if(!this.otaSupported||!this.guard||!this.authenticated||this.authenticatedPassword!==password||!this.running||this.failure||!sourceKey||this.sourceKey!==sourceKey||this.port!==port||this.pending||this.investigationAttempt||this.serving||this.seeder||this.radioRunning||this.radioQueue.length||this.usbFolderSource||this.usbFolderAttached)
          throw Error('Failure diagnostics require the existing healthy authenticated target session');
        const cached=this.cachedFailureIdentity(key),field=command==='ver'?'version':'board';
        if(cached?.[field])return this.failureIdentityCache.replies[command];
        const options=this.options,deadline=this.diagnosticDeadline,continuation=this.diagnosticCanContinue;
        this.options={...options,remoteTimeout:timeoutMs,investigationTimeout:timeoutMs,commandTimeout:Math.min(options.commandTimeout??15000,timeoutMs)};
        this.diagnosticDeadline=Date.now()+timeoutMs;this.diagnosticCanContinue=allowed;
        try{return await this.remoteReply(command);}
        finally{this.options=options;this.diagnosticDeadline=deadline;this.diagnosticCanContinue=continuation;}
      });
    }
    async resetRemoteSession(key,password=''){
      this.validate(key);
      if(!this.otaSupported){this.investigationAuthenticated=false;this.investigationVerified=false;return this.verifyPeer(key,password);}
      return this.withAdmin(async()=>{if(this.guard)await this.guardMode(3);this.guard=false;this.authenticated=false;});
    }
    async withOtaAdminBurst(key,password,operation,{wait=false,readTimeoutMs}={}){
      unhex(String(key));this.validate(key);
      if(typeof operation!=='function'||typeof password!=='string'||enc.encode(password).length>15||/[\r\n\0]/.test(password)||typeof wait!=='boolean'||
        readTimeoutMs!==undefined&&(!Number.isFinite(readTimeoutMs)||readTimeoutMs<=0||readTimeoutMs>20000))
        throw Error('Invalid authenticated OTA operation');
      const sourceKey=this.sourceKey,serving=this.serving;
      if(!/^[a-f0-9]{64}$/i.test(sourceKey||''))throw Error('Verify the USB source identity before OTA administration');
      const authorized=()=>{
        this.validate(key);
        if(!this.running||this.failure||this.sourceKey!==sourceKey)throw this.failure||Error('The authenticated USB source changed or disconnected');
        if(serving&&!this.serving)throw Error('Stopped; no further OTA administration was sent');
        if(this.otaSupported){
          if(!this.guard||!this.authenticated||this.authenticatedPassword!==password)throw Error('Verify the target and password before OTA administration');
        }else{
          if(!this.investigationEnabled||!this.investigationAuthenticated||!this.investigationVerified||this.investigationPassword!==password)
            throw Error('Verify the target full public key and password before OTA administration');
          if(!['admin','unknown'].includes(this.investigationPermission))throw Error('OTA administration requires admin access');
        }
      };
      authorized();
      return this.withAdmin(()=>this.withFolderPaused(async()=>{
        if(this.otaSupported)await this.ensureGuardedSession(password);
        authorized();let active=true,commands=Promise.resolve();
        const requests=new Set();
        const invoke=fn=>{
          if(!active)return Promise.reject(Error('This OTA administration burst has finished'));
          let request;
          try{authorized();request=commands.then(()=>{authorized();return fn();});commands=request.catch(()=>{});}catch(error){return Promise.reject(error);}
          requests.add(request);request.finally(()=>requests.delete(request)).catch(()=>{});return request;
        };
        const io=Object.freeze({local:text=>invoke(()=>this.localCommandBinary(text)),
          remote:text=>invoke(async()=>{
            const previous=this.options;
            // Limit only harmless RF read replies. USB requests retain their
            // own timeout, and writes retain their normal acknowledgement budget.
            if(readTimeoutMs!==undefined&&isReadOnly(text))this.options={...previous,
              remoteTimeout:Math.min(previous.remoteTimeout??75000,readTimeoutMs)};
            try{return await (this.otaSupported?this.remoteReply(text):this.standardReply(text,true));}
            finally{this.options=previous;}
          })});
        try{return await operation(io);}
        finally{active=false;await Promise.allSettled([...requests]);}
      },wait));
    }
    async closeRadioSession(){
      if(this.serving)throw Error('Stop the transfer before changing the OTA channel');
      return this.withAdmin(async()=>{
        if(this.guard)await this.guardMode(3);
        this.guard=false;this.authenticated=false;
      });
    }
    async probeOtaRadio(){
      if(!this.otaSupported)return false;
      const reply=(await this.localCommand('get ota.direct.radio')).replace(/^>\s*/,'');
      const match=/^ota\.direct\.radio v=1 profile=(radio|radio2)$/.exec(reply);
      if(match){this.otaRadioProfile=match[1]==='radio2'?1:0;this.supportsOtaRadio2=true;return true;}
      if(/^(?:unknown\b|unsupported\b|err(?:or)?\s*:?\s*(?:unknown|unsupported)\b)/i.test(reply)){this.supportsOtaRadio2=false;this.otaRadioProfile=0;return false;}
      throw Error('Cannot confirm the Companion OTA radio selection');
    }
    async selectOtaRadio(profile){
      if(profile!==0&&profile!==1)throw Error('Invalid OTA radio selection');
      if(!this.supportsOtaRadio2){if(profile===0){this.otaRadioProfile=0;return;}throw Error('Update the USB Companion to use temporary radio2 for OTA');}
      if(this.serving||this.guard||this.authenticated)throw Error('Close the OTA session before selecting its radio');
      const name=profile?'radio2':'radio';
      const reply=await this.localCommand('set ota.direct.radio '+name);
      if(reply!=='OK - ota.direct.radio '+name)throw Error('Companion did not confirm OTA '+name+' selection');
      if((await this.localCommand('get ota.direct.radio')).replace(/^>\s*/,'')!=='ota.direct.radio v=1 profile='+name)
        throw Error('Companion OTA radio selection could not be verified');
      this.otaRadioProfile=profile;
    }
    async applyTemporaryRadio(command){
      if(!this.localCliSupported||this.serving||!/^tempradio [\d.,]+$|^set tempradio2 [\d.,]+,rxtx,[\d.,]+$/.test(command)||
          (!this.otaSupported&&!command.startsWith('tempradio ')))
        throw Error('Cannot prepare this Companion temporary radio automatically');
      return this.withAdmin(async()=>{
        // Compatibility sources have a verified USB CLI but no guard API.
        // Their primary channel is checked against the saved tuple by setup
        // and again before every raw-packet transmission.
        if(!this.otaSupported)return this.localCommand(command);
        // Arming locally sends no RF. It prevents shared-inbox eviction while
        // the firmware reserves its OTA context for the temporary window.
        if(!this.guard){await this.guardMode(1,Uint8Array.of(this.peerType));this.guard=true;}
        try{return await this.localCommand(command);}
        finally{await this.guardMode(3);this.guard=false;this.authenticated=false;}
      });
    }
    async setPath(){throw Error('Companion OTA currently supports zero-hop only');}
    requireOtaPacketCapacity(){
      if(this.usbRawFrameMax>=188||this.usbFolderSupported)return;
      const error=Error('The USB Companion accepts only '+this.usbRawFrameMax+'-byte commands; LoRa OTA needs 188 bytes. Update the USB Companion firmware first. The remote device has not been changed.');
      error.sourceUpdateRequired='companion';error.sourcePacketCapacity=true;throw error;
    }
    folderServeWindowMs(info){
      const [,bw,sf,cr]=this.sourceTempRadio?.radio||this.radio;
      const symbol=2**sf/(bw*1000),de=symbol>=.016?1:0;
      const airtime=(this.preamble+4.25+8+Math.max(0,Math.ceil((8*186-4*sf+44)/(4*(sf-2*de))))*cr)*symbol;
      // Four complete legacy block/proof trains cover the largest supported
      // receive flight. Wait for this quiet interval after a host transfer
      // read, rather than interrupting a slow radio burst on a UI poll timer.
      const packets=4*(Math.ceil(info.blockSize/160)+1);
      return Math.max(5000,Math.ceil(packets*(2*airtime+.5)*1000));
    }
    async serve(info,blob,compress,options={}){
      if(this.stopServingOperation)await this.stopServingOperation;
      if(this.serving)throw Error('An OTA package is already being served');
      this.requireOtaPacketCapacity();
      if(this.rawPacketSupport==='unsupported'&&!this.usesUsbFolderFallback){const error=Error('This Companion cannot send raw OTA packets');error.sourceUpdateRequired='companion';throw error;}
      if(!globalThis.LoraOtaCompanionSource)throw Error('Companion seeder is unavailable');
      const t=this.localCliSupported?(this.otaRadioProfile===1
        ?await radioSetup().readTemporary(c=>this.localCommand(c),1)
        :sourceTemp(await this.localCommand('get tempradio'))):
        {radio:await this.savedSourceRadio(),preamble:32};
      this.preamble=t.preamble;this.sourceTempRadio=t;
      if(this.localCliSupported)await this.localCommand('get radio');
      this.sourceSavedRadio=await this.savedSourceRadio();
      await this.checkSourceRadio();
      const migration=options.migration===true;
      if(migration && (!this.otaSupported || this.otaRadioProfile || this.usbRawFrameMax<188 ||
        Math.abs(t.radio[0]-909.95)>=0.001 || t.radio[1]!==500 || t.radio[2]!==5 ||
        t.radio[3]!==5 || t.preamble!==128))
        throw Error('Migration requires the dedicated RAK3401 direct channel');
      this.seeder=migration && options.migrationSource ? options.migrationSource :
        await globalThis.LoraOtaCompanionSource.Source.create(info,this.sourceKey,{compress});
      this.migrationBurst=migration;
      this.serving=true;
      this.folderAdmission=null;
      if(this.usbRawFrameMax<188){
        const Folder=serialFolder()?.CompanionFolderSource;
        if(!this.usbFolderSupported||!Folder)throw Error('The legacy USB folder source is unavailable');
        // Use the firmware's actual node ID so the discovery catalog and the
        // native folder source describe the same physical source.
        this.seeder.seeder=unhex(this.sourceKey).slice(0,4);
        this.usbFolderAttached=false;
        this.usbFolderSource=new Folder(bytes=>this.writer.write(bytes),info,blob,{
          compress,
          transitionTimeout:this.options.folderTransitionTimeout??this.options.folderTransitionTimeoutMs,
          pollDelayMs:this.options.folderPollDelayMs??this.folderServeWindowMs(info),
          bootstrapMs:this.options.folderBootstrapMs??60000,
          onBootstrap:()=>this.options.onFolderBootstrap?.(),
          maxWaitMs:this.options.folderMaxWaitMs,
          onFailure:error=>{this.failure=error;this.pending?.reject(error);this.loginWaiter?.reject(error);},
          onRead:(op,args,status)=>this.options.onFolderRead?.({op,args,status})
        });
        if(options.resume){
          await this.withFolderPaused(async()=>{
            await this.preserveFolderInbox();
            this.usbFolderAttached=true;
          },false);
          return;
        }
      }
      this.advertise();
    }
    async advertise(){
      // Once native folder ownership starts, its firmware advertises the
      // package. A browser timer must never interrupt that byte stream or
      // enqueue a binary app packet while the native source is serving.
      if(!this.serving||this.usbFolderAttached)return;
      try{await this.sendRadio(this.seeder.advert());}catch(e){this.failure=e;}
      if(this.serving&&!this.failure&&!this.usbFolderAttached)
        this.advertTimer=setTimeout(()=>this.advertise(),30000);
    }
    async checkSourceRadio(){
      if(!this.localCliSupported){
        const radio=await this.savedSourceRadio();
        if(!this.sourceTempRadio||radio.some((v,i)=>Math.abs(v-this.sourceTempRadio.radio[i])>0.001))throw Error('Companion saved radio settings changed; OTA sending stopped');
        return;
      }
      const temp=this.otaRadioProfile===1
        ?await radioSetup().readTemporary(c=>this.localCommand(c),1)
        :sourceTemp(await this.localCommand('get tempradio'));
      if(this.otaRadioProfile===1){
        if(temp.state!=='active')throw Error('Companion temporary radio2 is no longer active; OTA sending stopped');
        const primary=String(await this.localCommand('get tempradio')).trim().replace(/^>\s*/,'');
        if(!/^(?:off|inactive|TempRadio inactive)$/i.test(primary))throw Error('Companion primary temporary radio changed while OTA uses radio2');
      }
      await this.localCommand('get radio');
      const equal=(a,b)=>a.length===b.length&&a.every((v,i)=>Number.isFinite(v)&&Math.abs(v-b[i])<=0.001);
      if(!this.sourceTempRadio||!equal(temp.radio,this.sourceTempRadio.radio)||
          temp.preamble!==this.sourceTempRadio.preamble||!equal(this.radio,this.sourceSavedRadio)||
          (!this.otaSupported&&!this.usesUsbFolderFallback&&!equal(this.radio,temp.radio)))
        throw Error('Companion radio or temporary profile changed; OTA sending stopped');
    }
    async pumpRadio(){if(this.radioRunning)return;this.radioRunning=true;try{while(this.serving&&this.radioQueue.length){
        const packet=this.radioQueue.shift();
        // A legacy source bootstraps only ADV/HAVE through the bounded app
        // API. Transfer packets are always assembled by its native folder
        // implementation, never submitted as oversized command 65 frames.
        if(this.usbFolderSource&&(this.usbFolderAttached||packet[2]!==2))continue;
        const requests=await this.seeder.replies(packet);
        for(const r of requests){
          if(!this.serving)break;
          // The legacy receiver explicitly requests its proof after DATA. An
          // unsolicited proof can collide with the next request on a fast link.
          if(this.migrationBurst && packet[2]===6 && r[2]===9)continue;
          await this.sendRadio(r);
        }
      }}catch(e){this.failure=e;}finally{this.radioRunning=false;}}
    sendRadio(raw){
      if(!(raw instanceof Uint8Array)||raw.length<3||raw.length>186||raw[0]!==0x32||raw[1]!==0)throw Error('Invalid zero-hop OTA frame');
      const operation=this.txQueue.then(()=>this.sendRadioOrdered(raw));this.txQueue=operation.catch(()=>{});return operation;
    }
    async sendRadioOrdered(raw){
      if(!this.serving||this.usbFolderAttached)return;
      const delay=this.nextTx-Date.now();if(delay>0)await sleep(delay);if(!this.serving||this.usbFolderAttached)return;
      if(raw.length+2>this.usbRawFrameMax){const error=Error('The OTA packet exceeds the Companion USB command limit. Update the USB Companion firmware first.');error.sourceUpdateRequired='companion';error.sourcePacketCapacity=true;throw error;}
      if(!this.otaSupported)await this.checkSourceRadio();
      if(!this.serving)return;
      try{await this.command(join(Uint8Array.of(65,1),raw),0);}
      catch(error){if(error.companionErrorCode===1){this.rawPacketSupport='unsupported';this.sourceUpdateRequired='companion';error.sourceUpdateRequired='companion';error.message='Companion firmware does not support raw OTA packets';}throw error;}
      this.rawPacketSupport='accepted'; // queued by the Companion, not proof of RF transmission
      const [,bw,sf,cr]=this.sourceTempRadio?.radio||this.radio,symbol=2**sf/(bw*1000),de=symbol>=.016?1:0;
      const airtime=(this.preamble+4.25+8+Math.max(0,Math.ceil((8*raw.length-4*sf+44)/(4*(sf-2*de))))*cr)*symbol;
      this.nextTx=Date.now()+Math.ceil((this.migrationBurst ? Math.max(.080,2*airtime+.015) : Math.max(.25,2*airtime+.1))*1000);
    }
    stopServing(){
      if(this.stopServingOperation)return this.stopServingOperation;
      const run=this.stopServingInner();this.stopServingOperation=run;
      run.finally(()=>{if(this.stopServingOperation===run)this.stopServingOperation=null;}).catch(()=>{});
      return run;
    }
    async stopServingInner(){
      this.serving=false;this.migrationBurst=false;clearTimeout(this.advertTimer);this.radioQueue=[];
      this.usbFolderSource?.interruptWait();
      while(this.radioRunning)await sleep(10);await this.txQueue;
      await this.folderQueue;
      if(this.usbFolderSource?.ownsStream())await this.stopUsbFolder();
      this.usbFolderSource=null;this.usbFolderAttached=false;
      this.folderAdmission=null;
      this.pendingPullTag=null;this.pendingPullReply=null;this.pendingPullMid=null;this.pullTargetAcknowledged=false;
      this.seeder=null;
    }
    async close(){
      // Even an uncertain folder handoff must release the physical port. Do
      // not replay its control write; closing USB ends that firmware session.
      try{await this.stopServing();}catch(_){}
      if(this.running&&!this.failure){
        try{
          await this.closeRadioSession();
          if(this.supportsOtaRadio2&&this.otaRadioProfile!==0)await this.selectOtaRadio(0);
        }catch(_){} // USB teardown also clears the firmware's RAM-only selection.
      }
      this.running=false;if(this.pending){clearTimeout(this.pending.timer);this.pending.reject(Error('Connection closed'));this.pending=null;}
      if(this.reader){try{await this.reader.cancel();}catch(_){}try{await this.readTask;}catch(_){}try{this.reader.releaseLock();}catch(_){}}
      if(this.writer){try{await this.writer.close();}catch(_){}try{this.writer.releaseLock();}catch(_){}}
      if(this.portOpened){try{await this.port.close();this.portOpened=false;}catch(_){}}this.reader=this.writer=null;this.investigationPassword=null;this.authenticatedPassword=null;this.radioProbeAdmission=null;this.sourceKey=null;this.failureIdentityCache=null;
    }
  }
  return {Decoder,CompanionTransport,preservedMessages,preservedSnapshot,clearPreservedMessages,readPreservingInbox};
});
