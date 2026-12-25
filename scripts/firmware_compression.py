"""Select CLI and TFT flash savings by compiled sources, independent of board IDs."""

import importlib.util
from pathlib import Path


SCRIPT_DIR = Path(__file__).resolve().parent if '__file__' in globals() else Path('scripts').resolve()


def _load(name):
    spec = importlib.util.spec_from_file_location(name, SCRIPT_DIR / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


policy = _load('nrf52_flash_trim')

# Keep the checked dictionaries for Full, Mini and prefix-sharing builds.
# Their middleware already owns some of the same translation units.
DEDICATED = ('MESH_NRF52_COMPANION_CLI_PACKING', 'MESH_STM32_COMPANION_CLI_PACKING',
             'MESH_STM32_MINI_CLI_PACKING', 'MESH_REPEATER_CLI_PACKING',
             'MESH_CLI_SHARE_ERROR_PREFIXES')
REPLY_SOURCES = (
    'helpers/CommonCLI.cpp', 'helpers/CommonCLI_Emergency.cpp',
    'helpers/CommonCLI_Management.cpp', 'helpers/RadioProfileCLI.cpp',
    'helpers/ota/OtaCli.cpp', '../examples/simple_repeater/MyMesh.cpp',
    '../examples/simple_room_server/MyMesh.cpp', '../examples/simple_sensor/SensorMesh.cpp',
    '../examples/companion_radio/MyMesh.cpp', '../examples/companion_radio/main.cpp',
)


def direct_reply_sources(src_filter, values):
    if (not policy._enabled(values.get('MESH_CLI_PACKING', '1'))
            or not policy._enabled(values.get('MESH_NRF52_CLI_PACKING', '1'))
            or any(key in values for key in DEDICATED)
            or not policy.source_selected(src_filter, 'helpers/Stm32PackedCliReplies.cpp')):
        return []
    return [path[3:] if path.startswith('../') else 'src/' + path
            for path in REPLY_SOURCES if policy.source_selected(src_filter, path)]


def install(env):
    if env.get('MESH_COMPRESSION_INSTALLED'):
        return
    env['MESH_COMPRESSION_INSTALLED'] = True
    sources = env.get('SRC_FILTER', ())
    values = policy.flag_defines(env.get('BUILD_FLAGS', ()), env.get('CPPDEFINES', ()))
    if any(not policy._enabled(values.get(flag, '1'))
           for flag in ('MESH_NRF52_FLASH_TRIM', 'MESH_NRF52_COMPANION_TRIM')):
        return

    # Apply the same library setup to both sides of the sprite API. Keep
    # other display drivers and their font sets independent of this choice.
    if (values.get('DISPLAY_CLASS') == 'ST7735Display'
            and policy.source_selected(sources, 'helpers/ui/ST7735Display.cpp')
            and policy._enabled(values.get('MESH_TFT_FONT_TRIM', '1'))):
        env.AppendUnique(CPPDEFINES=[('MESH_TFT_GLCD_ONLY', 1)])
        env.AddBuildMiddleware(policy.trim_tft_library, '*TFT_eSPI*/*.cpp')

    files = direct_reply_sources(sources, values)
    if files:
        shared = policy.is_rak_repeater(env.BoardConfig().get('build.mcu', ''), sources, values)
        shared = shared and policy._enabled(values.get('MESH_CLI_SHARE_REPLIES', '1'))
        codec = _load('stm32_companion_packed_cli')
        formats = policy._enabled(values.get('MESH_CLI_PACK_FORMATS', '0'))
        env['MESH_DIRECT_REPLIES_ACTIVE'] = codec.install_direct_replies(env, files, shared, pack_formats=formats)


if 'Import' in globals():
    Import('env')
    install(env)
