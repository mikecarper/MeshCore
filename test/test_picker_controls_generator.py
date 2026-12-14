import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
SPEC = importlib.util.spec_from_file_location('picker_controls', ROOT / 'scripts/generate_picker_controls.py')
GENERATOR = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(GENERATOR)


class PickerControlsTests(unittest.TestCase):
    def test_room_ethernet_requires_both_controls_and_storage_proof(self):
        source = 'a' * 40
        controls = ['room.ethernet.optional', 'room.ethernet.release', 'room.ethernet.storage']
        manifest = dict(target='RAK_4631_room_server_lora_ota_no_external_sensors',
                        platformio_env='RAK_4631_room_server', platform='NRF52_PLATFORM',
                        verified=True, source_commit=source, ota_update_verified=True,
                        ota_update_methods=['lora'], capabilities=['ota.update.lora', 'sensor.profile.full'],
                        verification=[dict(capability='ota.update.lora', present=True, source='linked image')])
        self.assertNotIn('roomEthernet', GENERATOR.runtime_metadata(manifest, False, source))
        manifest['capabilities'] += controls
        manifest['verification'] += [dict(capability=key, present=True, source='packaged application')
                                     for key in controls]
        result = GENERATOR.runtime_metadata(manifest, False, source)
        self.assertTrue(result['roomEthernet'])
        self.assertEqual(result['roomEthernetSource'], source)
        for changes in [dict(source_commit='b' * 40), dict(platformio_env='RAK_4631_room_server_ethernet'),
                        dict(verification=manifest['verification'][:-1]),
                        dict(capabilities=manifest['capabilities'][:-1])]:
            with self.subTest(changes=changes), self.assertRaisesRegex(ValueError, 'Optional Room Ethernet'):
                GENERATOR.runtime_metadata({**manifest, **changes}, False, source)

    def test_wm1110_single_uart_logging_is_explicit_and_release_bound(self):
        from copy import deepcopy
        source = 'a' * 40
        marker = 'meshcore.capability.companion.wm1110.combined.v1'
        manifest = dict(target='wio_wm1110_companion_radio_full', platform='NRF52_PLATFORM',
                        verified=True, source_commit=source,
                        capabilities=['companion.wm1110.combined', 'companion.usb', 'companion.bluetooth'],
                        verification=[dict(capability='companion.wm1110.combined', present=True,
                                           source='packaged application', evidence=marker),
                                      *[dict(capability=cap, present=True, source='linked image',
                                             evidence='linked transport')
                                        for cap in ('companion.usb', 'companion.bluetooth')]])
        self.assertEqual(GENERATOR.runtime_metadata(manifest, False, source), dict(
            otaRole='none', dedicatedUsbLogging=False, dedicatedUsbLoggingSource=source))
        for changes in (dict(target='other_companion_radio_full'), dict(platform='ESP32_PLATFORM'),
                        dict(verified=False), dict(verification=[]), dict(source_commit='b' * 40),
                        dict(source_commit='bad-source'),
                        dict(capabilities=manifest['capabilities'] + ['companion.dedicated_usb_logging'])):
            with self.subTest(changes=changes), self.assertRaisesRegex(ValueError, 'WM1110'):
                GENERATOR.runtime_metadata({**manifest, **changes}, False, source)
        for index in range(len(manifest['verification'])):
            for changes in (dict(present=False), dict(source='config'), dict(evidence='')):
                invalid = deepcopy(manifest)
                invalid['verification'][index].update(changes)
                with self.subTest(index=index, changes=changes), self.assertRaisesRegex(ValueError, 'WM1110'):
                    GENERATOR.runtime_metadata(invalid, False, source)
        unknown = dict(target='wio_wm1110_companion_radio_full', platform='NRF52_PLATFORM',
                       verified=True, capabilities=[], verification=[])
        self.assertNotIn('dedicatedUsbLogging', GENERATOR.runtime_metadata(unknown, False, source))

    def test_cardputer_full_explains_wireless_selection_and_shared_queue(self):
        note = GENERATOR.capacity_note([
            'Cardputer Full: USB plus selected WiFi or Bluetooth; 256 offline frames normally, 128 during mOTA'], {})
        for text in ('USB remains available', 'set companion.transport wifi|ble', 'reboot',
                     '350 contacts', '40 channels', '256 queued messages', '128 queue slots'):
            self.assertIn(text, note)

    def test_shared_radio_keeps_supported_runtime_rxps_control(self):
        shared = dict(RADIO_CLASS='UniversalLoRaRadio', MESH_RADIO_AUTO_FAMILY='1', USE_SX1262='1')
        self.assertTrue(GENERATOR.has_rxps_control(shared))
        for field in ('MESH_RADIO_AUTO_FAMILY', 'USE_SX1262'):
            self.assertFalse(GENERATOR.has_rxps_control({**shared, field: '0'}))
            self.assertFalse(GENERATOR.has_rxps_control({key: value for key, value in shared.items() if key != field}))
        self.assertTrue(GENERATOR.has_rxps_control(dict(RADIO_CLASS='CustomSX1262')))
        self.assertFalse(GENERATOR.has_rxps_control(dict(RADIO_CLASS='CustomSX1276')))

    def test_partition_migrations_follow_the_complete_packager_lookup(self):
        expected = {spec['target']: package
                    for package, spec in GENERATOR.BOARDS.items()}
        self.assertEqual(len(expected), len(GENERATOR.BOARDS))
        self.assertEqual(GENERATOR.partition_migrations(), expected)
        checked_in = json.loads((ROOT / 'docs/_data/firmware_controls.json').read_text())
        self.assertEqual(checked_in['partitionMigrations'], expected)
        self.assertEqual(expected['Station_G2_repeater'], 'station-g2-repeater')
        self.assertEqual(expected['Station_G2_logging_repeater'], 'station-g2-logging-repeater')
        self.assertEqual(expected['nibble_zero_connect_room_server_'], 'nibble-zero-room-server')
        self.assertEqual(expected['Waveshare_S3_LR1121_repeater_observer_mqtt'],
                         'waveshare-s3-lr1121-observer-repeater')
        self.assertEqual(expected['Waveshare_S3_LR1121_room_server_observer_mqtt'],
                         'waveshare-s3-lr1121-observer-room-server')
        # Only observer roles use the enlarged layout. Do not advertise an
        # observer migration package for ordinary fixed-layout firmware.
        for role in ('repeater', 'room_server', 'sensor',
                     'companion_radio_usb', 'companion_radio_ble'):
            self.assertNotIn('Waveshare_S3_LR1121_' + role, expected)

    def test_runtime_metadata_uses_verified_image_capabilities(self):
        source = 'a' * 40
        manifest = dict(source_commit=source,
                        capabilities=['companion.mota_sender', 'logging.usb.packets',
                                      'logging.usb.control', 'companion.dedicated_usb_logging'],
                        ota_update_methods=[], verification=[
                            dict(capability='companion.mota_sender', present=True, source='linked image'),
                            dict(capability='companion.dedicated_usb_logging', present=True, source='linked image'),
                            dict(capability='logging.usb.packets', present=True, source='packaged application'),
                            dict(capability='logging.usb.control', present=True, source='packaged application'),
                        ])
        self.assertEqual(GENERATOR.runtime_metadata(manifest, False), dict(
            otaRole='lora-source', loggingModes=['none', 'usb'],
            loggingControl='usb.logging', loggingSource=source,
            dedicatedUsbLogging=True))
        self.assertEqual(GENERATOR.runtime_metadata(manifest, True)['loggingModes'],
                         ['none', 'usb', 'wifi', 'both'])
        manifest['verification'][-1]['source'] = 'linked image'
        self.assertNotIn('loggingModes', GENERATOR.runtime_metadata(manifest, False))
        manifest['capabilities'].append('ota.update.lora')
        manifest['ota_update_methods'] = ['lora']
        self.assertEqual(GENERATOR.runtime_metadata(manifest, False)['otaRole'], 'lora-receiver')

    def test_sensor_profile_is_qualified_nrf52_receiver_metadata_not_a_filename(self):
        source = 'a' * 40
        manifest = dict(target='RAK_3401_repeater_lora_ota_no_external_sensors',
                        platform='NRF52_PLATFORM', verified=True, ota_update_verified=True,
                        capabilities=['ota.update.lora', 'sensor.profile.full'],
                        ota_update_methods=['lora'], verification=[
                            dict(capability='ota.update.lora', present=True, source='linked image')])
        result = GENERATOR.runtime_metadata(manifest, False, source)
        self.assertEqual(result['sensorProfile'], 'full')
        self.assertEqual(result['sensorProfileSource'], source)
        manifest['capabilities'][-1] = 'sensor.profile.reduced'
        self.assertEqual(GENERATOR.runtime_metadata(manifest, False, source)['sensorProfile'], 'reduced')
        for changes in (dict(platform='ESP32_PLATFORM'), dict(target='RAK_3401_companion_radio_full'),
                        dict(ota_update_verified=False), dict(verification=[]),
                        dict(verification=[dict(capability='ota.update.lora', present=True, source='filename')])):
            with self.subTest(changes=changes), self.assertRaisesRegex(ValueError, 'qualified nRF52'):
                GENERATOR.runtime_metadata({**manifest, **changes}, False, source)
        with self.assertRaisesRegex(ValueError, 'exact source commit'):
            GENERATOR.runtime_metadata(manifest, False, 'aaaaaaaa')
        manifest['capabilities'].append('sensor.profile.full')
        with self.assertRaisesRegex(ValueError, 'ambiguous'):
            GENERATOR.runtime_metadata(manifest, False, source)

    def test_embedded_bootloader_controls_retain_qualified_exact_board_metadata(self):
        from nrf52_embedded_bootloader import MANIFEST_SHA256, load_manifest, select_profile
        source = 'a' * 40
        target = 'RAK_4631_repeater'
        profile, _ = select_profile(load_manifest(), target)
        metadata = dict(release='2.4.12', profile=profile['id'],
                        manifest_sha256=MANIFEST_SHA256,
                        asset_sha256=profile['files']['zip']['sha256'],
                        candidate_sha256='c' * 64, legacy_sha256=None,
                        image_bytes=40960, app_offset=32,
                        activation='ota bootloader update', automatic_delay_seconds=70)
        manifest = dict(target=target,
                        artifact_target=target + '-with-bootloader-2.4.12-full-ota',
                        platform='NRF52_PLATFORM', verified=True, ota_update_verified=True,
                        capabilities=['ota.update.lora', 'sensor.profile.full', 'bootloader.embedded'],
                        ota_update_methods=['lora'], embedded_bootloader=metadata,
                        verification=[dict(capability='ota.update.lora', present=True, source='linked image'),
                                      dict(capability='bootloader.embedded', present=True,
                                           source='packaged application')])
        result = GENERATOR.runtime_metadata(manifest, False, source)
        self.assertEqual(result['embeddedBootloader'], metadata)
        self.assertIsNot(result['embeddedBootloader'], metadata)
        self.assertEqual(result['embeddedBootloaderSource'], source)
        for fault in ('wrong_board', 'wrong_delay', 'no_packaged_proof', 'no_metadata'):
            changed = json.loads(json.dumps(manifest))
            if fault == 'wrong_board':
                changed['embedded_bootloader']['profile'] = 'xiao'
            elif fault == 'wrong_delay':
                changed['embedded_bootloader']['automatic_delay_seconds'] = 1
            elif fault == 'no_packaged_proof':
                changed['verification'].pop()
            else:
                del changed['embedded_bootloader']
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                GENERATOR.runtime_metadata(changed, False, source)

    def test_merged_rs232_requires_qualified_linked_and_packaged_proof(self):
        source = 'a' * 40
        manifest = dict(target='Xiao_nrf52_repeater', source_commit=source, verified=True,
                        capabilities=['bridge.rs232', 'bridge.rs232.merged'],
                        verification=[dict(capability='bridge.rs232', present=True,
                                           source='linked image', evidence='RS232Bridge::begin'),
                                      dict(capability='bridge.rs232.merged', present=True,
                                           source='packaged application', evidence='rs232.enabled')])
        self.assertEqual(GENERATOR.runtime_metadata(manifest, False),
                         dict(otaRole='none', rs232Merged=True, rs232Source=source))
        for fault in ('unverified', 'no_driver', 'no_runtime', 'no_capability',
                      'wrong_driver_source', 'wrong_runtime_source', 'no_evidence', 'not_present'):
            changed = json.loads(json.dumps(manifest))
            if fault == 'unverified':
                changed['verified'] = False
            elif fault == 'no_driver':
                changed['verification'].pop(0)
            elif fault == 'no_runtime':
                changed['verification'].pop()
            elif fault == 'no_capability':
                changed['capabilities'].remove('bridge.rs232.merged')
            elif fault == 'wrong_driver_source':
                changed['verification'][0]['source'] = 'filename'
            elif fault == 'wrong_runtime_source':
                changed['verification'][1]['source'] = 'linked image'
            elif fault == 'no_evidence':
                changed['verification'][1]['evidence'] = ''
            else:
                changed['verification'][1]['present'] = False
            with self.subTest(fault=fault):
                self.assertNotIn('rs232Merged', GENERATOR.runtime_metadata(changed, False))
                self.assertNotIn('rs232Source', GENERATOR.runtime_metadata(changed, False))
        manifest['source_commit'] = 'aaaaaaaa'
        with self.assertRaisesRegex(ValueError, 'exact source commit'):
            GENERATOR.runtime_metadata(manifest, False)

    def test_generates_independent_controls_for_same_identity_sensor_pair(self):
        source = 'a' * 40
        family = 'v1.17.1.7-dev-aaaaaaaa'
        logical = 'RAK_3401_repeater_lora_ota_no_external_sensors'
        manifests = []
        for policy in ('full', 'reduced'):
            manifests.append(dict(target=logical, artifact_target=logical + '-' + policy + '-ota',
                platformio_env='sample', platform='NRF52_PLATFORM', verified=True,
                ota_update_verified=True, capabilities=['sensor.profile.' + policy, 'ota.update.lora'],
                ota_update_methods=['lora'], verification=[dict(capability='ota.update.lora',
                    present=True, source='linked image')], files=[logical + '-' + policy + '-ota-' + family + ext
                    for ext in ('.zip', '.uf2')]))
        with tempfile.TemporaryDirectory() as temporary:
            stage = Path(temporary)
            for group in ('companion', 'lora-ota'):
                (stage / group).mkdir()
            (stage / 'release-plan.json').write_text(json.dumps(dict(source=source, groups=[
                dict(key='companion', tag=family), dict(key='lora-ota', tag='lora-ota-' + family)])))
            (stage / 'companion/TARGET-MANIFEST.json').write_text('[]')
            (stage / 'lora-ota/TARGET-MANIFEST.json').write_text(json.dumps(manifests))
            controls = GENERATOR.generate(stage, [('env:sample', [('build_flags', [])])])
            manifests[0]['nrf52_upgrade_note'] = 'Use ordinary Reduced on protected devices.'
            (stage / 'lora-ota/TARGET-MANIFEST.json').write_text(json.dumps(manifests))
            guided = GENERATOR.generate(stage, [('env:sample', [('build_flags', [])])])['profiles']
            self.assertEqual(guided[logical + '-full']['memoryNote'], manifests[0]['nrf52_upgrade_note'])
            self.assertEqual(guided[logical + '-full']['memorySource'], source)
            self.assertEqual(guided[logical + '-reduced'], controls['profiles'][logical + '-reduced'])
        self.assertEqual(set(controls['profiles']), {logical + '-full', logical + '-reduced'})
        for policy in ('full', 'reduced'):
            profile = controls['profiles'][logical + '-' + policy]
            self.assertEqual(profile['sensorProfile'], policy)
            self.assertEqual(profile['sensorProfileSource'], source)
            self.assertEqual(profile['otaRole'], 'lora-receiver')
            self.assertEqual(profile['updateMethods'], ['lora'])

    def generate(self, reductions, *, source=None, flags=(), verified=True):
        initial = 'a' * 40
        manifest = dict(target='sample_companion_radio_full', platformio_env='sample',
                        platform='ESP32_PLATFORM', verified=verified, capabilities=['profile.full'],
                        reductions=reductions, ota_update_methods=['wifi'],
                        files=['sample_companion_radio_full-v1.17.1.6-dev-' + (source or initial)[:8] + '.bin'])
        if source is not None:
            manifest['source_commit'] = source
        with tempfile.TemporaryDirectory(prefix='meshcore-picker-controls-') as temporary:
            stage = Path(temporary)
            (stage / 'companion').mkdir()
            (stage / 'release-plan.json').write_text(json.dumps(dict(source=initial, groups=[
                dict(key='companion', tag='v1.17.1.6-dev-aaaaaaaa')
            ])))
            (stage / 'companion/TARGET-MANIFEST.json').write_text(json.dumps([manifest]))
            config = [('env:sample', [('build_flags', list(flags))])]
            result = GENERATOR.generate(stage, config)
        self.assertEqual(result['partitionMigrations'], GENERATOR.partition_migrations())
        return result['profiles']['sample_companion_radio_full']

    def test_compiled_capacity_overrides_unreduced_config_and_binds_repair_source(self):
        control = self.generate([
            'companion.capacity limited to 150 contacts for runtime RAM; 256 queued frames and all Full transports retained'
        ], source='b' * 40, flags=['-DMAX_CONTACTS=350'])
        self.assertIn('150 contacts and 256 queued messages', control['memoryNote'])
        self.assertNotIn('350 contacts', control['memoryNote'])
        self.assertEqual(control['memorySource'], 'b' * 40)

    def test_companion_shared_ota_capacity_is_shown(self):
        control = self.generate([
            'companion.capacity limited to 150 contacts for runtime RAM; 256 queued frames and all Full transports retained',
            'Companion Full: 256 offline frames normally; 128 while mOTA borrows queue storage; preserve unread on admission',
        ])
        self.assertIn('150 contacts', control['memoryNote'])
        self.assertIn('128 while mOTA', control['memoryNote'])
        self.assertIn('setup are refused if more than 128 messages', control['memoryNote'])
        self.assertIn('sync messages with an app first', control['memoryNote'])
        self.assertIn('New messages during mOTA can overflow', control['memoryNote'])
        self.assertIn('when mOTA stops and any temporary-radio window ends', control['memoryNote'])

    def test_constrained_terminal_scrollback_note(self):
        control = self.generate([
            'web.terminal initial scrollback 2048 bytes; grows up to 32768 bytes when memory permits'
        ])
        self.assertIn('2048 bytes of scrollback', control['memoryNote'])
        self.assertIn('32768 bytes', control['memoryNote'])
        self.assertIn('unread output can wrap sooner', control['memoryNote'])

    def test_compact_contacts_channels_and_queue_limits(self):
        for channels in (8, 30):
            with self.subTest(channels=channels):
                control = self.generate([
                    f'companion.capacity limited to 100 contacts, {channels} channels, and 16 queued frames by measured internal DRAM'
                ])
                self.assertIn(f'100 contacts, {channels} channels and 16 queued messages', control['memoryNote'])

    def test_borrowed_queue_notes_retain_normal_and_active_capacities(self):
        control = self.generate(['nRF52 Full: 256 offline frames normally; 128 while mOTA borrows queue storage'])
        self.assertIn('256 offline messages normally; 128 while mOTA', control['memoryNote'])
        self.assertIn('All 256 slots return when mOTA stops and any temporary-radio window ends', control['memoryNote'])
        self.assertEqual(control['memorySource'], 'a' * 40)

    def test_paper_includes_declared_channels_after_flag_overrides(self):
        control = self.generate([
            'Wireless Paper Full: 350 contacts; 256 offline frames normally, 128 while mOTA borrows queue storage'
        ], flags=['-DMAX_GROUP_CHANNELS=80', '-UMAX_GROUP_CHANNELS', '-D MAX_GROUP_CHANNELS=40'])
        self.assertIn('350 contacts and 40 channels', control['memoryNote'])
        self.assertIn('256 offline messages normally; 128 while mOTA', control['memoryNote'])

    def test_repeater_table_limits_are_kept_together(self):
        control = self.generate([
            'mesh.neighbors limited to 50 by measured RAM/flash capacity',
            'mesh.flood_rules limited to 16 by measured internal RAM; complete rule engine, color display, GPS, and OTA retained',
        ])
        self.assertIn('Neighbor table: 50 entries', control['memoryNote'])
        self.assertIn('Flood rules: 16 entries', control['memoryNote'])

    def test_other_reductions_do_not_invent_capacity_notes(self):
        control = self.generate(['web.webconfig omitted to preserve the legacy portable ESP32 app slot'])
        self.assertNotIn('memoryNote', control)
        self.assertNotIn('memorySource', control)

    def test_indicator_canvas_tradeoff_preserves_psram_capacities(self):
        control = self.generate([
            'display.canvas limited to 320x320 internal pixels, scaled to the 480x480 panel; 350 contacts, 512 queued frames and all Full transports retained',
        ])
        self.assertIn('320x320', control['memoryNote'])
        self.assertIn('480x480 panel', control['memoryNote'])
        self.assertIn('350 contacts, 512 queued messages', control['memoryNote'])
        self.assertIn('full-length message previews', control['memoryNote'])
        self.assertEqual(control['memorySource'], 'a' * 40)
        with self.assertRaisesRegex(ValueError, 'Unrecognized capacity reduction'):
            self.generate(['display.canvas changed without numeric limits'])

    def test_unknown_capacity_formats_are_not_silently_discarded(self):
        with self.assertRaisesRegex(ValueError, 'Unrecognized capacity reduction'):
            self.generate(['companion.capacity changed without numeric limits'])

    def test_unqualified_or_unbound_notes_are_rejected(self):
        reduction = ['nRF52 Full: 256 offline frames normally; 128 while mOTA borrows queue storage']
        with self.assertRaisesRegex(ValueError, 'Unqualified target'):
            self.generate(reduction, verified=False)
        with self.assertRaisesRegex(ValueError, 'exact source commit'):
            self.generate(reduction, source='abcdef12')


if __name__ == '__main__':
    unittest.main()
