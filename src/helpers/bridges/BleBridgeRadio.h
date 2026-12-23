#pragma once

#include "BleBridgeProtocol.h"

namespace mesh { namespace blebridge { namespace radio {

// Single owner on the mesh loop. The platform GAP callback only publishes
// complete advertisements and radio completion events.
bool start(bool coded);
bool stop();
bool running();
bool busy();
bool send(const Frame& frame);
bool receive(Frame& frame);
uint32_t dropped();
bool otaActive();
}}}
