#include "OtaTrackerStage.cpp"
#include "OtaHybridHandoff.h"
#include <cstdlib>
extern "C" void* pvPortMalloc(size_t n) { return malloc(n); }
extern "C" void vPortFree(void* p) { free(p); }
using namespace mesh::ota;
namespace stage = mesh::ota::tracker_stage;

int main() {
  int client = 0, other = 0;
  memset(nor::bytes, 255, nor::capacity);
  nor::bytes[nor::capacity - 1] = 1;
  assert(!stage::begin(&client)); // never format foreign data
  assert(nor::bytes[nor::capacity - 1] == 1);
  nor::bytes[nor::capacity - 1] = 255;
  assert(!stage::reopen(&client)); // no initialization during a probe
  assert(stage::begin(&client));
  assert(!stage::begin(&other));
  uint8_t data[65573], out[sizeof data];
  for (unsigned i = 0; i < sizeof data; ++i) data[i] = i * 31 + (i >> 8);
  // A delayed first page, an out-of-order block and a checkpoint.
  assert(stage::write(&client, 4096, data + 4096, 32768));
  assert(stage::write(&client, 0, data, 4096));
  assert(stage::sync(&client));
  stage::close(&client);
#if defined(T1000_E)
  nor::bytes[t1000_slots::first] = 42;
#endif
  assert(stage::reopen(&client));
  assert(stage::write(&client, 36864, data + 36864, sizeof(data) - 36864));
  assert(stage::write(&client, 8100, data + 8100, 1024));
  uint32_t head;
  assert(stage::head(&client, sizeof data, head));
  assert(stage::read(&client, 0, out, sizeof out) && !memcmp(out, data, sizeof out));
  uint8_t auth[72], hash[32] = {};
  assert(mota_hybrid_auth_encode(auth, sizeof data, head, sizeof data, 0, hash, MOTA_TRACKER_STAGE));
  assert(mota_hybrid_auth_valid(auth));
  auth[14] ^= 3;
  assert(!mota_hybrid_auth_valid(auth));
  assert(stage::discard(&client));
  assert(!stage::reopen(&client));
#if defined(T1000_E)
  assert(nor::bytes[t1000_slots::first] == 42);
#endif
  nor::present = false;
  assert(!stage::begin(&client));
}
