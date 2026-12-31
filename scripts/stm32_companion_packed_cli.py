"""Pack immutable CLI literals in space-constrained firmware.

Only private build copies change. Commands, text selection, format arguments,
reply bytes and capacities remain intact. Dedicated profiles pin the exact
sources and calls. Ordinary firmware builds pack only literal reply writes.
"""
import hashlib
import importlib.util
import json
from pathlib import Path
import re

SCRIPT_DIR = (Path(__file__).resolve().parent if '__file__' in globals()
              else Path('scripts').resolve())
ROOT = SCRIPT_DIR.parent
FLAG = 'MESH_STM32_COMPANION_CLI_PACKING'
NRF52_FLAG = 'MESH_NRF52_COMPANION_CLI_PACKING'
TARGETS = {
    'RAK_3x72_companion_radio_usb': 'stm32wle5ccu',
    'wio-e5-mini_companion_radio_usb': 'stm32wle5jc',
    'wio-e5_companion_radio_usb': 'stm32wle5jc',
    'Tiny_Relay_companion_radio_usb': 'stm32wle5ccu',
}
NRF52_DISPLAY_PROFILES = {
    'Heltec_t1_companion_radio_usb': ('HELTEC_T1', 'Heltec_t1_companion_radio_full'),
    'Heltec_t096_companion_radio_usb_femon': ('HELTEC_T096', 'Heltec_t096_companion_radio_full_femon'),
    'Heltec_t096_companion_radio_usb_femoff': ('HELTEC_T096', 'Heltec_t096_companion_radio_full_femoff'),
    'Heltec_t114_companion_radio_usb': ('HELTEC_T114', 'Heltec_t114_companion_radio_full'),
    'Mesh_pocket_companion_radio_usb': ('HELTEC_MESH_POCKET', 'Mesh_pocket_companion_radio_full'),
    'WioTrackerL1_companion_radio_ble': ('WIO_TRACKER_L1', 'WioTrackerL1_companion_radio_full'),
}


def _load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


CODEC_MODULE = _load('mesh_stm32_output_bpe', SCRIPT_DIR / 'cli_output_bpe.py')
MANIFEST = json.loads((SCRIPT_DIR / 'stm32_companion_packed_cli.json').read_text(encoding='utf-8'))
SOURCES = MANIFEST['sources']
TRAINING_TEXTS = tuple(MANIFEST['training'])
STM32_TEXTS = TRAINING_TEXTS + tuple(MANIFEST['extra_literals'])
MINI_PROFILE = MANIFEST['mini_repeater']
RADIO_PROFILE_SOURCE = 'src/helpers/RadioProfileCLI.cpp'
NRF52_PROFILE = MANIFEST['nrf52']
NRF52_TEXTS = TRAINING_TEXTS + tuple(NRF52_PROFILE['extra_literals'])
RAK4631_OTA_SOURCE = 'src/helpers/ota/OtaCli.cpp'
CODEC = CODEC_MODULE.BytePairCodec(MANIFEST['pairs'])
if CODEC.max_depth != MANIFEST['max_depth'] or CODEC.max_depth > 6:
    raise ValueError('unreviewed CLI dictionary depth')

SHARED_PREFIXES = {
    'MESH_SHARED_ERR': 'Err - ',
    'MESH_SHARED_OK': 'OK - ',
    'MESH_SHARED_ERROR_COLON': 'Error: ',
    'MESH_SHARED_ERROR_COMMA': 'Error, ',
    'MESH_SHARED_UPPER_ERROR_COLON': 'ERR: ',
    'MESH_SHARED_OTA_ERR': 'ERR ',
}
CALLS = re.compile(
    r'(?<![A-Za-z0-9_:])(?P<name>(?:(?:mesh::)?cli::)?formatError|'
    r'snprintf|sprintf|strcpy|appendReply|' + '|'.join(SHARED_PREFIXES) + r')\s*\(')
ORDINAL = {'strcpy': 1, 'sprintf': 1, 'snprintf': 2, 'formatError': 2, 'appendReply': 2}
FUNCTIONS = {'strcpy': 'copyPacked', 'sprintf': 'printfPacked',
             'snprintf': 'snprintfPacked', 'formatError': 'errorPacked',
             'appendReply': 'appendPacked'}
NAMESPACE = '::mesh::cli::outputpack::'

# Firmware capability checks and the browser flasher find these in the
# installed bytes, before the CLI runs. Keep the entire matching call plain.
FLASH_MARKERS = ('OTA: status', 'get <id> flash | install', 'ota installhash',
                 'invalid in-place patch geometry', 'image_hash MISMATCH after decode',
                 'use set kiss', 'USB: send KISS FEND to start', 'station TCP 5004',
                 'use set rs232.enabled on|off', 'udp.enabled', 'set eth on', 'set eth off',
                 'wifi.enabled', 'WiFi setting could not be saved', 'OK - WiFi SSID saved',
                 'OK - WiFi password saved', 'start webconfig', 'tempradio', 'flood.rule',
                 'ota folder', 'Bluetooth mOTA source', 'OK - USB logging %s (saved)',
                 'OK - logging.output %s (saved)', 'MCRF', 'MOTA')


def digest(source):
    return hashlib.sha256(source.replace('\r\n', '\n').encode('utf-8')).hexdigest()


def _mask(source):
    """Keep code offsets, masking comments, strings, chars and raw strings."""
    result = list(source)
    index = 0
    while index < len(source):
        start = index
        if source.startswith('//', index):
            end = source.find('\n', index + 2)
            index = len(source) if end < 0 else end
        elif source.startswith('/*', index):
            end = source.find('*/', index + 2)
            if end < 0:
                raise ValueError('unterminated C++ comment')
            index = end + 2
        elif source.startswith('R"', index):
            opening = source.find('(', index + 2, index + 19)
            if opening < 0:
                raise ValueError('unsupported C++ raw string')
            delimiter = source[index + 2:opening]
            if any(c.isspace() or c in '\\()' for c in delimiter):
                raise ValueError('unsupported C++ raw delimiter')
            ending = ')' + delimiter + '"'
            end = source.find(ending, opening + 1)
            if end < 0:
                raise ValueError('unterminated C++ raw string')
            index = end + len(ending)
        elif source[index] in ('"', "'"):
            quote = source[index]
            index += 1
            while index < len(source):
                if source[index] == '\\':
                    if index + 1 == len(source):
                        raise ValueError('truncated C++ literal')
                    index += 2
                elif source[index] == quote:
                    index += 1
                    break
                else:
                    index += 1
            else:
                raise ValueError('unterminated C++ literal')
        else:
            index += 1
            continue
        for position in range(start, index):
            if result[position] not in '\r\n':
                result[position] = ' '
    return ''.join(result)


def _arguments(source, opening, masked=None):
    masked = _mask(source) if masked is None else masked
    depth = 1
    start = opening + 1
    result = []
    for index in range(start, len(source)):
        char = masked[index]
        if char == '(':
            depth += 1
        elif char == ')':
            depth -= 1
            if not depth:
                result.append(source[start:index].strip())
                return index + 1, result
        elif char == ',' and depth == 1:
            result.append(source[start:index].strip())
            start = index + 1
    raise ValueError('unbalanced C++ call')


class UnsupportedLiteral(ValueError):
    pass


def _trivia(text, index):
    while index < len(text):
        if text[index].isspace():
            index += 1
        elif text.startswith('/*', index):
            end = text.find('*/', index + 2)
            if end < 0:
                raise UnsupportedLiteral('unterminated literal comment')
            index = end + 2
        elif text.startswith('//', index):
            end = text.find('\n', index + 2)
            index = len(text) if end < 0 else end
        else:
            break
    return index


def _string(text, start):
    index = start + 1
    output = []
    escapes = {'a': 7, 'b': 8, 'f': 12, 'n': 10, 'r': 13, 't': 9,
               'v': 11, '\\': 92, "'": 39, '"': 34, '?': 63}
    while index < len(text):
        char = text[index]
        index += 1
        if char == '"':
            return ''.join(output), index
        if char == '\\':
            if index == len(text):
                raise UnsupportedLiteral('truncated C escape')
            char = text[index]
            index += 1
            if char in escapes:
                number = escapes[char]
            elif char in '01234567':
                digits = char
                while index < len(text) and len(digits) < 3 and text[index] in '01234567':
                    digits += text[index]
                    index += 1
                number = int(digits, 8)
            elif char == 'x':
                begin = index
                while index < len(text) and text[index] in '0123456789abcdefABCDEF':
                    index += 1
                if begin == index:
                    raise UnsupportedLiteral('empty C hex escape')
                number = int(text[begin:index], 16)
            elif char == '\n':
                continue
            elif char == '\r' and index < len(text) and text[index] == '\n':
                index += 1
                continue
            else:
                raise UnsupportedLiteral('unreviewed C escape')
        else:
            if char in '\r\n':
                raise UnsupportedLiteral('newline in C literal')
            number = ord(char)
        if not 0 < number < 128:
            raise UnsupportedLiteral('packed literals require non-NUL ASCII')
        output.append(chr(number))
    raise UnsupportedLiteral('unterminated C literal')


def parse_literal_expression(expression):
    expression = expression.strip()
    if expression.startswith('MESH_CLI_REPLY_TEXT('):
        end, parts = _arguments(expression, len('MESH_CLI_REPLY_TEXT'))
        if end != len(expression) or len(parts) != 2:
            return None
        values = [parse_literal_expression(part) for part in parts]
        if not all(value and len(value) == 1 for value in values):
            raise UnsupportedLiteral('nested reply text selection is not reviewed')
        return values[0] + values[1]
    index = _trivia(expression, 0)
    output = []
    while index < len(expression) and expression[index] == '"':
        value, index = _string(expression, index)
        output.append(value)
        index = _trivia(expression, index)
    return (''.join(output),) if output and index == len(expression) else None


def source_records(source, eligible=None, *, ota=False, extra_replies=False, direct_replies=False,
                   pack_formats=False):
    eligible = set(STM32_TEXTS) if eligible is None else set(eligible)
    masked = _mask(source)
    records = []
    for match in CALLS.finditer(masked):
        previous = masked[:match.start()].rstrip()
        if previous and previous[-1] in '.>:':
            continue
        end, args = _arguments(source, match.end() - 1, masked)
        # A conditional can span argument commas or even the closing paren.
        # Preserve those calls verbatim rather than folding directive lines.
        if re.search(r'(?m)^[ 	]*#', masked[match.start():end]):
            continue
        function = match['name'].split('::')[-1]
        if function == 'MESH_SHARED_OTA_ERR' and not ota:
            continue
        prefix = SHARED_PREFIXES.get(function)
        if prefix is not None:
            function = 'strcpy'
        ordinal = ORDINAL[function]
        if len(args) <= ordinal:
            continue
        expression = args[ordinal]
        try:
            texts = parse_literal_expression(expression)
        except UnsupportedLiteral:
            continue
        if not texts:
            continue
        if prefix is not None:
            texts = tuple(prefix + text for text in texts)
        formatted = len(args) > ordinal + 1
        if direct_replies:
            if (prefix or args[0] != 'reply'
                    or any(marker in text for text in texts for marker in FLASH_MARKERS)):
                continue
            if formatted:
                # The format is decoded into a bounded stack buffer before
                # forwarding the original arguments to vs[n]printf.
                if (not pack_formats or function not in ('sprintf', 'snprintf')
                        or len(texts) != 1 or '%' not in texts[0]
                        or not 12 <= len(texts[0]) < MANIFEST['format_capacity']):
                    continue
            elif (function not in ('strcpy', 'snprintf', 'formatError')
                    or max(map(len, texts)) < 20
                    or (function == 'snprintf' and any('%' in text for text in texts))
                    or (function == 'formatError' and '::' not in match['name'])):
                continue
        elif extra_replies:
            # Only ordinary, single-literal calls in the reviewed RAK sources.
            # Keep the existing format buffer and leave short literals alone.
            if (prefix or function not in ('strcpy', 'sprintf', 'snprintf') or not texts
                    or len(texts) != 1 or not 12 <= len(texts[0]) < MANIFEST['format_capacity']):
                continue
        elif texts[-1] not in eligible:
            continue
        records.append({'function': function, 'expression': expression,
                        'texts': texts, 'args': args, 'begin': match.start(), 'end': end})
        if direct_replies and not formatted and function == 'snprintf':
            records[-1]['writer'] = 'writePacked'
    return records


def literal_name(text):
    return 'literal_' + hashlib.sha256(text.encode('ascii')).hexdigest()[:16]


def _raw_patched_source(source, records=None):
    if records is None:
        records = source_records(source)
    occupied = len(source) + 1
    for record in reversed(records):
        if record['end'] > occupied:
            raise ValueError('overlapping packed CLI calls')
        args = list(record['args'])
        packed = [NAMESPACE + literal_name(text) for text in record['texts']]
        args[ORDINAL[record['function']]] = packed[0] if len(packed) == 1 else 'MESH_CLI_REPLY_TEXT(' + ', '.join(packed) + ')'
        writer = record.get('writer', FUNCTIONS[record['function']])
        replacement = NAMESPACE + writer + '(' + ', '.join(args) + ')'
        source = source[:record['begin']] + replacement + source[record['end']:]
        occupied = record['begin']
    return '#include <helpers/Stm32PackedCliReplies.h>\n' + source


def patched_source(relative, source, *, nrf52=False):
    source = source.replace('\r\n', '\n')
    expected = SOURCES.get(relative)
    if not expected or digest(source) != expected['input_sha']:
        raise ValueError('unreviewed packed CLI source: ' + relative)
    if nrf52:
        expected = {**expected, **NRF52_PROFILE['sources'].get(relative, {})}
    return _checked_transform(relative, source, expected, NRF52_TEXTS if nrf52 else STM32_TEXTS)[0]


def _checked_transform(relative, source, expected, texts, *, ota=False):
    records = source_records(source, texts, ota=ota)
    counts = {name: sum(record['function'] == name for record in records) for name in FUNCTIONS}
    if len(records) != expected['call_count'] or counts != expected['function_counts']:
        raise ValueError('unreviewed packed CLI call counts: ' + relative)
    result = _raw_patched_source(source, records)
    if digest(result) != expected['output_sha']:
        raise ValueError('unreviewed packed CLI output: ' + relative)
    return result, records


def mini_patched_source(relative, source):
    expected = MINI_PROFILE['sources'][relative]
    if digest(source) != expected['input_sha']:
        raise ValueError('unreviewed Mini packed CLI source: ' + relative)
    return _checked_transform(relative, source, expected, MINI_PROFILE['extra_literals'])


def rak4631_ota_patched_source(source, *, repeater=False):
    profile = MANIFEST['rak4631_ota']
    if digest(source) != profile['input_sha']:
        raise ValueError('unreviewed RAK4631 packed OTA CLI source')
    texts = profile['literals']
    if repeater:
        profile = MANIFEST['rak_repeater_ota']
        texts = texts + profile['extra_literals']
    return _checked_transform(RAK4631_OTA_SOURCE, source, profile, texts, ota=True)


def generated_header(*, nrf52=False, rak4631_ota=False):
    arrays = {}
    formats = []
    for relative in SOURCES:
        source = (ROOT / relative).read_text(encoding='utf-8')
        patched_source(relative, source, nrf52=nrf52)
        for record in source_records(source, NRF52_TEXTS if nrf52 else STM32_TEXTS):
            for text in record['texts']:
                arrays[literal_name(text)] = text
                if record['function'] in ('sprintf', 'snprintf', 'appendReply'):
                    formats.append(len(text))
    profile = NRF52_PROFILE if nrf52 else MANIFEST
    if len(arrays) != profile['array_count'] or max(formats) + 1 != MANIFEST['format_capacity']:
        raise ValueError('unreviewed CLI array/format limits')
    if rak4631_ota:
        trim = _load('mesh_packed_ota_prefix', SCRIPT_DIR / 'nrf52_cli_prefix_trim.py')
        source = trim.patched_source(RAK4631_OTA_SOURCE,
                                     (ROOT / RAK4631_OTA_SOURCE).read_text(encoding='utf-8'))
        _, records = rak4631_ota_patched_source(source)
        for record in records:
            for text in record['texts']:
                if record['function'] != 'strcpy' and len(text) >= MANIFEST['format_capacity']:
                    raise ValueError('packed OTA CLI format exceeds its existing buffer')
                arrays[literal_name(text)] = text
        if len(arrays) != MANIFEST['rak4631_ota']['array_count']:
            raise ValueError('unreviewed RAK4631 packed OTA CLI array count')
    return _render_header(arrays)


def generate_repeater_header(build_env, preprocess, *, mini, rak_ota=False, extra_records=()):
    arrays = {}
    compact = set()

    def collect(records):
        for record in records:
            compact.add(record['texts'][-1])
            for text in record['texts']:
                if record['function'] != 'strcpy' and len(text) >= MANIFEST['format_capacity']:
                    raise ValueError('packed repeater format exceeds its existing buffer')
                arrays[literal_name(text)] = text

    for relative in MINI_PROFILE['sources']:
        source = preprocess(relative, (ROOT / relative).read_text(encoding='utf-8'))
        _, records = mini_patched_source(relative, source)
        collect(records)
    if len(arrays) != MINI_PROFILE['array_count']:
        raise ValueError('unreviewed Mini CLI array count')
    # Reuse the reviewed radio-profile transformation and its checked set
    # of format strings.
    source = (ROOT / RADIO_PROFILE_SOURCE).read_text(encoding='utf-8')
    if digest(source) != SOURCES[RADIO_PROFILE_SOURCE]['input_sha']:
        raise ValueError('unreviewed packed CLI source: ' + RADIO_PROFILE_SOURCE)
    _, records = _checked_transform(RADIO_PROFILE_SOURCE, source,
                                    SOURCES[RADIO_PROFILE_SOURCE], STM32_TEXTS)
    collect(records)
    build_env.Append(CPPDEFINES=['MESH_STM32_MINI_CLI_PACKING' if mini else 'MESH_REPEATER_CLI_PACKING'])
    if rak_ota:
        # The full RAK repeater also uses the reviewed OTA CLI replies.
        # Train on the compact variants selected by this profile.
        source = preprocess(RAK4631_OTA_SOURCE, (ROOT / RAK4631_OTA_SOURCE).read_text(encoding='utf-8'))
        _, records = rak4631_ota_patched_source(source, repeater=True)
        collect(records)
        collect(extra_records)
        codec = CODEC_MODULE.train(sorted(compact))
    else:
        # Retain the existing Mini dictionary for other repeater profiles.
        codec = CODEC_MODULE.train([arrays[name] for name in MINI_PROFILE['training_literals']])
    directory = 'stm32-mini-packed-cli' if mini else 'repeater-packed-cli'
    _install_header(build_env, directory, _render_header(arrays, codec))


def _render_header(arrays, codec=CODEC):
    declarations = '\n'.join('extern const uint8_t ' + name + '[];' for name in sorted(arrays))
    definitions = '\n'.join('const uint8_t ' + name + '[] = {' + ','.join(str(byte) for byte in codec.encode(text)) + '};'
                            for name, text in sorted(arrays.items()))
    return ('#pragma once\n#include <stddef.h>\n#include <stdint.h>\n'
            'namespace mesh { namespace cli { namespace outputpack {\n'
            'constexpr size_t FormatCapacity = ' + str(MANIFEST['format_capacity']) + ';\n' + declarations
            + '\n#if defined(MESH_STM32_PACKED_CLI_IMPLEMENTATION) && MESH_STM32_PACKED_CLI_IMPLEMENTATION\n'
            + definitions + '\n' + codec.cpp_decoder() + '\n#endif\n}}}\n')


def generated_implementation():
    return (ROOT / 'src/helpers/Stm32PackedCliReplies.cpp').read_text(encoding='utf-8')


def _private_object(env, original, destination, content, shared_copies=False):
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.exists() or destination.read_text(encoding='utf-8') != content:
        destination.write_text(content, encoding='utf-8')
    # Keep the object's include search and flags when PlatformIO collects it
    # through the parent environment. Quoted headers live beside the original.
    includes = [str(original.parent), *env.get('CPPPATH', ())]
    local = env.Clone(CPPPATH=includes)
    options = dict(CPPPATH=includes)
    if shared_copies and original.name == 'CommonCLI.cpp':
        local.AppendUnique(CCFLAGS=['-fno-builtin-strcpy'])
        options['CCFLAGS'] = local.get('CCFLAGS')
    return local.Object(local.File(str(destination)), **options)[0]


def install_direct_replies(build_env, files, shared_copies=False, *, pack_formats=False):
    """Pack literal outputs directly and optionally use bounded format decoding."""
    arrays = {}
    copies = {}
    for relative in files:
        path = ROOT / relative
        source = path.read_text(encoding='utf-8')
        records = source_records(source, direct_replies=True, pack_formats=pack_formats)
        for record in records:
            for text in record['texts']:
                if arrays.setdefault(literal_name(text), text) != text:
                    raise ValueError('packed CLI literal name collision')
        if records:
            copies[path] = _raw_patched_source(source, records)
    if not copies:
        return False

    # One deterministic dictionary per source selection. The firmware only
    # needs 256 bytes of pairs and the literals that survive link-time GC.
    codec = CODEC_MODULE.train(sorted(arrays.values()))
    directory = _install_header(build_env, 'cli-replies', _render_header(arrays, codec))
    build_env.AppendUnique(CPPDEFINES=[('MESH_CLI_DIRECT_REPLIES', 1)])

    def replace(env, node):
        original = Path(node.srcnode().get_abspath()).resolve()
        if original not in copies:
            return node
        return _private_object(env, original, directory / original.relative_to(ROOT),
                               copies[original], shared_copies)

    for name in sorted({path.name for path in copies}):
        build_env.AddBuildMiddleware(replace, '*' + name)
    print('CLI: packing literal replies directly into caller buffers')
    return True


def install(build_env):
    role = _load('mesh_stm32_packed_role', SCRIPT_DIR / 'nrf52_flash_trim.py')
    flags = role.flag_defines(build_env.get('BUILD_FLAGS', ()), build_env.get('CPPDEFINES', ()))
    stm32 = role._enabled(flags.get(FLAG))
    nrf52 = role._enabled(flags.get(NRF52_FLAG))
    if not stm32 and not nrf52:
        return False
    target = build_env.get('PIOENV')
    platform = build_env.PioPlatform().name
    mcu = str(build_env.BoardConfig().get('build.mcu', '')).lower()
    rak4631_full = False
    if nrf52:
        rak4631_full = (target == 'RAK_4631_companion_radio_full'
                        and all(role._enabled(flags.get(name)) for name in
                                ('RAK_4631', 'MESHCORE_REQUIRES_COMPANION_RADIO_FULL')))
        display = NRF52_DISPLAY_PROFILES.get(target)
        display_full = (display and role._enabled(flags.get(display[0]))
                        and role._enabled(flags.get('COMPANION_RADIO_FULL'))
                        and str(flags.get('OTA_VARIANT', '')).strip('"\'') == display[1])
        qualified = (not stm32 and platform == 'nordicnrf52' and mcu == 'nrf52840'
                     and role._enabled(flags.get('NRF52_PLATFORM'))
                     and (rak4631_full or display_full or role.rak3401_full_size_variant(target, flags)
                          or role.x1_full_size_variant(target, flags)))
    else:
        qualified = (platform == 'ststm32' and mcu == TARGETS.get(target)
                     and all(role._enabled(flags.get(name)) for name in
                             ('STM32_PLATFORM', 'STM32WL_COMPANION_COMPACT_UNSUPPORTED_AGC',
                              'MESH_CLI_SHARE_REPLY_COPIES')))
    sources = build_env.get('SRC_FILTER')
    if sources is None:
        sources = build_env.GetProjectOption('build_src_filter', '')
    companion = ('../examples/companion_radio/main.cpp', role.COMPANION_SOURCES[0])
    if (not qualified
            or not all(role.source_selected(sources, source) for source in companion)
            or any(role.source_selected(sources, source) for source in role.ROLE_SOURCES + role.COMPANION_SOURCES[1:])):
        raise ValueError('packed CLI replies require an exact reviewed Companion recipe')
    root = Path(build_env.subst('$PROJECT_DIR')).resolve()
    if root != ROOT.resolve():
        raise ValueError('packed CLI sources must come from the qualified project')
    pocket_ota = (nrf52 and role.mesh_pocket_full_size_variant(target, flags)
                  and role._enabled(flags.get('MESH_CLI_SHARE_ERROR_PREFIXES')))
    directory = _install_header(build_env,
        'nrf52-packed-cli' if nrf52 else 'stm32-packed-cli',
        generated_header(nrf52=nrf52, rak4631_ota=rak4631_full or pocket_ota))

    def replace(env, node):
        original = Path(node.srcnode().get_abspath()).resolve()
        try:
            relative = original.relative_to(root).as_posix()
        except ValueError:
            return node
        if relative not in SOURCES:
            return node
        content = patched_source(relative, original.read_text(encoding='utf-8'), nrf52=nrf52)
        return _private_object(env, original, directory / relative, content)

    for name in ('MyMesh.cpp', 'RadioProfileCLI.cpp', 'CommonRadioPrefs.cpp'):
        build_env.AddBuildMiddleware(replace, '*' + name)
    print(('nRF52' if nrf52 else 'STM32') + ' Companion CLI: reviewed byte-identical packed literals')
    return True


def _install_header(build_env, name, content):
    directory = Path(build_env.subst('$BUILD_DIR')) / name
    directory.mkdir(parents=True, exist_ok=True)
    header = directory / 'Stm32PackedCliRepliesGenerated.h'
    if not header.exists() or header.read_text(encoding='utf-8') != content:
        header.write_text(content, encoding='utf-8')
    build_env.Append(CPPPATH=[str(directory)])
    return directory


if 'Import' in globals():
    Import('env')
    role = _load('mesh_stm32_lifetime_role', SCRIPT_DIR / 'nrf52_flash_trim.py')
    lifetime = _load('mesh_stm32_lifetime', SCRIPT_DIR / 'stm32_mini_program_lifetime.py')
    lifetime.install(env, role)
    install(env)
