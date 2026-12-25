#include <helpers/ota/OtaSelf.h>

// Only host-provided images are available. The application slot also contains
// recovery data, so it must never be exposed as a self-hosted image.
namespace mesh::ota {
bool ota_self_firmware(SelfFwInfo& out) { out = {}; return false; }
bool ota_self_firmware_for_display(SelfFwInfo& out) { return ota_self_firmware(out); }
bool ota_self_read(uint32_t, uint8_t*, uint32_t) { return false; }
bool ota_serve_self(OtaContext&, uint32_t) { return false; }
}
