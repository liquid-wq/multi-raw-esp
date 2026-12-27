// OSSC display: empty variant for builds without the OSSC part.
// The firmware works the same, only nothing appears in the TV picture.
#include "basis/ossc.h"

namespace basis {

void OsscListe(const std::string&, const std::vector<OsscEintrag>&) {}
bool OsscDa() { return false; }
void OsscStarten() {}
void OsscZeigen(const std::string&, const std::string&, int) {}
void OsscFortschritt(int, const std::string&) {}
void OsscMeldung(const std::string&, const std::string&, bool) {}
void OsscAbloesen(const std::string&) {}

}  // namespace basis
