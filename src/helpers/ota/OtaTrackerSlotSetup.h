#pragma once

#include "OtaTrackerSlotReport.h"
#include "OtaDualBoot.h"
#include <stdio.h>
#include <string.h>
#if defined(MOTA_X1_LFS_SLOTS)
#include "OtaStoreX1Slots.h"
#elif defined(MOTA_T1000_MANUAL_SLOTS)
#include "OtaTrackerSlots.h"
#endif

namespace mesh { namespace ota {

inline TrackerSlotReport tracker_slot_report(bool scan) {
#ifdef MOTA_X1_LFS_SLOTS
  return x1_boot_slot_probe(scan);
#else
  return t1000_boot_slot_probe(scan);
#endif
}

inline const char* tracker_slot_state_name(TrackerSlotState state) {
  switch (state) {
    case TrackerSlotState::Unchecked: return "unchecked";
    case TrackerSlotState::Ready: return "ready";
    case TrackerSlotState::Owned: return "owned";
    case TrackerSlotState::Occupied: return "occupied";
    case TrackerSlotState::NoRoom: return "full";
    default: return "unavailable";
  }
}

// A normal discovery reads metadata only. The explicit check may scan the
// whole chip. Only setup is allowed to allocate, and retries are idempotent.
inline bool handle_tracker_slot_setup(const char* command, char* reply) {
  const bool setup = !strcmp(command, "slots setup");
  const bool check = !strcmp(command, "slots check");
  if (!setup && !check && strcmp(command, "slots")) return false;
#ifdef MOTA_T1000_MANUAL_SLOTS
  TrackerSlotReport report = setup ? t1000_boot_slot_setup() : tracker_slot_report(check);
#else
  TrackerSlotReport report = tracker_slot_report(check || setup);
  if (setup && report.state == TrackerSlotState::Ready) {
    const bool success = x1_boot_slot_claim(report.slotBytes);
    report = tracker_slot_report(false);
    if (!success || report.state != TrackerSlotState::Owned) {
      strcpy(reply, "ERR could not verify slot reservation");
      return true;
    }
  }
#endif
  bool loader = ota_tracker_bootloader_ready();
#ifdef MOTA_T1000_MANUAL_SLOTS
  if (report.state == TrackerSlotState::Owned && t1000_owned_slots_need_deflate())
    loader = ota_t1000_slot_deflate_supported();
#elif defined(MOTA_X1_LFS_SLOTS)
  if (report.state == TrackerSlotState::Owned && x1_owned_slots_need_deflate())
    loader = ota_x1_slot_deflate_supported();
#endif
  if (setup && loader && report.state == TrackerSlotState::Owned && !ota_dual_boot_prepare_journal()) {
    strcpy(reply, "ERR boot journal unavailable");
    return true;
  }
  if (!setup && !check && loader && report.state == TrackerSlotState::Owned) return false;
  snprintf(reply, 150, "SLOTSPACE1 state=%s capacity=%lu free=%lu slot=%lu loader=%u",
           tracker_slot_state_name(report.state), (unsigned long)report.capacity,
           (unsigned long)report.free, (unsigned long)report.slotBytes, loader ? 1u : 0u);
  return true;
}

} }
