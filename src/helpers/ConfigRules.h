#pragma once

#include "ConfigPage.h"
#include "FloodRuleCLI.h"

namespace mesh {
namespace config {

template<typename Entry>
bool exportRules(Page& page, const Entry* entries, unsigned count) {
  if (!entries || !count) return false;
  // A stored row can exceed the single-reply limit (quoted sender/text,
  // long path and scopes). Reuse the public formatter, including its
  // channel-key fingerprints, and never send a truncated setter.
  char row[640];
  for (unsigned i = 0; i < count && !page.done(); ++i) {
    if (!entries[i].active) continue;
    if (!FloodRuleCLI::formatCompact(row, sizeof(row), i + 1, entries[i])) return false;
    page.add(Rule, row + sizeof("set fr.") - 1);
  }
  return true;
}

} // namespace config
} // namespace mesh
