// OSSC display: empty variant for builds without the OSSC part.
// The firmware works the same, only nothing appears in the TV picture.
#include "basis/ossc.h"
#include "basis/nachricht.h"

namespace basis {

void OsscListe(const std::string& spiel, const std::vector<OsscEintrag>&) { NachrichtSpiel(spiel); }
void OsscStarten() {}
void OsscZeigen(const std::string&, const std::string&, int) {}
void OsscFortschritt(int, const std::string&) {}
void OsscMeldung(const std::string&, const std::string&, bool) {}

}  // namespace basis
