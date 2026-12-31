#pragma once

#include <stddef.h>
#include <string.h>

namespace mesh {
namespace debugFormat {

// Store one byte and a literal suffix per call site. Expand only after the
// USB logging gate, before printf sees the format or any of its arguments.
constexpr const char* prefixes[] = {
    "DEBUG: DataStore: ", "DEBUG: RadioLibWrapper: ",
    "DEBUG: %s Mesh::onRecvPacket(): ", "DEBUG: %s Dispatcher::checkRecv(): ",
    "DEBUG: %s Dispatcher::startOutboundTransmit(): ", "DEBUG: %s Dispatcher::",
    "DEBUG: %s ", "DEBUG: onAdvertRecv: ", "DEBUG: onGroupDataRecv: dropping ",
    "DEBUG: CustomLFS: ", "DEBUG: Contact ", "DEBUG: "
};
constexpr size_t capacity = 160;

// The last entry matches every debug macro. Only literals reach this code.
constexpr size_t prefix(const char* text, size_t i = 0) {
  return __builtin_strncmp(text, prefixes[i], __builtin_strlen(prefixes[i])) == 0
      ? i : prefix(text, i + 1);
}

// C++11 equivalent of constructing the suffix with an index sequence.
template <size_t... I> struct Indices {};
template <size_t N, size_t... I> struct MakeIndices : MakeIndices<N - 1, N - 1, I...> {};
template <size_t... I> struct MakeIndices<0, I...> : Indices<I...> {};

template <size_t N> struct Packed { char bytes[N]; };

template <size_t Id, size_t... I>
constexpr Packed<1 + sizeof...(I)> pack(const char* text, Indices<I...>) {
  return {{char(Id), text[__builtin_strlen(prefixes[Id]) + I]...}};
}

inline void expand(char (&out)[capacity], const char* packed) {
  const char* start = prefixes[static_cast<unsigned char>(packed[0])];
  strcpy(out, start);
  strcpy(out + strlen(start), packed + 1);
}

}  // namespace debugFormat
}  // namespace mesh

#define MESH_PACKED_DEBUG(F, ...) do { \
  static_assert(sizeof("DEBUG: " F) <= mesh::debugFormat::capacity, "debug format too long"); \
  constexpr auto meshDebugId = mesh::debugFormat::prefix("DEBUG: " F); \
  static constexpr auto meshDebugText = mesh::debugFormat::pack<meshDebugId>("DEBUG: " F, \
      mesh::debugFormat::MakeIndices<sizeof("DEBUG: " F) - __builtin_strlen(mesh::debugFormat::prefixes[meshDebugId])>{}); \
  mesh::nrf52PackedDebugPrintf(meshDebugText.bytes, ##__VA_ARGS__); \
} while (0)
