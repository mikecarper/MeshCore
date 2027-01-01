"""Align reviewed CustomLFS QSPI buffers in private build copies.

The nRF52840 QSPI driver rejects non-word-aligned EasyDMA addresses. uint8_t
static arrays only guarantee byte alignment; unrelated code/layout changes
can silently break mounting. Retain all three original pools and their size,
allocation lifetime and callbacks. Preserve shared NOR on a failed mount.
Never edit libdeps.
"""
import hashlib
from pathlib import Path

SOURCE_SHA256 = 'b36b21e52480d1c4e56a235d0d9e3d72c4f2141a9d6c46e1781d64dc08180540'
PATCHED_SHA256 = '1d68cf61699e3988c59d9c7e87efb5479caf5391a847bab6c0e502b5593e35dd'
HEADERS = {
    'CustomLFS_QSPIFlash.h': '941596581f9f745b546e60e77e5738548b891d38f1a2830160a50646d6cf7486',
    'CustomLFS.h': '65a2efcf699d6069dd68fd4f19b856a9e0573bda61fa3fc20568951b8d31f52d',
}
ORIGINAL_BUFFERS = '''  static uint8_t read_buffer[256];
  static uint8_t prog_buffer[256];
  static uint8_t lookahead_buffer[32];'''
PATCHED_BUFFERS = '''  // QSPI EasyDMA and the LittleFS word bitmap require word alignment.
  alignas(uint32_t) static uint8_t read_buffer[256];
  alignas(uint32_t) static uint8_t prog_buffer[256];
  alignas(uint32_t) static uint8_t lookahead_buffer[32];'''

# Muzi's Uno/Duo can use 2/8 MB, the Meshtastic Muzi board definition names
# W25Q32JVSS (4 MB), and the Rev01 schematic specifies W25Q128JV (16 MB).
# Match JEDEC. These Winbond parts share the W25Q16JV status/QE and 24-bit
# address commands. Keep the reviewed descriptor's conservative timings.
MUZI_PATCHED_SHA256 = 'abd869a3cea6c34cd39a7b7b06255d8839f5ccb8cec7b13173b98893022331ca'
MUZI_TABLE_ANCHOR = '  // PUYA P25Q16H - Nordic boards\n'
MUZI_LOOKUP_ANCHOR = '  // Look for known chip\n'
MUZI_MOUNT_BLOCK = '''    Serial.println("Mount failed, formatting...");
    if (!format()) {
      Serial.println("Format failed!");
      return false;
    }
    if (!Adafruit_LittleFS::begin(&_lfs_config)) {
      Serial.println("Mount failed after format!");
      return false;
    }
    Serial.println("Formatted and mounted");'''
MUZI_SAFE_MOUNT_BLOCK = '''    // Older images mounted unrecognized parts with a 1 MB fallback geometry.
    // A successful mount verifies that old layout; retain it without erasing
    // or enlarging a live filesystem. Physical capacity remains JEDEC-derived.
    _lfs_config.block_count = 1048576UL / _sector_size;
    _flash_total_size = 1048576UL;
    if (Adafruit_LittleFS::begin(&_lfs_config)) {
      Serial.println("Muzi QSPI: retained existing 1 MB filesystem");
      return true;
    }
    _configure_lfs();

    // Fresh boards may initialize their full capacity, but only after every
    // byte is proven erased. Any stored byte, failed read, or elapsed budget
    // preserves the media. Aligned chunks meet EasyDMA's RAM contract.
    const auto* identified = _chip;
    alignas(uint32_t) uint32_t erased[256];
    const uint32_t scan_started = millis();
    for (uint32_t address = 0; address < _total_size; address += sizeof(erased)) {
      memset(erased, 0, sizeof(erased));
      if (uint32_t(millis() - scan_started) >= 60000UL ||
          !qspiRead(address, erased, sizeof(erased))) {
        Serial.println("Muzi QSPI: erase check failed; preserving stored data");
        return false;
      }
      for (uint32_t word : erased) {
        if (word != 0xffffffffUL) {
          Serial.println("Muzi QSPI: unmounted data preserved");
          return false;
        }
      }
      if ((address & 4095UL) == 0) delay(1);
    }
    if (uint32_t(millis() - scan_started) >= 60000UL ||
        !detectChip() || !identified || _chip != identified) return false;
    if (!format() || !Adafruit_LittleFS::begin(&_lfs_config)) {
      Serial.println("Muzi QSPI: blank filesystem initialization failed");
      return false;
    }
    Serial.println("Muzi QSPI: initialized blank filesystem");'''

MACRONIX_PATCHED_SHA256 = 'ea59723882ce1b7fd1b10aa44f9a00afa36e77930384d3f9cf511ca783bd8e46'
MACRONIX_DESCRIPTOR_START = '  // Macronix MX25R1635F - Thinknode M1 / Lilygo T-Echo\n'
MACRONIX_DESCRIPTOR_END = '// Zetta ZD25WQ16BUIGR - Ultra Low Power 16Mb Flash\n'
# The default transform covers all CustomLFS parts, including Winbond, GD,
# Zetta and Puya. No JEDEC fallback may mount or erase an unknown chip.
MACRONIX_RECOVERY_MOUNT = MUZI_SAFE_MOUNT_BLOCK.replace('Muzi QSPI:', 'QSPI:')


def patched_macronix_source(source):
    source = source.replace('\r\n', '\n')
    if digest(source) == MACRONIX_PATCHED_SHA256:
        return source
    source = patched_source(source)
    start = source.index(MACRONIX_DESCRIPTOR_START)
    end = source.index(MACRONIX_DESCRIPTOR_END, start)
    descriptor = source[start:end]
    # MX25R6435F uses the same single-lane command path and 4 KiB/256-byte
    # geometry as the existing MX25R1635F. Its JEDEC ID is C2 28 17.
    larger = (descriptor.replace('MX25R1635F - Thinknode M1 / Lilygo T-Echo', 'MX25R6435F - LilyGo T-Impulse Plus')
              .replace('"MX25R1635F"', '"MX25R6435F"')
              .replace('0xC2, 0x28, 0x15', '0xC2, 0x28, 0x17')
              .replace('2097152,                  // 2MB', '8388608,                  // 8 MiB'))
    source = source[:end] + larger + source[end:]
    source = source.replace('  return true;  // Continue with defaults',
                            '  return false;  // Preserve unrecognized QSPI storage')
    source = source.replace(MUZI_MOUNT_BLOCK, MACRONIX_RECOVERY_MOUNT)
    if digest(source) != MACRONIX_PATCHED_SHA256:
        raise RuntimeError('Macronix QSPI: unexpected transform result')
    return source


def patched_muzi_source(source):
    source = source.replace('\r\n', '\n')
    if digest(source) == MUZI_PATCHED_SHA256:
        return source
    source = patched_source(source)
    if any(source.count(anchor) != 1 for anchor in
           (MUZI_TABLE_ANCHOR, MUZI_LOOKUP_ANCHOR, MUZI_MOUNT_BLOCK)):
        raise RuntimeError('Muzi QSPI: changed reviewed descriptor or mount policy')
    start = source.index('  // Winbond W25Q16JV - Very common\n')
    end = source.index(MUZI_TABLE_ANCHOR)
    descriptor = source[start:end]
    additions = []
    for capacity, size, name in (('0x16', '4194304', 'W25Q32JV'),
                                 ('0x17', '8388608', 'W25Q64JV'),
                                 ('0x18', '16777216', 'W25Q128JV')):
        additions.append(descriptor.replace('W25Q16JV', name)
                         .replace('0xEF, 0x40, 0x15', '0xEF, 0x40, ' + capacity)
                         .replace('2097152,              // 2MB', size + ',              // bytes'))
    source = source.replace(MUZI_TABLE_ANCHOR, ''.join(additions) + MUZI_TABLE_ANCHOR)
    guard = '''  // Accept only exact reviewed Muzi flash identities. Unknown parts must
  // not mount a smaller fallback filesystem or trigger automatic formatting.
  const bool supported =
      (jedec_id[0] == 0xEF && jedec_id[1] == 0x40 &&
       jedec_id[2] >= 0x15 && jedec_id[2] <= 0x18) ||
      (jedec_id[0] == 0xC8 && jedec_id[1] == 0x40 && jedec_id[2] == 0x17);
  if (!supported) {
    Serial.println("Unsupported Muzi QSPI flash; preserving stored data");
    return false;
  }

'''
    source = source.replace(MUZI_LOOKUP_ANCHOR, guard + MUZI_LOOKUP_ANCHOR)
    source = source.replace('  return true;  // Continue with defaults',
                            '  return false;  // Never guess Muzi flash geometry')
    source = source.replace(MUZI_MOUNT_BLOCK, MUZI_SAFE_MOUNT_BLOCK)
    if digest(source) != MUZI_PATCHED_SHA256:
        raise RuntimeError('Muzi QSPI: unexpected transform result')
    return source


def muzi_capacity_guard(build_env):
    defines = dict((item[0], str(item[1])) if isinstance(item, (tuple, list))
                   else (item, '1') for item in build_env.get('CPPDEFINES', []))
    enabled = defines.get('MESH_MUZI_QSPI_CAPACITY_GUARD')
    if enabled is None or enabled == '0':
        return False
    if enabled != '1' or defines.get('MUZI_BASE') != '1':
        raise RuntimeError('Muzi QSPI capacity guard requires its reviewed board recipe')
    return True


def digest(source):
    return hashlib.sha256(source.encode('ascii')).hexdigest()


def patched_source(source):
    source = source.replace('\r\n', '\n')
    fingerprint = digest(source)
    if fingerprint == PATCHED_SHA256:
        return source
    if fingerprint != SOURCE_SHA256 or source.count(ORIGINAL_BUFFERS) != 1:
        raise RuntimeError('nRF52 QSPI DMA fix: changed reviewed CustomLFS source; review dependency update')
    result = source.replace(ORIGINAL_BUFFERS, PATCHED_BUFFERS, 1)
    if digest(result) != PATCHED_SHA256:
        raise RuntimeError('nRF52 QSPI DMA fix: unexpected transform result')
    return result


def write_if_changed(path, content):
    if not path.exists() or path.read_text(encoding='ascii') != content:
        path.write_text(content, encoding='ascii', newline='\n')


def patched_x1_source(source):
    source = patched_source(source)
    if source.count(MUZI_MOUNT_BLOCK) != 1:
        raise RuntimeError('X1 QSPI: changed mount policy')
    # LittleFS bypasses its aligned caches for whole program/read units. Slot
    # reservation uses flash-resident padding; compressed records and incoming
    # Companion frames may begin at an odd address. EasyDMA requires aligned RAM.
    for call, fallback in (
        ('fs->qspiWrite(addr, buffer, size)', '''
  if (!nrfx_is_in_ram(buffer) || !nrfx_is_word_aligned(buffer)) {
    alignas(uint32_t) uint8_t chunk[256];
    const uint8_t* bytes = static_cast<const uint8_t*>(buffer);
    for (uint32_t pos = 0; pos < size;) {
      uint32_t count = size - pos < sizeof(chunk) ? size - pos : sizeof(chunk);
      memcpy(chunk, bytes + pos, count);
      if (!fs->qspiWrite(addr + pos, chunk, count)) return LFS_ERR_IO;
      pos += count;
    }
    return 0;
  }
'''),
        ('fs->qspiRead(addr, buffer, size)', '''
  if (!nrfx_is_in_ram(buffer)) return LFS_ERR_IO;
  if (!nrfx_is_word_aligned(buffer)) {
    alignas(uint32_t) uint8_t chunk[256];
    uint8_t* bytes = static_cast<uint8_t*>(buffer);
    for (uint32_t pos = 0; pos < size;) {
      uint32_t count = size - pos < sizeof(chunk) ? size - pos : sizeof(chunk);
      if (!fs->qspiRead(addr + pos, chunk, count)) return LFS_ERR_IO;
      memcpy(bytes + pos, chunk, count);
      pos += count;
    }
    return 0;
  }
'''),
    ):
        direct = f'  bool result = {call};'
        if source.count(direct) != 1:
            raise RuntimeError('X1 QSPI: changed LittleFS direct-transfer callback')
        source = source.replace(direct, fallback + direct)
    # detectChip() can run twice. An unknown ID must not reuse the descriptor
    # left by the first successful probe.
    source = source.replace('  return true;  // Continue with defaults',
                            '  return false;  // Preserve unrecognized X1 storage')
    # CustomLFS 0.2.3 normally formats on any mount error, including a FAT
    # volume or a damaged LittleFS volume. Retain factory-blank initialization.
    guard = '''    if (!_chip || _total_size != 8388608UL ||
        _chip->jedec_id[0] != 0xc8 || _chip->jedec_id[1] != 0x40 || _chip->jedec_id[2] != 0x17)
      return false;
    alignas(uint32_t) uint32_t words[256];
    for (uint32_t addr = 0; addr < _total_size; addr += sizeof(words)) {
      memset(words, 0, sizeof(words));
      if (!qspiRead(addr, words, sizeof(words))) return false;
      for (uint32_t word : words) if (word != UINT32_MAX) return false;
      if (!(addr % 4096u)) { yield(); }
    }
    if (!detectChip() || !_chip || _chip->jedec_id[0] != 0xc8 ||
        _chip->jedec_id[1] != 0x40 || _chip->jedec_id[2] != 0x17) return false;
'''
    return source.replace(MUZI_MOUNT_BLOCK, guard + MUZI_MOUNT_BLOCK)


def replace_qspi_source(build_env, node):
    source = Path(node.srcnode().get_abspath())
    if source.name != 'CustomLFS_QSPIFlash.cpp' or source.parent.name != 'src':
        return node
    if any((item[0] if isinstance(item, (tuple, list)) else item) == 'MESH_TRACKER_X1'
           for item in build_env.get('CPPDEFINES', [])):
        patch = patched_x1_source
    else:
        patch = patched_muzi_source if muzi_capacity_guard(build_env) else patched_macronix_source
    patched = patch(source.read_text(encoding='ascii'))
    headers = {}
    for name, expected in HEADERS.items():
        try:
            header = (source.parent / name).read_text(encoding='ascii').replace('\r\n', '\n')
        except (OSError, UnicodeError) as error:
            raise RuntimeError('nRF52 QSPI DMA fix: missing reviewed header') from error
        if digest(header) != expected:
            raise RuntimeError('nRF52 QSPI DMA fix: changed reviewed header; review dependency update')
        headers[name] = header
    destination = Path(build_env.subst('$BUILD_DIR')) / 'patched-nrf52-qspi' / source.name
    destination.parent.mkdir(parents=True, exist_ok=True)
    # Quoted includes bind both headers to this reviewed dependency version.
    for name, header in headers.items():
        write_if_changed(destination.parent / name, header)
    write_if_changed(destination, patched)
    return build_env.File(str(destination))


def install(build_env):
    build_env.AddBuildMiddleware(replace_qspi_source, '*CustomLFS_QSPIFlash.cpp')


if 'Import' in globals():
    Import('env')
    install(env)
