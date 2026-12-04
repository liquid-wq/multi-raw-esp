// Sprachschicht fuer das Geraet.
//
// Gleiche Schnittstelle wie core/i18n.h in RAW-TURN, aber ohne
// Uebersetzungstabelle: Das Geraet hat keinen Bildschirm, seine Meldungen
// gehen nur ins serielle Protokoll. Der deutsche Text bleibt, wie er ist.
#pragma once

namespace i18n {

inline const char* T(const char* de) { return de; }

}  // namespace i18n

#define TK(de) (de)

using i18n::T;
