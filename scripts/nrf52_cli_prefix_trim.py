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
        'eb1570bb0567f0e40a3a3bfad08248d98df36ae6b40b71c150821f69dfd0e0d7',
        '990a673fe6b39f718a6d51347d7bd0745f66a0e5fc08f662f6d9aa4209a8e8cd'),
    'src/helpers/CommonCLI.cpp': (
        '737d9c5c89db62e1f2b7483b18a2c0326da91a86c225f99aa516d7b40058bf31',
        'af90a34bd477e298e53ad681080a79babd7cb81d49c02c5d469ff61bb37e8f7d'),
    'src/helpers/ota/OtaCli.cpp': (
        '0321bcfe68da1a06fe7324e55ada69dbeb20bebeeb936a8dbc1fa1e772c3ba51',
        '0095f4e41fe475af2f7cfdc87cdc6cdb3fa15a13c3b4e9170f1736767a0e95e6'),
    'src/helpers/CLIReplyCopy.cpp': (
        '6225345ea6a331fbff855a384508919b6a1bd870a69acc89dbab33f4418ceb18',
        '78d0b4caa9f90bd2df1b28937040b1f2f0a0f4325ed45eb4d615e69c10dcddc2'),
}

ENABLED = ('(defined(MESH_CLI_SHARE_ERROR_PREFIXES) && MESH_CLI_SHARE_ERROR_PREFIXES && '
           'defined(MESH_CLI_SHARE_REPLY_COPIES) && MESH_CLI_SHARE_REPLY_COPIES)')
CASES = {
    'examples/simple_repeater/MyMesh.cpp': (
        '/* ------------------------------ Config -------------------------------- */',
        (('Err - ', 'MESH_SHARED_ERR', 'copyErrorDash', 146),
         ('OK - ', 'MESH_SHARED_OK', 'copyOkDash', 19),
         ('Error: ', 'MESH_SHARED_ERROR_COLON', 'copyErrorColon', 10),
         ('Error, ', 'MESH_SHARED_ERROR_COMMA', 'copyErrorComma', 3))),
    'src/helpers/CommonCLI.cpp': (
        '// Believe it or not',
        (('Err - ', 'MESH_SHARED_ERR', 'copyErrorDash', 21),
         ('OK - ', 'MESH_SHARED_OK', 'copyOkDash', 13),
         ('Error: ', 'MESH_SHARED_ERROR_COLON', 'copyErrorColon', 4),
         ('Error, ', 'MESH_SHARED_ERROR_COMMA', 'copyErrorComma', 6),
         ('ERR: ', 'MESH_SHARED_UPPER_ERROR_COLON', 'copyUpperErrorColon', 10))),
    'src/helpers/ota/OtaCli.cpp': (
        'namespace mesh {', (('ERR ', 'MESH_SHARED_OTA_ERR', 'copyOtaError', 84),)),
}

# Only pairs whose full and compact forms have the same reviewed prefix are
# eligible. The suffix keeps the original MESH_CLI_REPLY_TEXT selection.
PAIRED_COUNTS = {
    'examples/simple_repeater/MyMesh.cpp': {'Err - ': 60, 'OK - ': 1, 'Error: ': 8},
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
    companion_board = (rak4631_full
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
    beam = (env_name == 'Tbeam_repeater_observer_mqtt' and mcu == 'esp32'
            and build_env.get('BOARD') == 'ttgo-t-beam'
            and all(module._enabled(flags.get(name)) for name in
                    ('ESP32_PLATFORM', 'MESH_UNIVERSAL_LTO', 'WITH_MQTT_BRIDGE'))
            and module.source_selected(sources, module.ROLE_SOURCES[0])
            and not any(module.source_selected(sources, source)
                        for source in module.ROLE_SOURCES[1:] + module.COMPANION_SOURCES))
    packed_repeater = mini or beam or (rak and module._enabled(flags.get('ENABLE_OTA')))
    if not module._enabled(flags.get('MESH_CLI_SHARE_REPLY_COPIES')) or not (rak or packed_repeater or companion):
        raise ValueError('CLI prefix trim requires a qualified role and shared reply copies')

    pack_rak_ota = (companion and rak4631_full
                    and module._enabled(flags.get('MESH_NRF52_COMPANION_CLI_PACKING')))
    pack_repeater_ota = (rak and packed_repeater
                         and module._enabled(flags.get('MESH_RAK_REPEATER_OTA_CLI_PACKING')))
    if packed_repeater or pack_rak_ota:
        spec = importlib.util.spec_from_file_location(
            'mesh_prefix_cli_pack', root / 'scripts/stm32_companion_packed_cli.py')
        pack = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(pack)
    if packed_repeater:
        pack.generate_repeater_header(build_env, patched_source, mini=mini, rak_ota=pack_repeater_ota)

    def replace(env, node):
        original = Path(node.srcnode().get_abspath()).resolve()
        try:
            relative = original.relative_to(root).as_posix()
        except ValueError:
            return node
        if packed_repeater and relative == pack.RADIO_PROFILE_SOURCE:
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
    print('CLI prefix trim: byte-identical replies in private build sources')


if 'Import' in globals():
    Import('env')
    install(env)
