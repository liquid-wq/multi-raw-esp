#include "fxpak_esp.h"

#include <algorithm>
#include <cstdio>

#include "esp_rom_md5.h"
#include "esp_timer.h"

namespace rawsnes_esp {

namespace {
// Laenger bleibt keine Antwort aus, die noch kommt; danach gilt sie als verloren.
constexpr int64_t kAusstehendMaxMs = 10000;
// Grosszuegig: reisst ein Befehl beim Senden mittendrin ab, geraet der
// Empfang des Moduls aus dem Takt.
constexpr int kSendenMs = 5000;

int64_t JetztMs() { return esp_timer_get_time() / 1000; }
}  // namespace

size_t FxPak::LiesBis(uint8_t* ziel, size_t n, int ms) {
    const int64_t ende = JetztMs() + ms;
    size_t da = 0;
    while (da < n) {
        const int64_t rest = ende - JetztMs();
        if (rest <= 0) break;
        const int r = l_.Lesen(ziel + da, n - da, (int)rest);
        if (r < 0) throw FxPakFehler("FXPak: Leitung getrennt");
        if (r == 0) break;
        da += (size_t)r;
    }
    return da;
}

void FxPak::Senden(const fxpak::Paket& p) {
    if (!l_.Schreiben(p.data(), p.size(), kSendenMs)) throw FxPakFehler("FXPak: Senden fehlgeschlagen");
}

bool FxPak::Nachholen(int ms) {
    if (!ausstehendKopf_ && ausstehendDaten_ == 0) return true;
    const int64_t ende = JetztMs() + ms;
    std::vector<uint8_t> puffer(1024);
    while (ausstehendKopf_ || ausstehendDaten_ > 0) {
        if (JetztMs() - ausstehendSeit_ > kAusstehendMaxMs) {
            ausstehendKopf_ = false;  // kommt nicht mehr
            ausstehendDaten_ = 0;
            teil_.clear();
            break;
        }
        const int64_t rest = ende - JetztMs();
        if (rest <= 0) return false;
        const int warte = (int)std::min<int64_t>(rest, 200);
        if (ausstehendKopf_) {
            const size_t alt = teil_.size();
            teil_.resize(fxpak::kBlock);
            const size_t r = LiesBis(teil_.data() + alt, fxpak::kBlock - alt, warte);
            teil_.resize(alt + r);
            if (teil_.size() == (size_t)fxpak::kBlock) {
                const fxpak::Antwort a = fxpak::DeuteAntwort(teil_.data());
                ausstehendKopf_ = false;
                ausstehendDaten_ = a.gueltig ? fxpak::GesendeteBytes(a.laenge, ausstehendBlock_) : 0;
                teil_.clear();
            }
        } else {
            const size_t r = LiesBis(puffer.data(), std::min<size_t>(ausstehendDaten_, puffer.size()), warte);
            ausstehendDaten_ -= (uint32_t)r;
        }
    }
    return true;
}

std::vector<uint8_t> FxPak::Austausch(const fxpak::Paket& p, int datenBlock, uint8_t* kopf, int kopfMs, int datenMs,
                                      fxpak::Antwort* antwort) {
    if (!Nachholen(kopfMs)) throw FxPakBeschaeftigt();
    Senden(p);
    ausstehendSeit_ = JetztMs();
    ausstehendBlock_ = datenBlock;

    uint8_t k[fxpak::kBlock];
    const size_t n = LiesBis(k, fxpak::kBlock, kopfMs);
    if (n < (size_t)fxpak::kBlock) {
        ausstehendKopf_ = true;
        teil_.assign(k, k + n);
        throw FxPakFehler("FXPak: Antwort unvollstaendig");
    }
    const fxpak::Antwort a = fxpak::DeuteAntwort(k);
    if (!a.gueltig) throw FxPakFehler("FXPak: Antwort ohne USBA-Kennung");
    if (kopf) std::copy(k, k + fxpak::kBlock, kopf);
    if (antwort) *antwort = a;

    // Nutzdaten immer vollstaendig abholen, auch bei Fehlermeldung.
    std::vector<uint8_t> d(fxpak::GesendeteBytes(a.laenge, datenBlock));
    const size_t m = d.empty() ? 0 : LiesBis(d.data(), d.size(), datenMs);
    if (m < d.size()) {
        ausstehendDaten_ = (uint32_t)(d.size() - m);
        throw FxPakFehler("FXPak: Daten unvollstaendig");
    }
    return d;
}

fxpak::GeraeteInfo FxPak::Info() {
    uint8_t b[fxpak::kBlock];
    fxpak::Antwort a;
    Austausch(fxpak::BaueInfo(), fxpak::kBlock, b, 3000, 1000, &a);
    if (a.fehler) throw FxPakFehler("FXPak: Info abgelehnt");
    return fxpak::DeuteInfo(b);
}

std::vector<uint8_t> FxPak::Lesen(uint32_t adresse, uint32_t laenge) {
    fxpak::Antwort a;
    std::vector<uint8_t> d = Austausch(fxpak::BaueLesen(fxpak::Raum::Snes, adresse, laenge), fxpak::kBlock,
                                       nullptr, 3000, 2000, &a);
    if (a.fehler) throw FxPakFehler("FXPak: Lesen abgelehnt");
    d.resize(a.laenge < laenge ? a.laenge : laenge);
    return d;
}

std::vector<uint8_t> FxPak::LesenMehrfach(const std::vector<fxpak::Bereich>& bereiche) {
    uint32_t summe = 0;
    for (const auto& b : bereiche) summe += b.laenge;
    fxpak::Antwort a;
    std::vector<uint8_t> d = Austausch(fxpak::BaueLesenMehrfach(fxpak::Raum::Snes, bereiche), fxpak::kKleinBlock,
                                       nullptr, 3000, 1000, &a);
    if (a.fehler || a.laenge != summe) throw FxPakFehler("FXPak: Mehrfach-Lesen abgelehnt");
    d.resize(summe);
    return d;
}

std::optional<std::string> FxPak::KonfigLesen(const std::string& schluessel) {
    fxpak::Antwort a;
    const std::vector<uint8_t> d = Austausch(fxpak::BaueKonfigLesen(schluessel), fxpak::kBlock, nullptr, 3000, 2000, &a);
    if (a.fehler || a.laenge == 0) return std::nullopt;
    size_t n = 0;
    while (n < d.size() && n < a.laenge && d[n] != 0) ++n;
    return std::string(reinterpret_cast<const char*>(d.data()), n);
}

std::string FxPak::DateiHash(const std::string& pfad, uint32_t* groesse) {
    if (!Nachholen(3000)) throw FxPakBeschaeftigt();
    Senden(fxpak::BaueDateiLesen(pfad));
    ausstehendSeit_ = JetztMs();
    ausstehendBlock_ = fxpak::kBlock;

    uint8_t k[fxpak::kBlock];
    const size_t n = LiesBis(k, fxpak::kBlock, 5000);
    if (n < (size_t)fxpak::kBlock) {
        ausstehendKopf_ = true;
        teil_.assign(k, k + n);
        throw FxPakFehler("FXPak: Datei-Antwort unvollstaendig");
    }
    const fxpak::Antwort a = fxpak::DeuteAntwort(k);
    if (!a.gueltig) throw FxPakFehler("FXPak: Datei-Antwort ohne USBA-Kennung");
    const uint32_t gesamt = a.laenge;
    const uint32_t gesendet = fxpak::GesendeteBytes(gesamt, fxpak::kBlock);
    // Gleiche Regel wie RaClient::snes_hash am PC.
    const uint32_t vorspann = (gesamt % 0x2000 == 512) ? 512 : 0;

    md5_context_t md5;
    esp_rom_md5_init(&md5);
    std::vector<uint8_t> block(fxpak::kBlock);
    for (uint32_t o = 0; o < gesendet; o += fxpak::kBlock) {
        const size_t r = LiesBis(block.data(), block.size(), 5000);
        if (r < block.size()) {
            // Der Rest kommt womoeglich noch -- vor dem naechsten Befehl abwarten.
            ausstehendDaten_ = gesendet - o - (uint32_t)r;
            throw FxPakFehler("FXPak: Datei unvollstaendig");
        }
        // Teil dieses Blocks, der zur Datei gehoert und nicht zum Vorspann:
        // [max(o, vorspann), min(o + Block, gesamt)).
        const uint32_t von = o > vorspann ? o : vorspann;
        const uint32_t bis = (o + fxpak::kBlock) < gesamt ? (o + fxpak::kBlock) : gesamt;
        if (von < bis) esp_rom_md5_update(&md5, block.data() + (von - o), bis - von);
    }
    if (a.fehler) throw FxPakFehler("FXPak: Datei nicht lesbar");
    uint8_t digest[16];
    esp_rom_md5_final(digest, &md5);
    char hex[33];
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (groesse) *groesse = gesamt;
    return std::string(hex, 32);
}

}  // namespace rawsnes_esp
