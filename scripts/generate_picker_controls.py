#!/usr/bin/env python3
"""Generate release-bound picker controls from qualified manifests and resolved PIO config.

Resolve PlatformIO configuration separately, with no other PIO process running:
  pio project config --json-output > /tmp/pio-config.json
"""
import argparse
import json
import re
from pathlib import Path

from package_esp32_partition_migration import BOARDS
from package_cascade_release import embedded_bootloader_variant, nrf52_sensor_profile
from station_g3_profiles import runtime_metadata as station_g3_metadata
from optional_display_profiles import runtime_metadata as display_metadata
from consolidated_profiles import runtime_metadata as consolidation_metadata
from consolidated_profiles import SPECS as CONSOLIDATION_SPECS, proven as consolidation_proven

ROOT = Path(__file__).resolve().parents[1]


def has_rxps_control(defines):
    if defines.get('RADIO_CLASS') == 'UniversalLoRaRadio':
        # The fitted chip decides at runtime; retain the SX1262 control in
        # shared firmware instead of hiding it because the class name changed.
        return defines.get('MESH_RADIO_AUTO_FAMILY') == '1' and defines.get('USE_SX1262') == '1'
    return 'SX126' in defines.get('RADIO_CLASS', '')


def partition_migrations():
    """Use the packager's exact board/role lookup, not guessed ZIP slugs."""
    result = {}
    for package, spec in BOARDS.items():
        target = spec['target']
        if target in result:
            raise ValueError('Ambiguous partition migration target: ' + target)
        result[target] = package
    return result


def capacity_note(reductions, defines):
    notes = []
    for reduction in reductions:
        if reduction == 'Cardputer Full: USB plus selected WiFi or Bluetooth; 256 offline frames normally, 128 during mOTA':
            notes.append('USB remains available. Select WiFi or Bluetooth with set companion.transport wifi|ble, then reboot. '
                         'Full retains 350 contacts, 40 channels and 256 queued messages; 128 queue slots remain while mOTA borrows storage. '
                         'Sync unread messages before starting mOTA if more than 128 are pending.')
            continue
        if reduction == 'display.canvas limited to 320x320 internal pixels, scaled to the 480x480 panel; 350 contacts, 512 queued frames and all Full transports retained':
            notes.append('Display renders at 320x320 and scales to the 480x480 panel to preserve internal RAM. All Full transports, 350 contacts, 512 queued messages and full-length message previews are retained.')
            continue
        contacts = re.fullmatch(r'companion.capacity limited to (\d+) contacts for runtime RAM; (\d+) queued frames and all Full transports retained', reduction)
        compact = re.fullmatch(r'companion.capacity limited to (\d+) contacts, (\d+) channels, and (\d+) queued frames by measured internal DRAM', reduction)
        queue = re.fullmatch(r'nRF52 Full: (\d+) offline frames normally; (\d+) while mOTA borrows queue storage', reduction)
        guarded = re.fullmatch(r'Companion Full: (\d+) offline frames normally; (\d+) while mOTA borrows queue storage; preserve unread on admission', reduction)
        paper = re.fullmatch(r'Wireless Paper Full: (\d+) contacts; (\d+) offline frames normally, (\d+) while mOTA borrows queue storage', reduction)
        neighbors = re.match(r'mesh.neighbors limited to (\d+)\b', reduction)
        rules = re.match(r'mesh.flood_rules limited to (\d+)\b', reduction)
        terminal = re.fullmatch(r'web.terminal initial scrollback (\d+) bytes; grows up to (\d+) bytes when memory permits', reduction)
        if contacts:
            count, frames = contacts.groups()
            notes.append(f'Full Companion capacity: {count} contacts and {frames} queued messages; all Full transports are retained. '
                         f'Export contacts before updating if you have more than {count}; entries beyond this limit may be unavailable or omitted by a later save.')
        elif compact:
            count, channels, frames = compact.groups()
            notes.append(f'Full Companion capacity: {count} contacts, {channels} channels and {frames} queued messages. '
                         'Export contacts and channels before updating if they exceed these limits; extra entries may be unavailable or omitted by a later save.')
        elif guarded:
            normal, borrowed = guarded.groups()
            notes.append(f'Full Companion queue: {normal} offline messages normally; {borrowed} while mOTA borrows storage. '
                         f'mOTA and temporary-radio setup are refused if more than {borrowed} messages are pending; sync messages with an app first. '
                         'New messages during mOTA can overflow the smaller queue. '
                         f'All {normal} slots return when mOTA stops and any temporary-radio window ends.')
        elif queue or paper:
            if paper:
                count, normal, borrowed = paper.groups()
                channels = defines.get('MAX_GROUP_CHANNELS', '')
                capacity = f'{count} contacts'
                if re.fullmatch(r'\d+', channels):
                    capacity += f' and {channels} channels'
                notes.append(f'Wireless Paper Full capacity: {capacity}.')
            else:
                normal, borrowed = queue.groups()
            notes.append(f'Full Companion queue: {normal} offline messages normally; {borrowed} while mOTA borrows queue storage. '
                         f'Sync unread messages with a Companion app before starting mOTA if more than {borrowed} are pending. '
                         'New messages during mOTA can overflow the smaller queue. '
                         f'All {normal} slots return when mOTA stops and any temporary-radio window ends.')
        elif terminal:
            initial, maximum = terminal.groups()
            notes.append(f'Browser terminal starts with {initial} bytes of scrollback and can grow to {maximum} bytes when memory permits; unread output can wrap sooner when growth is denied.')
        elif neighbors:
            notes.append(f'Neighbor table: {neighbors[1]} entries.')
        elif rules:
            notes.append(f'Flood rules: {rules[1]} entries; the complete rule engine is retained.')
        elif reduction.startswith(('companion.capacity', 'nRF52 Full:', 'Companion Full:', 'Wireless Paper Full:', 'mesh.neighbors', 'mesh.flood_rules', 'web.terminal', 'display.canvas')):
            raise ValueError('Unrecognized capacity reduction: ' + reduction)
    return ' '.join(notes)


def runtime_metadata(manifest, mqtt, release_source=None):
    """Keep picker choices tied to capabilities proven in this exact image."""
    capabilities = set(manifest['capabilities'])
    verified = {check['capability'] for check in manifest.get('verification', [])
                if check.get('present') is True}
    packaged = {check['capability'] for check in manifest.get('verification', [])
                if check.get('present') is True and check.get('source') == 'packaged application'}
    if 'ota.update.lora' in capabilities and 'lora' in manifest.get('ota_update_methods', []):
        ota_role = 'lora-receiver'
    elif 'companion.mota_sender' in verified:
        ota_role = 'lora-source'
    else:
        ota_role = 'none'
    result = {'otaRole': ota_role}
    sensor_profile = nrf52_sensor_profile(manifest)
    if sensor_profile:
        source = manifest.get('source_commit', release_source)
        if not isinstance(source, str) or not re.fullmatch(r'[0-9a-f]{40}', source):
            raise ValueError('Sensor profiles require an exact source commit: ' + manifest['target'])
        result.update(sensorProfile=sensor_profile, sensorProfileSource=source)
    # Older releases have the same Room target name but no Ethernet worker.
    # Require the enable, disable and shared-slot checks in the shipped app.
    room_ethernet = {'room.ethernet.optional', 'room.ethernet.release', 'room.ethernet.storage'}
    if room_ethernet & capabilities:
        source = result.get('sensorProfileSource')
        if (manifest.get('target') != 'RAK_4631_room_server_lora_ota_no_external_sensors'
                or manifest.get('platformio_env') != 'RAK_4631_room_server'
                or not source
                or not room_ethernet <= capabilities & packaged
                or (release_source is not None and source != release_source)):
            raise ValueError('Optional Room Ethernet requires verified RAK4631 application controls')
        result.update(roomEthernet=True, roomEthernetSource=source)
    if (manifest.get('embedded_bootloader') is not None
            or 'bootloader.embedded' in capabilities
            or '-with-bootloader-' in manifest.get('artifact_target', '')):
        embedded_bootloader_variant(manifest)
        source = manifest.get('source_commit', release_source)
        if not isinstance(source, str) or not re.fullmatch(r'[0-9a-f]{40}', source):
            raise ValueError('Embedded bootloader requires an exact source commit: ' + manifest['target'])
        result.update(embeddedBootloader=dict(manifest['embedded_bootloader']),
                      embeddedBootloaderSource=source)
    if {'logging.usb.packets', 'logging.usb.control'} <= packaged:
        result['loggingModes'] = ['none', 'usb', 'wifi', 'both'] if mqtt else ['none', 'usb']
        result['loggingControl'] = 'logging.output' if mqtt else 'usb.logging'
        result['loggingSource'] = manifest.get('source_commit', release_source)
    linked = {check['capability'] for check in manifest.get('verification', [])
              if check.get('present') is True and check.get('source') == 'linked image'
              and check.get('evidence')}
    if 'companion.wm1110.combined' in capabilities:
        spec = next(spec for spec in CONSOLIDATION_SPECS if spec['key'] == 'wm1110CombinedCompanion')
        if (not consolidation_proven(manifest, spec)
                or not {'companion.usb', 'companion.bluetooth'} <= capabilities & linked
                or 'companion.dedicated_usb_logging' in capabilities | verified):
            raise ValueError('WM1110 UART logging requires the exact qualified combined application')
        source = manifest.get('source_commit', release_source)
        if (not isinstance(source, str) or not re.fullmatch(r'[0-9a-f]{40}', source)
                or release_source is not None and source != release_source):
            raise ValueError('WM1110 UART logging requires the exact release source')
        # Its computer-facing CH340C is a UART bridge, not a second nRF CDC.
        result.update(dedicatedUsbLogging=False, dedicatedUsbLoggingSource=source)
    elif 'companion.dedicated_usb_logging' in verified:
        result['dedicatedUsbLogging'] = True
    merged_runtime = any(check.get('capability') == 'bridge.rs232.merged'
                         and check.get('present') is True
                         and check.get('source') == 'packaged application'
                         and check.get('evidence')
                         for check in manifest.get('verification', []))
    if (manifest.get('verified') is True
            and {'bridge.rs232', 'bridge.rs232.merged'} <= capabilities
            and 'bridge.rs232' in linked and merged_runtime):
        source = manifest.get('source_commit', release_source)
        if not isinstance(source, str) or not re.fullmatch(r'[0-9a-f]{40}', source):
            raise ValueError('Merged RS232 requires an exact source commit: ' + manifest['target'])
        result.update(rs232Merged=True, rs232Source=source)
    return result


def generate(stage, config):
    plan = json.loads((stage / 'release-plan.json').read_text())
    envs = {name: dict(options) for name, options in config}
    profiles = {}
    for group in plan['groups']:
        for manifest in json.loads((stage / group['key'] / 'TARGET-MANIFEST.json').read_text()):
            if not manifest.get('verified'):
                raise ValueError('Unqualified target: ' + manifest['target'])
            env = envs['env:' + manifest['platformio_env']]
            flags = env.get('build_flags', [])
            defines = {}
            for flag in flags:
                undefine = re.match(r'-U\s*(\w+)$', flag.strip())
                if undefine:
                    defines.pop(undefine[1], None)
                match = re.match(r'-D\s*([\w]+)(?:=(.*))?$', flag.strip())
                if match:
                    defines[match[1]] = match[2] or '1'
            def enabled(name):
                return name in defines and defines[name] != '0'
            board_source = ''
            for flag in flags:
                match = re.fullmatch(r'-I\s+(variants/[\w.-]+)', flag.strip())
                if match:
                    for file in sorted((ROOT / match[1]).glob('*')):
                        if file.suffix in {'.h', '.cpp'}:
                            board_source += file.read_text(errors='replace')
            caps = set(manifest['capabilities'])
            controls = {
                'platform': manifest['platform'],
                'gps': enabled('ENV_INCLUDE_GPS'),
                'display': defines.get('DISPLAY_CLASS', 'NullDisplayDriver') != 'NullDisplayDriver',
                'rxgain': enabled('SX126X_RX_BOOSTED_GAIN') or enabled('LR1110_RX_BOOSTED_GAIN'),
                'rxps': has_rxps_control(defines),
                'femRx': bool(re.search(r'bool\s+\w*(?:::)?setLoRaFemLnaEnabled\s*\(', board_source)),
                'femTx': bool(re.search(r'bool\s+\w*(?:::)?setLoRaFemPaGainEnabled\s*\(', board_source)),
                'webconfig': 'web.webconfig' in caps,
                'mqtt': enabled('WITH_MQTT_BRIDGE'),
                'rs232': enabled('WITH_RS232_BRIDGE'),
                # Expanded ESP32 Full observer builds add ESP-NOW at build
                # time, so it is recorded in the qualified manifest instead
                # of the base PlatformIO environment's static flags.
                'espnowBridge': enabled('WITH_ESPNOW_BRIDGE') or 'bridge.espnow' in caps,
                'primaryEspnow': enabled('MESH_PRIMARY_ESPNOW'),
                'snmp': enabled('WITH_SNMP'),
                'updateMethods': manifest.get('ota_update_methods', []),
            }
            controls.update(runtime_metadata(manifest, controls['mqtt'], plan['source']))
            controls.update(station_g3_metadata(manifest, defines, plan['source']))
            controls.update(display_metadata(manifest, defines, plan['source'], env.get('board')))
            controls.update(consolidation_metadata(manifest, env, plan['source']))
            if manifest.get('ota_update_requirements'):
                controls['updateRequirements'] = manifest['ota_update_requirements']
            note = capacity_note(manifest.get('reductions', []), defines)
            if manifest.get('nrf52_upgrade_note'):
                note = ' '.join(filter(None, [manifest['nrf52_upgrade_note'], note]))
            if note:
                source = manifest.get('source_commit', plan['source'])
                if not isinstance(source, str) or not re.fullmatch(r'[0-9a-f]{40}', source):
                    raise ValueError('Capacity notes require an exact source commit: ' + manifest['target'])
                controls['memoryNote'] = note
                controls['memorySource'] = source
            for name in manifest['files']:
                if not name.endswith(('.bin', '.uf2', '.zip', '.hex')):
                    continue
                # Match parseFirmwareAsset's target extraction, including the
                # separate -ota- marker and firmware's unchanged source tag.
                target = re.split(r'-(?:ota-)?v\d+\.', name, maxsplit=1)[0]
                if target in profiles and profiles[target] != controls:
                    raise ValueError('Conflicting target metadata: ' + target)
                profiles[target] = controls
    family = next(g['tag'] for g in plan['groups'] if g['key'] == 'companion')
    return {'familyTag': family, 'source': plan['source'], 'profiles': profiles,
            'partitionMigrations': partition_migrations()}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', type=Path, required=True)
    parser.add_argument('--pio-config', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=ROOT / 'docs/_data/firmware_controls.json')
    args = parser.parse_args()
    result = generate(args.stage, json.loads(args.pio_config.read_text()))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2, sort_keys=True) + '\n')
    print(f"Wrote controls for {len(result['profiles'])} qualified profiles")
