#pragma once

#include <stdint.h>
#include <stddef.h>

class MyMesh;
void nativeDisplayService(MyMesh& mesh, bool bluetooth);
bool nativePeripheralCommand(const char* command, char* reply, size_t capacity);
void nativeRail(bool gps, bool on);
uint32_t nativeGpsBytes();
