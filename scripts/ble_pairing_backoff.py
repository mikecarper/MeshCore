"""Gate new pairings in private build copies, before exchanging a passkey.

Bluefruit's passkey callback runs after the SoftDevice has accepted pairing.
NimBLE-Arduino's public completion callback omits the SMP failure reason.
Leave the SDK's existing key lookup and re-encryption paths unchanged.
"""
from pathlib import Path


def insert_once(source, anchor, extra, *, after=False):
    if source.count(anchor) != 1:
        raise RuntimeError("BLE pairing gate: unrecognized SDK source, review before building")
    return source.replace(anchor, anchor + extra if after else extra + anchor, 1)


def bluefruit(source):
    return insert_once(source, "      /* Pairing is started, Peer is asking for our info", """
#if defined(BLE_PIN_CODE)
      extern bool meshBlePairingBlocked();
      if (meshBlePairingBlocked()) {
        if (sd_ble_gap_sec_params_reply(conn_hdl, BLE_GAP_SEC_STATUS_REPEATED_ATTEMPTS,
                                        NULL, NULL) != NRF_SUCCESS) {
          sd_ble_gap_disconnect(conn_hdl, BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
        }
        break;
      }
#endif
""")


def nimble(source):
    source = insert_once(source, "    /* XXX: Check connection state; reject if not appropriate. */\n"
                         "    /* XXX: Ensure enough time has passed", """
#if defined(BLE_PIN_CODE)
    extern int mesh_ble_pairing_blocked(void);
    if (mesh_ble_pairing_blocked()) {
        res->sm_err = BLE_SM_ERR_REPEATED;
        res->app_status = BLE_HS_SM_US_ERR(BLE_SM_ERR_REPEATED);
        ble_hs_unlock();
        return;
    }
#endif
""")
    # A rejected request has no pairing procedure and hence no application
    # callback to release the single peripheral connection. Send the normal
    # error first, then disconnect that requester outside the host lock.
    source = insert_once(source, "            ble_sm_pair_fail_tx(conn_handle, res->sm_err);\n"
                         "        }\n\n        ble_hs_unlock();\n", """
#if defined(BLE_PIN_CODE)
        if (res && tx_fail && res->sm_err == BLE_SM_ERR_REPEATED) {
            ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
#endif
""", after=True)
    return insert_once(source, "            ble_gap_pairing_complete_event(conn_handle, res->sm_err);", """
#if defined(BLE_PIN_CODE)
            extern void mesh_ble_pin_rejected(uint8_t reason);
            if (!res->restore && res->app_status != 0) {
                mesh_ble_pin_rejected(res->sm_err);
            }
#endif
""")


def patch_source(build_env, node):
    source = Path(node.srcnode().get_abspath())
    if source.parts[-3:] == ("Bluefruit52Lib", "src", "BLESecurity.cpp"):
        patch = bluefruit
    elif source.parts[-7:] == ("NimBLE-Arduino", "src", "nimble", "nimble", "host", "src", "ble_sm.c"):
        patch = nimble
    else:
        return node
    code = patch(source.read_text(encoding="utf-8"))
    dest = Path(build_env.subst("$BUILD_DIR")) / "ble-pairing" / source.name
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not dest.exists() or dest.read_text(encoding="utf-8") != code:
        dest.write_text(code, encoding="utf-8")
    build_env.AppendUnique(CPPPATH=[str(source.parent)])
    return build_env.File(str(dest))


if "Import" in globals():
    Import("env")
    env.AddBuildMiddleware(patch_source, "*Bluefruit52Lib*BLESecurity.cpp")
    env.AddBuildMiddleware(patch_source, "*NimBLE-Arduino*ble_sm.c")
