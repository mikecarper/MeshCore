#pragma once

#include <stdint.h>
#include <string.h>

namespace mesh {

struct RoomLoginAuthorization {
  bool accepted;
  uint8_t role;
  bool shared_reader;
};

// Empty or absent configured passwords disable that credential. The request
// and configured strings must be terminated by the caller's protocol/prefs
// parser before authorization; a missing request never matches a credential.
inline bool roomLoginPasswordMatches(const char* requested,
                                     const char* configured) {
  return requested != NULL && configured != NULL && configured[0] != 0
      && strcmp(requested, configured) == 0;
}

// Admin credentials can override an assigned role. Preserve all other known
// non-guest roles, including delegated roles. A cached public guest can join
// as an authenticated reader by supplying the read-only password.
inline RoomLoginAuthorization authorizeRoomLogin(
    const char* requested_password,
    const char* admin_password,
    const char* guest_password,
    const char* read_only_password,
    bool has_acl_identity,
    uint8_t stored_permissions,
    bool allow_read_only,
    uint8_t role_mask,
    uint8_t guest_role,
    uint8_t read_only_role,
    uint8_t read_write_role,
    uint8_t admin_role) {
  if (roomLoginPasswordMatches(requested_password, admin_password)) {
    return {true, static_cast<uint8_t>(admin_role & role_mask), false};
  }
  const uint8_t guest = guest_role & role_mask;
  const uint8_t stored_role = stored_permissions & role_mask;
  if (has_acl_identity && stored_role != guest) {
    return {true, stored_role, false};
  }
  if (roomLoginPasswordMatches(requested_password, read_only_password)) {
    return {true, static_cast<uint8_t>(read_only_role & role_mask), true};
  }
  if (has_acl_identity) {
    return {true, guest, false};
  }
  if (roomLoginPasswordMatches(requested_password, guest_password)) {
    return {true, static_cast<uint8_t>(read_write_role & role_mask), false};
  }
  return {allow_read_only, guest, false};
}

} // namespace mesh
