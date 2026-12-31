#!/usr/bin/env python3
"""Exercise in-place nRF52 browser OTA and safety gates in real Chromium."""
import http.server
import json
import os
from pathlib import Path
import re
import tempfile
import threading
import unittest
from urllib.parse import urlsplit

from test_browser_lora_ota_runtime import BROWSER, ROOT, run_until_complete
from test_browser_lora_ota_routed_runtime import one_replace
from test_browser_lora_ota_delta_runtime import delta_harness


def nrf_harness(*, mismatch=False, no_codec=False):
    harness = delta_harness()
    harness = one_replace(harness,
        "let workerCount=0;const RealWorker=window.Worker;window.Worker=class extends RealWorker{constructor(...args){super(...args);workerCount++}};",
        "let workerCount=0,workerOptions=null;const RealWorker=window.Worker;window.Worker=class extends RealWorker{constructor(...args){super(...args);workerCount++}postMessage(msg,...rest){workerOptions={mode:msg.mode,runtimeStageCeiling:msg.runtimeStageCeiling,runtimeStorage:msg.runtimeStorage};return super.postMessage(msg,...rest)}};")
    harness = one_replace(harness,
        "'OTA hw=board | target:12345678 | maxblk:1024 | '",
        "'OTA hw=board | target:12345678 | maxblk:1024 | bl:apply | '")
    harness = one_replace(harness,
        "(installed?newHash:baseHash)+' | maxblk:1024'",
        "(installed?newHash:" + ("'0000000000000000'" if mismatch else "baseHash") + ")+' | maxblk:1024 | bootloader: apply OK (abi=3 codecs=" + ("0x1" if no_codec else "0x4") + ")'")
    harness = one_replace(harness,
        "if(cmd==='get bootloader.ver')return 'Error: unsupported';",
        "if(cmd==='get bootloader.ver')return '> 0.11.0-OTAFIX2.4.12';")
    harness = one_replace(harness,
        "image.set(enc.encode('EndF'),at);v.setUint32(at+4,at,true);",
        """image.set(enc.encode('EndF'),at);v.setUint32(at+4,at,true);
      const layout=at-24;image.set(enc.encode('mOTALay1'),layout);
      v.setUint8(layout+8,1);v.setUint8(layout+9,0);v.setUint16(layout+10,24,true);
      v.setUint32(layout+12,0x26000,true);v.setUint32(layout+16,0xED000,true);v.setUint32(layout+20,0xED000,true);""")
    harness = one_replace(harness,
        "frames:port.frames,folder,codec,total,served,workerCount,baseHash,newHash,buttons:",
        "frames:port.frames,folder,codec,total,served,workerCount,workerOptions,baseHash,newHash,buttons:")
    if mismatch or no_codec:
        harness = one_replace(harness,
            "el('inspect').click();await wait(()=>!el('transfer').disabled);",
            "el('inspect').click();await wait(()=>el('status').textContent.includes('Error:'));"
            "await report({status:el('status').textContent,workerCount,cmds,folder,transferDisabled:el('transfer').disabled});return;")
    return harness


def sd03_harness(folder=None):
    # Use the UI's import path for a real same-version, browser-signed GP37
    # delta. Only the serial source and its remote replies are simulated.
    harness = nrf_harness()
    harness = one_replace(harness, "const radio='910.525,62.5,7,5,120';", """
  let radio='915.000,187.2,0,0,32';
  const ram='OTA RAM: hybrid=1 abi=1 record=72 arena=65536 spill=24576';
  let appPins='';""")
    harness = one_replace(harness, "hw=board | target:12345678", "hw=RAK_3401 | target:5A340110")
    harness = one_replace(harness, "self body=44 image=100", "self body=712648 image=712704")
    harness = one_replace(harness, "codecs=0x4)", "codecs=0x5 stage=ED000) | est:180K")
    harness = one_replace(harness, "if(cmd==='ver') return installed?'v1.18.0.1':'v1.17.1.9';", """
      if(cmd==='ver')return 'v1.18.0.1';
      if(cmd==='ota resident')return '> resident=s140 loan=off preapp=0 restore=0A058357 MCRFSD37 tiers=3';
      if(cmd==='ota resident apps')return '> '+appPins;
      if(cmd==='ota ram')return ram;
      if(cmd==='ota key list')return el('signer').value.slice(0,16);""")
    harness = one_replace(harness, "new Uint8Array(100), v=new DataView(image.buffer), at=44",
                          "new Uint8Array(696*1024), v=new DataView(image.buffer), at=image.length-56")
    harness = one_replace(harness, "v.setUint8(layout+9,0);", """
      v.setUint8(layout+9,16);
      // Distinct suffixes keep the worker fast on the full 696 KiB images.
      for(let i=0,x=3;i<layout;i++){x=Math.imul(x,1664525)+1013904223;image[i]=x>>>24;}
      image.set(enc.encode('MCRFSD37'),8);""")
    harness = one_replace(harness, "0x12345678,true);image.set(enc.encode('board')",
                          "0x5A340110,true);image.set(enc.encode('RAK_3401')")
    start = harness.index("new DataView(base.buffer).setUint32(at+16")
    end = harness.index("    } catch(e){await report(", start)
    harness = harness[:start] + """
      const delta=await MeshCoreLoraDelta.buildInWorker(base,image,{mode:'in-place',runtimeStorage:'internal',
        runtimeStageCeiling:0xED000,runtimeHybridRam:ram,willSign:true,allowSameVersion:true});
      const key=await crypto.subtle.generateKey('Ed25519',false,['sign','verify']);
      const publicKey=new Uint8Array(await crypto.subtle.exportKey('raw',key.publicKey));
      const info=await MeshCoreMotaPackage.signMota(await MeshCoreMotaPackage.parseMota(delta.blob),
        {publicKey,privateKey:key.privateKey});
      const load=(field,data,name)=>{
        const dt=new DataTransfer();dt.items.add(new File([data],name));el(field).files=dt.files;
      };
      load('file',info.blob,'signed.mota');load('image',image,'new.bin');
      el('signer').value=hex(publicKey);el('key').value=target;
      el('connect').click();await wait(()=>!el('inspect').disabled);
      const goal=hex(new Uint8Array(await crypto.subtle.digest('SHA-256',image))).toUpperCase();
      const other='C'.repeat(64), none='0'.repeat(64);
      async function prepare(mode,first,second){
        appPins='app='+first+' app2='+second;
        const select=el('storage-tier');
        select.value=mode;select.dispatchEvent(new Event('change'));
        if(!el('update').disabled)throw Error('Changing tier retained a previous plan');
        const offset=el('status').textContent.length;
        el('inspect').click();await wait(()=>!el('inspect').disabled);
        return {status:el('status').textContent.slice(offset),estimate:el('storage-estimate').textContent,
          summary:el('update-summary').textContent,update:!el('update').disabled,transfer:!el('transfer').disabled};
      }
      const rejected=await prepare('auto',other,none);
      const auto=await prepare('auto',other,goal);
      const paired=el('resident-files').files.length>0;
      const forced=paired ? await prepare('gp37',other,goal) : await prepare('gp37',goal,none);
      radio='910.525,62.5,7,5,120';
      const lora=paired && await prepare('auto',other,goal);
      await report({rejected,auto,forced,lora,cmds,frames:port.frames,folder,workerCount});
""" + harness[end:]
    if folder is None:
        return harness

    # Optional local replay of the two-image SD03 lab bundle, without any
    # private keys. Read all four pins from the actual loader's marker.
    from base64 import b64encode
    from hashlib import sha256

    def file_data(name):
        encoded = b64encode((folder / name).read_bytes()).decode('ascii')
        return "Uint8Array.from(atob('" + encoded + "'),c=>c.charCodeAt(0))"

    marker = b'MOTAFS01MOTAGP37MOTASD03'
    loader = (folder / 'loader.bin').read_bytes()
    offset = loader.index(marker) + len(marker)
    s140, zephyr, current, goal = [loader[offset+n:offset+n+32].hex() for n in range(0, 128, 32)]
    app = (folder / 'app.bin').read_bytes()
    if current != sha256(app).hexdigest() or goal != sha256((folder / 'app2.bin').read_bytes()).hexdigest():
        raise AssertionError('Application images do not match the SD03 loader')
    board = {0x5A340110: 'RAK_3401', 0x5A009610: 'Heltec_t096',
             0x5A056210: 'GAT562_30S_Mesh_Kit',
             0x5A000210: 'Heltec_tower_v2'}[int.from_bytes(app[-36:-32], 'little')]
    version = '.'.join(str(b) for b in reversed(app[-40:-36]))
    harness = one_replace(harness, "hw=RAK_3401 | target:5A340110",
                          f"hw={board} | target:{app[-36:-32][::-1].hex()}")
    harness = one_replace(harness, "if(cmd==='ver')return 'v1.18.0.1';", f"""
      if(cmd==='ver')return 'v{version}';
      if(cmd==='ota resident pins')return '> s140={s140} zephyr={zephyr}';""")
    start = harness.index('const image=new Uint8Array(')
    end = harness.index('const load=(field,', start)
    harness = harness[:start] + f"""
      baseHash='{app[-48:-40].hex()}';
      const image={file_data('app2.bin')};
      const info=await MeshCoreMotaPackage.parseMota({file_data('delta.mota')}),publicKey=info.signer;
      const files=new DataTransfer();
      files.items.add(new File([{file_data('s140.mota')}],'s140.mota'));
      files.items.add(new File([{file_data('zephyr.mota')}],'zephyr.mota'));
      el('resident-files').files=files.files;
""" + harness[end:]
    return one_replace(harness, "const other='C'.repeat(64)", f"const other='{current}'")


def qspi_harness(*, bad_capacity=False, capacity_changes=False):
    harness = nrf_harness()
    harness = one_replace(harness, "maxblk:1024 | bl:apply |", "maxblk:1024 | bl:QSPI |");
    harness = one_replace(harness, "bootloader: apply OK (abi=3 codecs=0x4)",
                          "bootloader: QSPI apply OK (abi=3 codecs=0x4)")
    harness = one_replace(harness, "v.setUint8(layout+8,1);v.setUint8(layout+9,0);", "v.setUint8(layout+8,1);v.setUint8(layout+9,4);")
    harness = one_replace(harness, 'let workerCount=0,workerOptions=null;', 'let workerCount=0,workerOptions=null,qspiQueries=0;')
    harness = one_replace(harness,
        'runtimeStorage:msg.runtimeStorage};',
        'runtimeStorage:msg.runtimeStorage,runtimeQspiApply:msg.runtimeQspiApply,runtimeStorageBytes:msg.runtimeStorageBytes};')
    size = "'0'" if bad_capacity else "(qspiQueries>=3?'0':'2048')" if capacity_changes else "'2048'"
    harness = one_replace(harness,
        "if(cmd==='get bootloader.ver')return '> 0.11.0-OTAFIX2.4.12';",
        "if(cmd==='ota qspi'){qspiQueries++;return 'QSPI jedec=856015 size='+"+size+"+'K sr1=00 stage=jedec';}\n"
        "      if(cmd==='get bootloader.ver')return '> 0.11.0-OTAFIX2.4.12';")
    if bad_capacity:
        harness = one_replace(harness,
            "el('inspect').click();await wait(()=>!el('transfer').disabled);",
            "el('inspect').click();await wait(()=>el('status').textContent.includes('Error:'));"
            "await report({status:el('status').textContent,workerCount,cmds,folder,qspiQueries,transferDisabled:el('transfer').disabled});return;")
    if capacity_changes:
        harness = one_replace(harness,
            "el('transfer').click();await wait(()=>!el('install').disabled);",
            "el('transfer').click();await wait(()=>el('status').textContent.includes('Error:'));"
            "await report({status:el('status').textContent,workerCount,workerOptions,cmds,folder,qspiQueries,installDisabled:el('install').disabled});return;")
    return harness


def changed_internal_harness(kind):
    """Change live target metadata after the first successful preflight."""
    harness = nrf_harness()
    harness = one_replace(harness, 'let workerCount=0,workerOptions=null;',
                          'let workerCount=0,workerOptions=null,selfQueries=0;')
    original = ("if(cmd==='ota self') return 'self body=44 image=100 base_hash='"
                "+(installed?newHash:baseHash)+' | maxblk:1024 | "
                "bootloader: apply OK (abi=3 codecs=0x4)';")
    if kind == 'invalid_stage':
        tail = "' | maxblk:1024 | bootloader: apply OK (abi=3 codecs=0x4 stage=dead0)'"
        body = '(installed?newHash:baseHash)+' + tail
    elif kind == 'changed_stage':
        tail = "' | maxblk:1024 | bootloader: apply OK (abi=3 codecs=0x4 stage='+(selfQueries>=3?'dead0':'d4000')+')'"
        body = '(installed?newHash:baseHash)+' + tail
    elif kind == 'changed_base':
        tail = "' | maxblk:1024 | bootloader: apply OK (abi=3 codecs=0x4)'"
        body = "(installed?newHash:(selfQueries>=3?'0000000000000000':baseHash))+" + tail
    else:
        raise ValueError(kind)
    harness = one_replace(harness, original,
        "if(cmd==='ota self'){selfQueries++;return 'self body=44 image=100 base_hash='+" + body + ';}')
    if kind == 'invalid_stage':
        harness = one_replace(harness,
            "el('inspect').click();await wait(()=>!el('transfer').disabled);",
            "el('inspect').click();await wait(()=>el('status').textContent.includes('Error:'));"
            "await report({status:el('status').textContent,workerCount,cmds,folder,selfQueries,transferDisabled:el('transfer').disabled});return;")
    else:
        harness = one_replace(harness,
            "el('transfer').click();await wait(()=>!el('install').disabled);",
            "el('transfer').click();await wait(()=>el('status').textContent.includes('Error:'));"
            "await report({status:el('status').textContent,workerCount,cmds,folder,selfQueries,installDisabled:el('install').disabled});return;")
    return harness


def run_harness(harness, timeout=45, *, radio2_preamble=128, compression_mode='native'):
    markdown = (ROOT / 'docs/browser_lora_ota.md').read_text(encoding='utf-8')
    div = re.search(r'<div data-lora-ota>.*?</div>', markdown, re.S).group()
    scripts = re.findall(r'<script src="[^"]+"></script>', markdown)
    # Existing protocol fixtures intentionally do not model forwarding settings.
    # Keep their focus unchanged without changing the production checked default;
    # forwarding-specific scenarios explicitly opt back in before Prepare.
    forwarding_opt_out = ('<script>(()=>{const checkbox=document.querySelector('
        "'[data-lora-ota] [data-role=\"quiet-forwarding\"]');"
        'if(checkbox)checkbox.checked=false;})();</script>')
    # Existing USB protocol models have explicit 128-symbol radio readbacks.
    # Select that custom radio2 value for those fixtures; default-policy tests
    # pass None and exercise the production 368-symbol default unchanged.
    preamble_choice = '' if radio2_preamble is None else (
        '<script>document.querySelector(\'[data-role="radio2-preamble"]\').value='
        + str(int(radio2_preamble)) + ';</script>')
    compression_choice = '' if compression_mode is None else (
        '<script>document.querySelector(\'[data-role="compression"]\').value='
        + json.dumps(compression_mode) + ';localStorage.setItem("meshcore-browser-lora-ota-zopfli-test-v1",\'{"version":1,"result":"manual"}\');</script>')
    page = '<!doctype html><meta charset="utf-8">' + div + forwarding_opt_out + preamble_choice + compression_choice + harness + ''.join(scripts)
    done = threading.Event()
    results, missing_scripts = [], []

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def do_GET(self):
            path = urlsplit(self.path).path
            if path in ('/', '/browser_lora_ota/'):
                body = page.encode('utf-8')
            elif (re.fullmatch(r'/_javascript/lora_ota_[a-z_]+\.js', path) or re.fullmatch(
                    r'/_javascript/vendor/detools-js/[a-z-]+\.js', path) or
                    re.fullmatch(r'/_javascript/vendor/zopfli/(?:libzopfli\.js|zopfli\.wasm)', path) or
                    re.fullmatch(r'/_javascript/otafix_sim/worker\.js', path) or
                    re.fullmatch(r'/_javascript/otafix_sim/build/otafix-2\.4\.(?:3|6|9|11|12)-rak(?:3401|4631)-internal\.wasm', path)):
                body = (ROOT / 'docs' / path.lstrip('/')).read_bytes()
            else:
                if path.startswith('/_javascript/') and path.endswith('.js'):
                    missing_scripts.append(self.path)
                self.send_error(404); return
            self.send_response(200); self.send_header('Content-Length', str(len(body)))
            self.send_header('Content-Type', 'text/html; charset=utf-8' if path.endswith('/') else
                             'application/wasm' if path.endswith('.wasm') else 'application/javascript; charset=utf-8')
            self.end_headers(); self.wfile.write(body)
        def do_POST(self):
            if self.path != '/__result': self.send_error(404); return
            results.append(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
            self.send_response(200); self.send_header('Content-Length', '2'); self.end_headers(); self.wfile.write(b'OK'); done.set()

    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True); thread.start()
    try:
        with tempfile.TemporaryDirectory(prefix='meshcore-lora-nrf-', ignore_cleanup_errors=True) as folder:
            command = [BROWSER, '--headless=new', '--disable-gpu', '--no-first-run',
                       '--user-data-dir='+folder, 'http://127.0.0.1:%d/browser_lora_ota/' % server.server_port]
            if os.name != 'nt' and hasattr(os, 'geteuid') and os.geteuid() == 0: command.insert(1, '--no-sandbox')
            run_until_complete(command, done, timeout=timeout)
    finally:
        server.shutdown(); server.server_close(); thread.join(timeout=5)
    if missing_scripts: raise AssertionError(f'Browser scripts did not load: {missing_scripts}')
    if len(results) != 1:
        raise AssertionError(f'Expected one browser result; received {len(results)}: {repr(results)[:2000]}')
    return results[0]


class BrowserLoraOtaNrfRuntimeTest(unittest.TestCase):
    def setUp(self):
        if not BROWSER:
            if os.environ.get('MESHCORE_REQUIRE_OTA_BROWSER') == '1':
                self.fail('A Chromium-family browser is required')
            self.skipTest('Chromium-family browser unavailable')

    def test_sd06_previews_then_rechecks_defrag_before_any_transfer(self):
        harness = sd03_harness().replace('RAK_3401', 'RAK4631').replace('5A340110', '5A463120')
        harness = one_replace(harness, 'restore=0A058357 MCRFSD37 tiers=3',
                              'lowram=0 restore=local MCRFSD37 MCRFPK06')
        harness = one_replace(harness, "enc.encode('MCRFSD37')", "enc.encode('MCRFSD37 MCRFPK06')")
        self.check_defrag(harness)

    def test_internal_hybrid_defrag_without_a_resident_loader(self):
        harness = sd03_harness().replace('RAK_3401', 'board').replace('5A340110', '12345678')
        harness = one_replace(harness, "image.set(enc.encode('MCRFSD37'),8);", "")
        for build in (False, True):
            with self.subTest(browser_built=build):
                result = self.check_defrag(harness, build=build)
                self.assertNotIn('remote ota resident', result['cmds'])
                if build:
                    self.assertGreaterEqual(result['preview'].count('remote ota defrag'), 2)

    def check_defrag(self, harness, *, build=False):
        harness = one_replace(harness, "if(cmd==='ver')return 'v1.18.0.1';",
                              "if(cmd==='ver')return 'v1.18.0.0';")
        harness = one_replace(harness, "if(cmd==='ota ram')return ram;", """
      if(cmd==='ota ram')return ram.replace('24576','16384');
      if(cmd==='ota defrag')return 'defrag spill=16384 after=28672';
      if(cmd==='ota defrag apply 28672')return 'OK defrag spill=16384 after=28672';""")
        # Make a signed delta between 172 and 184 KiB, including headers.
        harness = one_replace(harness, 'base[0]=42;', """
      new DataView(base.buffer).setUint32(at+16,0x01120000,true);
      for(let i=32,x=17;i<175*1024;i++){x=Math.imul(x,1664525)+1013904223;base[i]=x>>>24;}""")
        if build:
            harness = one_replace(harness, "load('file',info.blob,'signed.mota');load('image',image,'new.bin');",
                                  "load('file',image,'new.bin');load('base',base,'installed.bin');")
            harness = one_replace(harness, "el('signer').value=hex(publicKey);", "")
        start = harness.index("      const rejected=await prepare(")
        end = harness.index("    } catch(e){await report(", start)
        harness = harness[:start] + """
      const plan=await prepare('auto',other,goal),preview=cmds.slice();
      if(plan.update){
        el('update').click();
        await wait(()=>el('status').textContent.includes('Error:'));
      }
      await report({plan,preview,cmds,folder,status:el('status').textContent});
""" + harness[end:]
        result = run_harness(harness)
        self.assertNotIn('error', result, result)
        self.assertIn('172 to 184 KiB', result['plan']['summary'], result['plan'])
        self.assertTrue(result['plan']['update'])
        self.assertFalse(result['plan']['transfer'])
        self.assertIn('remote ota defrag', result['preview'])
        self.assertNotIn('remote ota defrag apply 28672', result['preview'])
        self.assertEqual(result['cmds'].count('remote ota defrag apply 28672'), 1)
        self.assertIn('did not confirm the reclaimed space', result['status'])
        self.assertFalse(result['folder'] or any(c.startswith('remote ota pull ') for c in result['cmds']))
        return result

    def test_sd05_estimates_local_restore_without_changing_radio_during_prepare(self):
        harness=one_replace(sd03_harness(),'restore=0A058357 MCRFSD37 tiers=3',
                            'lowram=0 restore=local MCRFSD37 MCRFPK05')
        harness=one_replace(harness,"enc.encode('MCRFSD37')","enc.encode('MCRFSD37 MCRFPK05')")
        harness=one_replace(harness,"await prepare('gp37',goal,none)","await prepare('packed',goal,none)")
        result=run_harness(harness)
        self.check_sd03_reads(result,3)
        self.assertIn('Selected - Keep the current stack',result['auto']['estimate'])
        self.assertIn('Selected - Compress S140 locally (248 KiB)',result['forced']['estimate'])
        self.assertNotIn('Use Zephyr',result['auto']['estimate'])
        self.assertTrue(result['forced']['update'])
        self.assertFalse(result['forced']['transfer'])

    def test_sd03_signed_same_version_preflight_and_gfsk_override_are_read_only(self):
        result = run_harness(sd03_harness())
        self.check_sd03_reads(result, 3)
        auto, forced = result['auto'], result['forced']
        self.assertTrue(auto['update'] and auto['transfer'], auto)
        self.assertIn('Selected - Keep the current stack (180 KiB)', auto['estimate'])
        self.assertIn('Use Zephyr (276 KiB)', auto['estimate'])
        self.assertIn('GFSK', auto['estimate'])
        # A full-loan override bypasses the GFSK preference, but the operator
        # must still provide a matching signed recovery package.
        self.assertFalse(forced['update'] or forced['transfer'])
        self.assertIn('Matching S140 return package required', forced['status'])
        self.assertEqual(result['workerCount'], 1)

        # Set MESHCORE_SD03_FIXTURE to a paired 696 KiB lab build with a
        # 181-276 KiB signed delta and both resident files to verify all modes.
        if folder := os.getenv('MESHCORE_SD03_FIXTURE'):
            result = run_harness(sd03_harness(Path(folder)))
            self.check_sd03_reads(result, 4)
            self.assertIn('Selected - Use Zephyr (276 KiB)', result['auto']['estimate'])
            for mode in ('forced', 'lora'):
                self.assertIn('Selected - Borrow all S140 pages (328 KiB)', result[mode]['estimate'])
            for mode in ('auto', 'forced', 'lora'):
                self.assertTrue(result[mode]['update'])
                self.assertFalse(result[mode]['transfer'])
                self.assertIn('S140 recovery', result[mode]['summary'])

    def check_sd03_reads(self, result, attempts):
        self.assertNotIn('error', result, result)
        rejected = result['rejected']
        self.assertIn('pinned', rejected['status'])
        self.assertFalse(rejected['update'] or rejected['transfer'])
        self.assertFalse(result['frames'] or result['folder'])
        self.assertFalse(any(re.match(r'local (?:ota folder (?:on|off)|set |tempradio )', cmd)
                             for cmd in result['cmds']))
        remote = [cmd[7:] for cmd in result['cmds'] if cmd.startswith('remote ')]
        self.assertEqual(remote.count('ota resident apps'), attempts)
        self.assertEqual(remote.count('ota key list'), attempts - 1)
        self.assertTrue(set(remote) <= {'ver', 'ota status', 'ota self', 'ota resident',
                        'ota resident apps', 'ota resident pins', 'ota config', 'ota ram', 'ota key list',
                        'ota installhash', 'get tempradio'}, remote)

    def test_in_place_delta_with_legacy_stage_fallback(self):
        result = run_harness(nrf_harness())
        self.assertNotIn('error', result, result)
        self.assertNotIn('Error:', result['status'])
        self.assertIn('Transfer complete.', result['status'])
        self.assertIn('Installed and verified: board', result['status'])
        self.assertEqual(result['journal']['phase'], 'installed')
        self.assertEqual(result['journal']['bodyHash'], result['newHash'])
        self.assertEqual(result['codec'], 2)
        self.assertEqual(result['served'][64], 2)
        self.assertEqual(bytes(result['served'][97:105]).hex(), result['baseHash'])
        self.assertEqual(result['total'], len(result['served']))
        self.assertEqual(result['workerCount'], 1)
        self.assertEqual(result['workerOptions'], {'mode':'in-place', 'runtimeStageCeiling':0xD4000, 'runtimeStorage':'internal'})
        # ota self reports the bootloader's live ABI and supported codecs;
        # the negative capability test below verifies those are enforced.
        self.assertGreaterEqual(result['cmds'].count('remote ota self'), 2)
        self.assertEqual(sum(bool(re.fullmatch(r'remote ota installhash [0-9a-f]{64}', c)) for c in result['cmds']), 1)
        self.assertNotIn('remote ota install', result['cmds'])
        self.assertFalse(result['folder'])

    def test_wrong_running_hash_blocks_worker_and_transfer(self):
        result = run_harness(nrf_harness(mismatch=True))
        self.assertNotIn('error', result, result)
        self.assertIn('does not exactly match the target', result['status'])
        self.assertEqual(result['workerCount'], 0)
        self.assertTrue(result['transferDisabled'])
        self.assertFalse(result['folder'])
        self.assertFalse(any(c.startswith('remote ota pull ') for c in result['cmds']))
        self.assertFalse(any(c.startswith('remote ota installhash ') or c == 'remote ota install' for c in result['cmds']))

    def test_missing_in_place_capability_blocks_worker_and_transfer(self):
        result = run_harness(nrf_harness(no_codec=True))
        self.assertNotIn('error', result, result)
        self.assertIn('in-place', result['status'])
        self.assertEqual(result['workerCount'], 0)
        self.assertTrue(result['transferDisabled'])
        self.assertFalse(result['folder'])
        self.assertFalse(any(c.startswith('remote ota pull ') for c in result['cmds']))
        self.assertFalse(any(c.startswith('remote ota installhash ') or c == 'remote ota install' for c in result['cmds']))

    def test_unsupported_internal_stage_blocks_generation(self):
        result = run_harness(changed_internal_harness('invalid_stage'))
        self.assertNotIn('error', result, result)
        self.assertIn('Unsupported nRF52 staging ceiling', result['status'])
        self.assertEqual(result['workerCount'], 0)
        self.assertTrue(result['transferDisabled'])
        self.assertFalse(result['folder'])
        self.assertFalse(any(c.startswith('remote ota pull ') for c in result['cmds']))

    def test_internal_stage_change_blocks_transfer_after_generation(self):
        result = run_harness(changed_internal_harness('changed_stage'))
        self.assertNotIn('error', result, result)
        self.assertIn('Unsupported nRF52 staging ceiling', result['status'])
        self.assertEqual(result['workerCount'], 1)
        self.assertGreaterEqual(result['selfQueries'], 3)
        self.assertTrue(result['installDisabled'])
        self.assertFalse(result['folder'])
        self.assertFalse(any(c.startswith('remote ota pull ') for c in result['cmds']))

    def test_changed_base_blocks_transfer_after_generation(self):
        result = run_harness(changed_internal_harness('changed_base'))
        self.assertNotIn('error', result, result)
        self.assertIn('does not match the exact installed firmware', result['status'])
        self.assertEqual(result['workerCount'], 1)
        self.assertGreaterEqual(result['selfQueries'], 3)
        self.assertTrue(result['installDisabled'])
        self.assertFalse(result['folder'])
        self.assertFalse(any(c.startswith('remote ota pull ') for c in result['cmds']))

    def test_qspi_in_place_delta_through_browser(self):
        result = run_harness(qspi_harness())
        self.assertNotIn('error', result, result)
        self.assertNotIn('Error:', result['status'])
        self.assertIn('Transfer complete.', result['status'])
        self.assertIn('Installed and verified: board', result['status'])
        self.assertEqual(result['codec'], 2)
        self.assertEqual(result['served'][64], 2)
        self.assertEqual(result['workerCount'], 1)
        self.assertEqual(result['workerOptions'], {'mode':'in-place', 'runtimeStorage':'qspi',
                                                  'runtimeQspiApply':True, 'runtimeStorageBytes':2048*1024})
        self.assertGreaterEqual(result['cmds'].count('remote ota qspi'), 3)
        self.assertEqual(sum(bool(re.fullmatch(r'remote ota installhash [0-9a-f]{64}', c)) for c in result['cmds']), 1)
        self.assertNotIn('remote ota install', result['cmds'])
        self.assertFalse(result['folder'])

    def test_qspi_unknown_capacity_blocks_generation_and_sending(self):
        result = run_harness(qspi_harness(bad_capacity=True))
        self.assertNotIn('error', result, result)
        self.assertIn('QSPI capacity is unavailable', result['status'])
        self.assertEqual(result['workerCount'], 0)
        self.assertTrue(result['transferDisabled'])
        self.assertFalse(result['folder'])
        self.assertFalse(any(c.startswith('remote ota pull ') for c in result['cmds']))

    def test_qspi_capacity_change_blocks_sending_after_generation(self):
        result = run_harness(qspi_harness(capacity_changes=True))
        self.assertNotIn('error', result, result)
        self.assertIn('QSPI capacity is unavailable', result['status'])
        self.assertEqual(result['workerCount'], 1)
        self.assertGreaterEqual(result['qspiQueries'], 3)
        self.assertTrue(result['installDisabled'])
        self.assertFalse(result['folder'])
        self.assertFalse(any(c.startswith('remote ota pull ') for c in result['cmds']))
        self.assertFalse(any(c.startswith('remote ota installhash ') or c == 'remote ota install' for c in result['cmds']))


if __name__ == '__main__': unittest.main()
