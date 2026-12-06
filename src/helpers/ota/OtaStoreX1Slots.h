#pragma once
#include "OtaTrackerSlotReport.h"

namespace mesh { namespace ota {
class OtaStore;
struct OtaBootSlot;

void x1_boot_slot_filesystem_mounted(bool mounted);
TrackerSlotReport x1_boot_slot_probe(bool scan);
bool x1_boot_slot_claim(uint32_t slotBytes);
OtaStore* x1_boot_slot_store();
bool x1_owned_slots_need_deflate();
void x1_boot_slot_saved(const OtaBootSlot slots[2]);
} }
