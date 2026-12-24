"""Give the pinned Bluefruit DFU service a safe FreeRTOS bootloader handoff.

The original callback selects MSP while its C frame is still on PSP. GCC 14
then emits a stack restore on MSP before reaching the bootloader jump, outside
the nRF52840 SRAM boundary. The fixed peer address also overlaps live application
RAM (including the flash mutex in a Tower BLE build). Stage peer data locally
while reading the bond, then copy it only after masking interrupts in the naked,
nonreturning helper. Keep the B1 protocol and patch only a private build copy.
"""

from pathlib import Path


OLD_HELPER = 'extern "C" void bootloader_util_app_start(uint32_t start_addr);\n'
HELPER_NAME = "mesh_nrf52_dfu_jump"
CLEAN_RESET_DECLARATION = 'extern "C" void meshRegulatorCleanReset() __attribute__((weak));\n'
# Keep both DFU front ends on the same qualified Thumb transition.
_ROOT = Path(__file__).resolve().parents[1] if '__file__' in globals() else Path.cwd()
HELPER = CLEAN_RESET_DECLARATION + (_ROOT / "src/helpers/nrf52/DfuJump.h").read_text(encoding="ascii")


OLD_INTERRUPTS = '''      // Disable all interrupts
      NVIC->ICER[0]=0xFFFFFFFF;
      NVIC->ICPR[0]=0xFFFFFFFF;
#if defined(__NRF_NVIC_ISER_COUNT) && __NRF_NVIC_ISER_COUNT == 2
      NVIC->ICER[1]=0xFFFFFFFF;
      NVIC->ICPR[1]=0xFFFFFFFF;
#endif
'''
INTERRUPTS = '''      // nRF52 has external IRQs in both banks. FreeRTOS system exceptions
      // need separate cleanup: they are not covered by NVIC->ICER/ICPR.
      SysTick->CTRL = 0;
      SysTick->LOAD = 0;
      SysTick->VAL = 0;
      SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
      NVIC->ICER[0] = 0xFFFFFFFF;
      NVIC->ICER[1] = 0xFFFFFFFF;
      NVIC->ICPR[0] = 0xFFFFFFFF;
      NVIC->ICPR[1] = 0xFFFFFFFF;
      __DSB();
      __ISB();
'''
OLD_JUMP = '''      __set_CONTROL(0); // switch to MSP, required if using FreeRTOS
      bootloader_util_app_start(NRF_UICR->NRFFW[0]);
'''
JUMP = '''      // The vector-table SVC above must complete before the helper masks
      // interrupts. B1 and the retained peer record preserve legacy DFU entry.
      // Only a committed handoff is intentional: rejected/aborted DFU remains
      // covered by crash recovery while the application continues running.
      if (meshRegulatorCleanReset) meshRegulatorCleanReset();
      mesh_nrf52_dfu_jump(NRF_UICR->NRFFW[0], peer_data);
'''

OLD_PEER = '''      peer_data_t* peer_data = (peer_data_t*) (0x20007F80UL);
      varclr(peer_data);
'''
PEER = '''      // The retained address can overlap live .bss or heap, including
      // the flash mutex needed by loadBondKey(). Do not touch it here.
      peer_data_t staged_peer;
      peer_data_t* peer_data = &staged_peer;
      varclr(peer_data);
'''
OLD_START = '    if ( request->data[0] == START_DFU )'
START = '    if ( request->len >= 1 && request->data[0] == START_DFU )'

OLD_ACK = '''    reply.params.write.gatt_status = BLE_GATT_STATUS_SUCCESS;
    sd_ble_gatts_rw_authorize_reply(conn_hdl, &reply);
'''
ACK = '''    // SoftDevice requires update for an authorized write. This app-mode
    // characteristic consumes only the opcode. The deferred Bluefruit event
    // copies sizeof(ble_gatts_evt_write_t), not the variable-length tail.
    if (!conn || request->offset || !request->len) {
      reply.params.write.gatt_status = BLE_GATT_STATUS_ATTERR_INVALID_ATT_VAL_LENGTH;
      sd_ble_gatts_rw_authorize_reply(conn_hdl, &reply);
      return;
    }
    reply.params.write.gatt_status = BLE_GATT_STATUS_SUCCESS;
    reply.params.write.update = 1;
    reply.params.write.len = 1;
    reply.params.write.p_data = request->data;
    VERIFY_STATUS( sd_ble_gatts_rw_authorize_reply(conn_hdl, &reply), );
'''

OLD_DISCONNECT = '''      Bluefruit.Advertising.restartOnDisconnect(false);
      conn->disconnect();
'''
DISCONNECT = '''      // The ATT response is queued, not yet on air. Allow two connection
      // events (1.25 ms units) before tearing down the SoftDevice. The peer
      // may disconnect after the response, so never reuse conn after delay.
      const uint32_t interval = conn->getConnectionInterval();
      Bluefruit.Advertising.restartOnDisconnect(false);
      delay((interval * 5u + 1u) / 2u + 1u);
      sd_ble_gap_disconnect(conn_hdl, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
'''


def patched_source(source):
    source = source.replace("\r\n", "\n")
    replacements = ((OLD_HELPER, HELPER), (OLD_PEER, PEER),
                    (OLD_ACK, ACK), (OLD_START, START), (OLD_DISCONNECT, DISCONNECT),
                    (OLD_INTERRUPTS, INTERRUPTS),
                    (OLD_JUMP, JUMP))
    if all(new in source and old not in source for old, new in replacements):
        return source
    if any(source.count(old) != 1 for old, _ in replacements):
        raise RuntimeError(
            "nRF52 BLE DFU handoff: unrecognized framework source; "
            "review the framework update before building"
        )
    for old, new in replacements:
        source = source.replace(old, new)
    return source


def replace_framework_source(build_env, node):
    source = Path(node.srcnode().get_abspath())
    if source.name != "BLEDfu.cpp" or source.parent.name != "services":
        return node
    patched = patched_source(source.read_text(encoding="utf-8"))
    build_env.AppendUnique(CPPPATH=[str(source.parent), str(source.parent.parent)])
    destination = Path(build_env.subst("$BUILD_DIR")) / "patched-nrf52-ble" / source.name
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.exists() or destination.read_text(encoding="utf-8") != patched:
        destination.write_text(patched, encoding="utf-8")
    print("nRF52 BLE: private FreeRTOS-safe DFU handoff")
    return build_env.File(str(destination))


if "Import" in globals():
    Import("env")
    env.AddBuildMiddleware(replace_framework_source, "*BLEDfu.cpp")
