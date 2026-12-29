// Ziele von Verweisen (AddAddress) in Bedingungen und Texten.
#pragma once
#include <cstdint>
#include <set>

#include "rc_internal.h"

namespace saturn {

// Bytes, die rcheevos fuer einen Wert dieser Groesse liest.
uint32_t GelesenBytes(uint8_t groesse);
// Alle Stellen, auf die m zeigen kann. false: Sie stehen nicht vorher fest.
bool VerweisZiele(const rc_modified_memref_t& m, std::set<uint32_t>* ziele);

}  // namespace saturn
