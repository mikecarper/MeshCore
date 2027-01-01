"""Share reviewed CLI reply prefixes in opt-in RAK, Mini and T-Beam builds.

The emitted reply bytes and command behavior are unchanged. Only private build
copies are edited; the project and downloaded libraries remain untouched.
Unknown sources or builds fail closed instead of guessing at replacements.
"""

import hashlib
import importlib.util
from pathlib import Path
import re


SOURCES = {
    'examples/simple_repeater/MyMesh.cpp': (
        '347273a17e036e66906fe3cc88f797f2142b74f8149c3c0666fa7f74c4c0dcf3',
        'b8d52ff0f2b25c3905157d7ccb1652187d2bb4a18ccf435a5e0519569ce011f7'),
    'src/helpers/CommonCLI.cpp': (
        '052592c5bd0c885da05fe47a57ed749656c3f8eb4c857e2de95a2875e1cf85a5',
        'd059ec96f66df1c7311507a86898d44671f9c51f76f0fedf46fa413cd71f40d2'),
    'src/helpers/ota/OtaCli.cpp': (
        '3a33d904f1c7ae3df17815a636bdc45dc630208278af4aaecd17c9f3c17b614f',
        '2ae5dff0092b44a5af4ca11cf24dab99e513cc8918d6ed2d551b5f00a6860d6c'),
    'src/helpers/CLIReplyCopy.cpp': (
        '6225345ea6a331fbff855a384508919b6a1bd870a69acc89dbab33f4418ceb18',
        '78d0b4caa9f90bd2df1b28937040b1f2f0a0f4325ed45eb4d615e69c10dcddc2'),
}

ENABLED = ('(defined(MESH_CLI_SHARE_ERROR_PREFIXES) && MESH_CLI_SHARE_ERROR_PREFIXES && '
           'defined(MESH_CLI_SHARE_REPLY_COPIES) && MESH_CLI_SHARE_REPLY_COPIES)')
CASES = {
    'examples/simple_repeater/MyMesh.cpp': (
        '/* ------------------------------ Config -------------------------------- */',
        (('Err - ', 'MESH_SHARED_ERR', 'copyErrorDash', 149),
         ('OK - ', 'MESH_SHARED_OK', 'copyOkDash', 19),
         ('Error: ', 'MESH_SHARED_ERROR_COLON', 'copyErrorColon', 10),
         ('Error, ', 'MESH_SHARED_ERROR_COMMA', 'copyErrorComma', 3))),
    'src/helpers/CommonCLI.cpp': (
        '// Believe it or not',
        (('Err - ', 'MESH_SHARED_ERR', 'copyErrorDash', 21),
         ('OK - ', 'MESH_SHARED_OK', 'copyOkDash', 13),
         ('Error: ', 'MESH_SHARED_ERROR_COLON', 'copyErrorColon', 4),
         ('Error, ', 'MESH_SHARED_ERROR_COMMA', 'copyErrorComma', 6),
         ('ERR: ', 'MESH_SHARED_UPPER_ERROR_COLON', 'copyUpperErrorColon', 13))),
    'src/helpers/ota/OtaCli.cpp': (
        'namespace mesh {', (('ERR ', 'MESH_SHARED_OTA_ERR', 'copyOtaError', 107),)),
}

# Only pairs whose full and compact forms have the same reviewed prefix are
# eligible. The suffix keeps the original MESH_CLI_REPLY_TEXT selection.
PAIRED_COUNTS = {
    'examples/simple_repeater/MyMesh.cpp': {'Err - ': 59, 'OK - ': 1, 'Error: ': 8},
    'src/helpers/CommonCLI.cpp': {'OK - ': 4, 'Error, ': 44, 'ERR: ': 2},
}


def digest(source):
    return hashlib.sha256(source.encode('utf-8')).hexdigest()


def patched_source(relative, source):
    source = source.replace('\r\n', '\n')
    expected = SOURCES.get(relative)
    if not expected or digest(source) != expected[0]:
        raise ValueError('unreviewed CLI prefix source: ' + relative)
    if relative == 'src/helpers/CLIReplyCopy.cpp':
        marker = '}}\n#endif'
        if source.count(marker) != 1:
            raise ValueError('unexpected shared reply implementation')
        block = '#if defined(MESH_CLI_SHARE_ERROR_PREFIXES) && MESH_CLI_SHARE_ERROR_PREFIXES\n'
        for prefix, func in (('Err - ', 'copyErrorDash'), ('OK - ', 'copyOkDash'),
                             ('ERR ', 'copyOtaError'), ('Error: ', 'copyErrorColon'),
                             ('Error, ', 'copyErrorComma'), ('ERR: ', 'copyUpperErrorColon')):
            block += (f'char* {func}(char* reply, const char* message) {{\n'
                      f'  memcpy(reply, "{prefix}", {len(prefix)});\n'
                      f'  strcpy(reply + {len(prefix)}, message);\n'
                      '  return reply;\n}\n')
        source = source.replace(marker, block + '#endif\n' + marker, 1)
    else:
        marker, groups = CASES[relative]
        if source.count(marker) != 1:
            raise ValueError('unexpected CLI prefix insertion marker: ' + relative)
        block = f'#if {ENABLED}\nnamespace mesh {{ namespace cli {{\n'
        for _, _, function, _ in groups:
            block += f'__attribute__((noipa)) char* {function}(char*, const char*);\n'
        block += '} }\n'
        for _, macro, function, _ in groups:
            block += f'#define {macro}(reply, message) ::mesh::cli::{function}(reply, message)\n'
        block += '#else\n'
        for prefix, macro, _, _ in groups:
            block += f'#define {macro}(reply, message) strcpy(reply, "{prefix}" message)\n'
        block += '#endif\n\n'
        for prefix, macro, _, expected_count in groups:
            pattern = re.compile(r'strcpy\s*\(\s*reply\s*,\s*"' + re.escape(prefix)
                                 + r'((?:\\.|[^"\\])*)"\s*\)')
            source, count = pattern.subn(lambda match: macro + '(reply, "' + match.group(1) + '")', source)
            if count != expected_count:
                raise ValueError('unexpected CLI prefix count: ' + relative)
            if relative in PAIRED_COUNTS:
                quoted = r'((?:\\.|[^"\\])*)'
                paired = re.compile(r'strcpy\s*\(\s*reply\s*,\s*MESH_CLI_REPLY_TEXT\(\s*"'
                    + re.escape(prefix) + quoted + r'"\s*,\s*"' + re.escape(prefix)
                    + quoted + r'"\s*\)\s*\)')
                source, paired_count = paired.subn(lambda match: macro
                    + '(reply, MESH_CLI_REPLY_TEXT("' + match.group(1) + '", "'
                    + match.group(2) + '"))', source)
                if paired_count != PAIRED_COUNTS[relative].get(prefix, 0):
                    raise ValueError('unexpected paired CLI prefix count: ' + relative)
        source = source.replace(marker, block + marker, 1)
    if digest(source) != expected[1]:
        raise ValueError('CLI prefix transformation differs from reviewed build: ' + relative)
    return source


def mini_compact_dispatch(source):
    """Keep the Mini's three CLI dispatchers as single out-of-line copies."""
    for signature in (
            'void CommonCLI::handleCommand(',
            'void CommonCLI::handleSetCmd(',
            'void CommonCLI::handleGetCmd(',
            'void CommonCLI::loadPrefsInt(',
            'void CommonCLI::loadPrefs('):
        if source.count(signature) != 1:
            raise ValueError('unreviewed Mini CLI dispatcher: ' + signature)
        source = source.replace(signature, '__attribute__((noipa))\n' + signature, 1)
    return source


# RAK4631 Unified Full and both T-Beam MQTT roles reuse the packed reply
# dictionary in additional modules. Pin destinations, arguments
# and capacities. Edits outside the selected calls need no manifest update.
FULL_REPEATER_REPLIES = {
    'src/helpers/ota/OtaApply.cpp': '3f034b43c9fa81dcc699dc798c9c9bd790bd2bb26a90c438638a4f8d20a1d3a9',
    'src/helpers/CommonCLI_Emergency.cpp': '2e47db48005c86e6957b67c8947c1db04702b887edbd1fd86180795dda35e2ab',
    'src/helpers/BridgeIngressSettings.cpp': '83dda58c557230e12a99a6769d8db08515a0f1845ce288d3038e6a1f0c8dd174',
    'src/helpers/bridges/RS232Bridge.cpp': '48f8ac19fec4051e9ecfc953bc629fa54bc4c088c6fec5daf36586e23b6c3554',
    'src/helpers/BeaconManager.cpp': '07d0890a986ba0b9aebda44d0637dcd0fedd248e124aaad0677d4f897e18d64e',
    'src/helpers/ManagementReporter.cpp': 'cb39f5cb2c019f35c4822e70aa2786b55707d98cc25d9aea1f045c928965b56a',
    'src/helpers/FleetChannel.cpp': 'd3fe3ff3a9c6d46dadea7de3493bbcca3ad2e4c781bb16879ca3bcc9865e678b',
    'src/helpers/SdCardCLI.cpp': '51c6400450ec286ed1ba1eefa032f18cd47a3d6976f47dd7e093c30732434ccf',
    'src/helpers/CommonCLI_Management.cpp': '48cdb3c4cc2f1c1f3556120479fd7f28b4b6576ce63b244de5cf702eb73e5197',
    'src/helpers/NRF52VoltagePolicy.cpp': 'ec9282c8061171e0883f84ecc614e5cbe0962075a07965e2526a8bcce2415ac3',
    'src/helpers/RegulatorSettings.cpp': '24a06b6c350f9699ef030e588c6410017db8893d61f593031731d212b549a533',
    'src/helpers/UsbLoggingWatchdog.cpp': 'e0aa16a74e286ade9a2002f9753adaff83a969333a4562e1ba018a9d903c95c9',
    'src/helpers/ui/DisplayPowerSettings.cpp': '9cf7d020890cdce01f454625ad7673d288dec33c9e36381d21003dd7ef78558e',
    'src/helpers/ui/OLEDControllerSettings.cpp': 'dac6476c50359f7510d02893e217dd44437b9cea5b2a094ccc640e4a007677d7',
    'src/helpers/RadioPresetCLI.cpp': 'b80ae66db258b758bc005ee7a1cf5be79751af9b8822456fb773ea7e7af94f95',
    'src/helpers/ota/OtaSpeedConfig.cpp': '36079031f602e06e0e1b43c54a9e130a697a99845c8929923597406dc69d2750',
}


# Both MQTT observers use this handler. Keep the RAK dictionary unchanged.
TBEAM_FULL_REPLIES = {
    **FULL_REPEATER_REPLIES,
    'src/helpers/CommonCLI_Observer.cpp': '689923456f9c0c02ded8d1c98339df71b009f7b4e79022603e455ddcb1b3b34c',
}


def full_repeater_replies(pack, relative, source, *, esp32=False):
    # The firmware capability checker must find this marker in the image.
    records = [r for r in pack.source_records(source, extra_replies=True)
               if r['texts'][0] != 'invalid in-place patch geometry']
    calls = [source[r['begin']:r['end']] for r in records]
    reviewed = TBEAM_FULL_REPLIES if esp32 else FULL_REPEATER_REPLIES
    if not calls or pack.digest('\0'.join(calls)) != reviewed.get(relative):
        raise ValueError('unreviewed Full repeater CLI calls: ' + relative)
    # Keep the ESP32 slot verification error visible to the OTA capability
    # checker without changing the existing RAK dictionary.
    if esp32:
        records = [r for r in records if r['texts'][0] != 'image_hash MISMATCH after decode']
    return pack._raw_patched_source(source, records), records


def install(build_env):
    root = Path(build_env.subst('$PROJECT_DIR')).resolve()
    trim = root / 'scripts/nrf52_flash_trim.py'
    spec = importlib.util.spec_from_file_location('mesh_prefix_trim_role', trim)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    flags = module.flag_defines(build_env.get('BUILD_FLAGS', ()), build_env.get('CPPDEFINES', ()))
    if not module._enabled(flags.get('MESH_CLI_SHARE_ERROR_PREFIXES')):
        return
    mcu = str(build_env.BoardConfig().get('build.mcu', '')).lower()
    sources = build_env.get('SRC_FILTER', ())
    rak = module.is_rak_repeater(mcu, sources, flags)
    env_name = build_env.get('PIOENV')
    rak4631_full = (env_name == 'RAK_4631_companion_radio_full'
                    and module._enabled(flags.get('RAK_4631')))
    pocket_full = (module.mesh_pocket_full_size_variant(env_name, flags)
                   and module._enabled(flags.get('HELTEC_MESH_POCKET')))
    companion_board = (rak4631_full or pocket_full
                       or module.rak3401_full_size_variant(env_name, flags)
                       or module.x1_full_size_variant(env_name, flags))
    companion = (companion_board and mcu == 'nrf52840'
                 and module.source_selected(sources, module.COMPANION_SOURCES[0])
                 and not any(module.source_selected(sources, source)
                             for source in module.ROLE_SOURCES + module.COMPANION_SOURCES[1:]))
    mini = (build_env.get('PIOENV') == 'wio-e5-mini_repeater'
            and mcu == 'stm32wle5jc'
            and module._enabled(flags.get('STM32_PLATFORM'))
            and module.source_selected(sources, module.ROLE_SOURCES[0])
            and not any(module.source_selected(sources, source)
                        for source in module.ROLE_SOURCES[1:] + module.COMPANION_SOURCES))
    beam_role = {
        'Tbeam_repeater_observer_mqtt': module.ROLE_SOURCES[0],
        'Tbeam_room_server_observer_mqtt': module.ROLE_SOURCES[1],
    }.get(env_name)
    beam = (beam_role is not None and mcu == 'esp32'
            and build_env.get('BOARD') == 'ttgo-t-beam'
            and all(module._enabled(flags.get(name)) for name in
                    ('ESP32_PLATFORM', 'MESH_UNIVERSAL_LTO', 'WITH_MQTT_BRIDGE'))
            and module.source_selected(sources, beam_role)
            and not any(module.source_selected(sources, source)
                        for source in module.ROLE_SOURCES + module.COMPANION_SOURCES
                        if source != beam_role))
    packed_repeater = mini or beam or (rak and module._enabled(flags.get('ENABLE_OTA')))
    if not module._enabled(flags.get('MESH_CLI_SHARE_REPLY_COPIES')) or not (rak or packed_repeater or companion):
        raise ValueError('CLI prefix trim requires a qualified role and shared reply copies')

    pack_rak_ota = (companion and (rak4631_full or pocket_full)
                    and module._enabled(flags.get('MESH_NRF52_COMPANION_CLI_PACKING')))
    pack_repeater_ota = beam or (
        rak and packed_repeater and module._enabled(flags.get('MESH_RAK_REPEATER_OTA_CLI_PACKING')))
    if packed_repeater or pack_rak_ota:
        spec = importlib.util.spec_from_file_location(
            'mesh_prefix_cli_pack', root / 'scripts/stm32_companion_packed_cli.py')
        pack = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(pack)
    extra_sources = {}
    extra_records = []
    # The auto sensor matrix uses the base PIO environment for both passes.
    # Both internal RAK4631 passes can opt into OTA reply packing.
    if pack_repeater_ota and (beam or env_name in (
            'RAK_3401_repeater', 'RAK_4631_repeater', 'RAK_4631_repeater_unified_lora_ota',
            'RAK_4631_repeater_gps_power', 'RAK_4631_repeater_ethernet',
            'RAK_3401_repeater_bridge_nrf52', 'RAK_3401_repeater_bridge_rs232_serial1',
            'RAK_4631_repeater_bridge_nrf52')):
        reviewed = TBEAM_FULL_REPLIES if beam else FULL_REPEATER_REPLIES
        for relative in reviewed:
            source = (root / relative).read_text(encoding='utf-8')
            extra_sources[relative], records = full_repeater_replies(
                pack, relative, source, esp32=beam)
            extra_records.extend(records)
    if packed_repeater:
        pack.generate_repeater_header(build_env, patched_source, mini=mini,
                                      rak_ota=pack_repeater_ota, extra_records=extra_records)

    def replace(env, node):
        original = Path(node.srcnode().get_abspath()).resolve()
        try:
            relative = original.relative_to(root).as_posix()
        except ValueError:
            return node
        if relative in extra_sources:
            content = extra_sources[relative]
        elif packed_repeater and relative == pack.RADIO_PROFILE_SOURCE:
            content = pack.patched_source(relative, original.read_text(encoding='utf-8'))
        elif relative not in SOURCES:
            return node
        else:
            content = patched_source(relative, original.read_text(encoding='utf-8'))
        if packed_repeater and relative in pack.MINI_PROFILE['sources']:
            content, _ = pack.mini_patched_source(relative, content)
        if (pack_rak_ota or pack_repeater_ota) and relative == pack.RAK4631_OTA_SOURCE:
            content, _ = pack.rak4631_ota_patched_source(content, repeater=pack_repeater_ota)
        if mini and relative == 'src/helpers/CommonCLI.cpp':
            content = mini_compact_dispatch(content)
        destination = Path(env.subst('$BUILD_DIR')) / 'nrf52-cli-prefix' / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        if not destination.exists() or destination.read_text(encoding='utf-8') != content:
            destination.write_text(content, encoding='utf-8')
        includes = [str(original.parent), *env.get('CPPPATH', ())]
        local = env.Clone(CPPPATH=includes)
        if relative == 'src/helpers/CommonCLI.cpp':
            flags = list(local.get('CCFLAGS', ()))
            if '-fno-builtin-strcpy' not in flags:
                flags.append('-fno-builtin-strcpy')
            return local.Object(local.File(str(destination)), CCFLAGS=flags, CPPPATH=includes)[0]
        return local.Object(local.File(str(destination)), CPPPATH=includes)[0]

    for name in ('MyMesh.cpp', 'CommonCLI.cpp', 'OtaCli.cpp', 'CLIReplyCopy.cpp'):
        build_env.AddBuildMiddleware(replace, '*' + name)
    if packed_repeater:
        build_env.AddBuildMiddleware(replace, '*RadioProfileCLI.cpp')
    for relative in extra_sources:
        build_env.AddBuildMiddleware(replace, '*' + Path(relative).name)
    print('CLI prefix trim: byte-identical replies in private build sources')


if 'Import' in globals():
    Import('env')
    install(env)
