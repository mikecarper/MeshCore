/* Called only by the application thread. MeshCore stores human byte order,
 * Zephyr stores little endian. Keep bonds tied to their local identity. */
static bt_addr_le_t local, allowed;
static bool custom;
static atomic_t restricted;

static bt_addr_le_t identity(uint8_t type, const uint8_t bytes[6])
{
    bt_addr_le_t addr = { .type = type };
    for (unsigned i = 0; i < 6; i++) addr.a.val[i] = bytes[5 - i];
    return addr;
}

int mc_ble_configure_identity(const uint8_t *address, uint8_t peer_type, const uint8_t *peer)
{
    if (atomic_get(&started)) return -EALREADY;
    if (address) {
        local = identity(BT_ADDR_LE_RANDOM, address);
        if (!BT_ADDR_IS_STATIC(&local.a)) return -EINVAL;
        custom = true;
    }
    if (peer) {
        if (peer_type != 1 && peer_type != 2) return -EINVAL;
        allowed = identity(peer_type == 1 ? BT_ADDR_LE_PUBLIC : BT_ADDR_LE_RANDOM, peer);
        atomic_set(&restricted, 1);
    }
    return 0;
}

static int apply_peer(const bt_addr_le_t *peer)
{
    if (!bt_le_bond_exists(BT_ID_DEFAULT, peer)) return -ENOENT;
    int rc = bt_le_filter_accept_list_clear();
    if (!rc) rc = bt_le_filter_accept_list_add(peer);
    if (!rc) {
        allowed = *peer;
        bt_set_bondable(false);
        atomic_set(&restricted, 1);
    }
    return rc;
}

static int load_identity(void)
{
    bt_addr_le_t current, previous;
    size_t count = 1;
    bt_id_get(&current, &count);
    if (!count || (custom && !bt_addr_le_eq(&local, &current))) return -EADDRNOTAVAIL;
    const char *path = "mesh/identity";
    ssize_t n = settings_load_one(path, &previous, sizeof(previous));
    if (n < 0 && n != -ENOENT) return n;
    if (n != sizeof(previous) || !bt_addr_le_eq(&previous, &current)) {
        /* Existing native builds only used the factory identity. */
        if (n > 0 || custom) {
            int rc = bt_unpair(BT_ID_DEFAULT, BT_ADDR_LE_ANY);
            if (rc) return rc;
        }
        int rc = settings_save_one(path, &current, sizeof(current));
        if (rc) return rc;
    }
    return atomic_get(&restricted) ? apply_peer(&allowed) : 0;
}
