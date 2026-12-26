// RetroAchievements nennt eine nicht unterstuetzte ROM-Fassung
// "Unsupported Game Version (Name)".
#pragma once

#include <string>

namespace rawnes_esp {

// true: name enthaelt danach nur den Namen (leer, wenn keiner dabei steht).
inline bool FassungNichtUnterstuetzt(std::string* name) {
    const std::string kopf = "Unsupported Game Version";
    if (name->compare(0, kopf.size(), kopf) != 0) return false;
    const size_t ab = name->find('('), bis = name->rfind(')');
    *name = ab != std::string::npos && bis != std::string::npos && bis > ab ? name->substr(ab + 1, bis - ab - 1) : std::string();
    return true;
}

}  // namespace rawnes_esp
