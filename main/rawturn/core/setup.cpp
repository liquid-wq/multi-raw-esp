#include "core/setup.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>

#include "core/i18n.h"
#include "core/mailbox.h"
#include "auswertung/praesenz.h"
#include "auswertung/satz_auswertung.h"
#include "md5.h"

extern "C" {
#include "rc_runtime_types.h"
#include "rc_consoles.h"
}

namespace core {

// Schalter zur Fehlersuche, siehe ZeilenBauen(). Standard aus.
bool g_ohne_vektorzeile = false;
bool g_hook_im_wram = false;
SatzTeil g_satz_teil = SatzTeil::Vollstaendig;
bool g_mailbox_verlegt = false;
bool g_nur_zuhoeren = false;

uint32_t MailboxBasis() { return g_mailbox_verlegt ? kMailboxBasisAlt : kMailboxBasis; }
uint32_t HookBasis() {
    if (g_hook_im_wram) return kHookBasisWram;
    return MailboxBasis() + (uint32_t)kCodeOffset;
}
namespace {

// --- Hook-Code ------------------------------------------------------------
//
// Neun Worte SH-2-Code: kuenstlicher Rahmen, Sprung zum BIOS-Handler fuer
// V-Blank-OUT, danach zurueck. Die Watch-Werte schreibt die Saturn-Firmware
// selbst. Im Normalfall (SatzTeil::Vollstaendig) geht dieser Code nicht in den
// Hook-Satz.
//
// Die drei letzten Worte sind Literale: Adresse des Nachlaufs (Ladeadresse
// + 0x10), ungecachte Mailbox-Basis und BIOS-Handler fuer V-Blank-OUT.
const uint32_t kHookWorte[] = {
    0x2f060002u, 0x2f06d004u, 0x2f06d005u, 0x402b50f2u,
    0x60f6002bu, 0x00090009u, 0x023f1010u, 0x223f0000u,
    0x06000846u,
};
constexpr int kHookNachlaufWort = 6;    // kHookBasis + 0x10
constexpr uint32_t kHookNachlaufOffset = 0x10u;
constexpr int kHookMboxWort = 7;        // 0x223f0000
constexpr int kHookHandlerWort = 8;

// ss_config_put() prueft keine Grenzen. Platz ist zwischen SYSINFO+0x0100 und
// den Kategorienamen bei SYSINFO+0x0E80 (Firm_MCU saturn_utils.c, Firm_Saturn
// main.c), also 0xD80 Byte = 432 Adress-/Wert-Paare samt Endmarke. Ein
// Ueberlauf traefe still die Kategorienamen. Etwas Reserve fuer eigene Zeilen
// in saroocfg.txt.
constexpr int kMaxPaare = 420;

std::string Zeile(uint32_t adresse, uint32_t wert) {
    char t[32];
    std::snprintf(t, sizeof(t), "M_%08lx=%08lx", (unsigned long)adresse, (unsigned long)wert);
    return t;
}

std::string Trimme(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}

std::string Feld(const std::string& kopf, size_t off, size_t laenge) {
    if (off + laenge > kopf.size()) return {};
    return Trimme(kopf.substr(off, laenge));
}

const struct { char c; const char* name; } kGebiete[] = {
    {'J', TK("Japan")}, {'T', TK("Asien")}, {'U', TK("USA")}, {'E', TK("Europa")},
    {'B', TK("Brasilien")}, {'K', TK("Korea")}, {'A', TK("Asien (NTSC)")},
    {'L', TK("Lateinamerika")},
};

}  // namespace

bool DeuteDiscKopf(const uint8_t* roh512, DiscKopf* aus) {
    if (!roh512 || !aus) return false;
    const std::string kopf((const char*)roh512, (size_t)kDiscKopfLaenge);
    if (kopf.compare(0, 16, "SEGA SEGASATURN ") != 0) return false;

    aus->produktnummer = Feld(kopf, 0x20, 10);
    aus->version       = Feld(kopf, 0x2A, 6);
    aus->kennung       = kopf.substr(0x20, 16);
    aus->titel         = Feld(kopf, 0x60, 112);
    aus->hersteller    = Feld(kopf, 0x10, 16);
    aus->datum         = Feld(kopf, 0x30, 8);
    aus->gebiete.clear();

    const std::string roh = Feld(kopf, 0x40, 10);
    for (char c : roh) {
        for (const auto& g : kGebiete)
            if (g.c == c) {
                if (!aus->gebiete.empty()) aus->gebiete += ", ";
                aus->gebiete += T(g.name);
            }
    }
    return true;
}

std::string HashAusKopf(const uint8_t* roh512) {
    if (!roh512) return {};
    md5_state_t st;
    md5_byte_t digest[16];
    md5_init(&st);
    md5_append(&st, (const md5_byte_t*)roh512, kDiscKopfLaenge);
    md5_finish(&st, digest);
    char hex[33];
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return hex;
}

namespace {

// RA-Adresse -> physische SH-2-Adresse, aus rcheevos' eigener Tabelle.
bool NachPhysisch(uint32_t ra, uint32_t* phys) {
    const rc_memory_regions_t* mr = rc_console_memory_regions(RC_CONSOLE_SATURN);
    if (!mr) return false;
    for (uint32_t i = 0; i < mr->num_regions; ++i) {
        const rc_memory_region_t& r = mr->region[i];
        if (ra >= r.start_address && ra <= r.end_address) {
            *phys = r.real_address + (ra - r.start_address);
            return true;
        }
    }
    return false;
}

}  // namespace

// Auf 4-Byte-Worte runden und zusammenfassen. Der Hook liest jeden Eintrag als
// ganzes Wort; eine unausgerichtete Adresse waere ein SH-2-Busfehler. Die
// Vertauschung der Bytepaare (siehe satz_auswertung.cpp) bleibt innerhalb eines
// 16-Bit-Worts und aendert das 4-Byte-Wort nicht.
static std::vector<uint32_t> Worte(const std::set<uint32_t>& ra_adressen) {
    std::set<uint32_t> worte;
    for (uint32_t ra : ra_adressen) {
        uint32_t phys = 0;
        if (NachPhysisch(ra, &phys)) worte.insert(phys & ~3u);
    }
    return std::vector<uint32_t>(worte.begin(), worte.end());
}

std::vector<uint32_t> WatchAdressen(const std::vector<RaAchievement>& achievements,
                                    int* nicht_abbildbar, std::vector<uint32_t>* ziele) {
    int abgelehnt = 0;
    saturn::Speicherstellen s;
    for (const RaAchievement& a : achievements) {
        saturn::Speicherstellen e;
        if (!saturn::StellenSammeln(a.definition, &e)) { ++abgelehnt; continue; }
        s.fest.insert(e.fest.begin(), e.fest.end());
        s.ziele.insert(e.ziele.begin(), e.ziele.end());
    }
    if (nicht_abbildbar) *nicht_abbildbar = abgelehnt;
    if (ziele) *ziele = Worte(s.ziele);
    return Worte(s.fest);
}

std::vector<uint32_t> PraesenzAdressen(const std::string& skript, std::vector<uint32_t>* ziele,
                                       bool* lesbar) {
    saturn::Speicherstellen s;
    const bool ok = saturn::PraesenzStellen(skript, &s);
    if (lesbar) *lesbar = ok;
    if (ziele) *ziele = Worte(s.ziele);
    return Worte(s.fest);
}

// Aus einem Achievement-Satz die kompletten M_-Zeilen erzeugen.
static void ZeilenBauenMit(const std::vector<RaAchievement>& achievements,
                           const std::vector<uint32_t>& dazu, SetupErgebnis* e, bool sperre) {
    int nicht_abbildbar = 0;
    std::vector<uint32_t> watch = WatchAdressen(achievements, &nicht_abbildbar);

    e->achievements = (int)achievements.size();
    for (uint32_t a : dazu)
        if (std::find(watch.begin(), watch.end(), a) == watch.end()) watch.push_back(a);
    e->watch = (int)watch.size();
    e->beobachtet = watch;

    // In die Mailbox gehen die Watch-Adressen des Achievement-Sets und, als
    // letzter Eintrag, das Statuswort der Hardcore-Sperre. Die Frage „welches
    // Spiel laeuft" wird hier nicht beantwortet: Das meldet die Firmware im
    // Betrieb selbst (GAME_INFO).
    watch.push_back(MailboxBasis() + kStatusOffset);
    std::string wfehler;
    const SatzTeil teil = g_satz_teil;
    // Stufe "Leer": Die Datei existiert und wird beim Spielstart gelesen,
    // enthaelt aber keine M_-Zeile.
    const bool mit_daten = (teil != SatzTeil::NurCode) && teil != SatzTeil::Leer;
    // Code und Vektorzeile nur noch in den Messstufen, siehe SatzTeil.
    const bool mit_code  = (teil == SatzTeil::MitHookCode ||
                            teil == SatzTeil::OhneVektor ||
                            teil == SatzTeil::NurCode);
    const bool mit_vektor = mit_code && teil != SatzTeil::OhneVektor && !g_ohne_vektorzeile;

    std::vector<std::string> zeilen;
    const std::vector<std::string> wz = WatchZeilen(watch, MailboxBasis(), &wfehler);
    if (wz.empty()) {
        e->status = TK("zu viele Adressen");
        e->hinweis = wfehler;
        return;
    }
    if (mit_daten) {
        zeilen.push_back(MagicZeile(MailboxBasis()));
        zeilen.push_back(SperrZeile(sperre, MailboxBasis()));
        // Bildzaehler auf null; nach dem Einschalten steht dort sonst
        // uninitialisiertes SDRAM.
        zeilen.push_back(Zeile(MailboxBasis() + 0x08u, 0u));

        // Spielkennung dazu, damit die Firmware Reste eines anderen Spiels
        // erkennt und verwirft. Siehe kKennungOffset in mailbox.h.
        {
            char k[kKennungLaenge];
            std::memset(k, ' ', sizeof(k));
            const std::string& q = e->kennung;
            for (int i = 0; i < kKennungLaenge && i < (int)q.size(); ++i) k[i] = q[(size_t)i];
            for (int i = 0; i < kKennungLaenge; i += 4) {
                const uint32_t w = ((uint32_t)(unsigned char)k[i] << 24) |
                                   ((uint32_t)(unsigned char)k[i + 1] << 16) |
                                   ((uint32_t)(unsigned char)k[i + 2] << 8) |
                                    (uint32_t)(unsigned char)k[i + 3];
                zeilen.push_back(Zeile(MailboxBasis() + (uint32_t)(kKennungOffset + i), w));
            }
        }
        if (teil == SatzTeil::ZaehlerNull) {
            // Eintraege bleiben stehen, nur der Zaehler wird null: Der Hook
            // laeuft, kopiert aber keinen einzigen Wert. Die erste Zeile aus
            // WatchZeilen ist der Zaehler.
            zeilen.push_back(Zeile(MailboxBasis() + kEintragZaehlOffset, 0u));
            zeilen.insert(zeilen.end(), wz.begin() + 1, wz.end());
        } else {
            zeilen.insert(zeilen.end(), wz.begin(), wz.end());
        }
    }

    // Hook-Code, Mailbox-Basis und Handler eingesetzt.
    const uint32_t basis = HookBasis();
    if (mit_code) {
        for (int i = 0; i < (int)(sizeof(kHookWorte) / sizeof(kHookWorte[0])); ++i) {
            uint32_t w = kHookWorte[i];
            if (i == kHookNachlaufWort) w = basis + kHookNachlaufOffset;
            if (i == kHookMboxWort)    w = MailboxBasis() | kUngecacht;
            if (i == kHookHandlerWort) w = kBiosHandler;
            zeilen.push_back(Zeile(basis + (uint32_t)i * 4, w));
        }
    }
    // Der Vektor zuletzt: erst wenn der Code vollstaendig steht.
    if (mit_vektor)
        zeilen.push_back(Zeile(kVektorAdresse, basis));

    e->zeilen = std::move(zeilen);
    e->paare = (int)e->zeilen.size();
    if (e->paare > kMaxPaare) {
        e->status = TK("Config-Puffer zu klein");
        char t[128];
        std::snprintf(t, sizeof(t), T("%d Paare, der Puffer fasst etwa %d."),
                      e->paare, kMaxPaare);
        e->hinweis = t;
        e->zeilen.clear();
        return;
    }

    e->installierbar = true;
    if (!watch.empty()) {
        e->status = TK("bereit");
        if (nicht_abbildbar > 0) {
            char t[160];
            std::snprintf(t, sizeof(t),
                T("%d Achievement(s) nutzen nicht abbildbare Merkmale und werden nie feuern."),
                nicht_abbildbar);
            e->hinweis = t;
        }
    } else {
        e->status = TK("bereit, ohne Achievements");
    }
}

// Auswahl fuer Sets, die nicht ganz in den Satz passen: moeglichst viele
// Achievements, jedes mit allen seinen Adressen. Aufgenommen wird immer das,
// welches die wenigsten zusaetzlichen Worte braucht. Die uebrigen wertet
// SatzAuswertung nicht aus, sie loesen also auch nicht falsch aus. Geschaffte
// brauchen keinen Platz mehr; dafuer ruecken weitere nach.
static std::vector<RaAchievement> Auswahl(const std::vector<RaAchievement>& alle, size_t platz) {
    std::vector<std::vector<uint32_t>> bedarf(alle.size());
    std::vector<bool> offen(alle.size(), false);
    for (size_t i = 0; i < alle.size(); ++i) {
        std::vector<uint32_t> ziele;
        int abgelehnt = 0;
        bedarf[i] = WatchAdressen({alle[i]}, &abgelehnt, &ziele);
        bedarf[i].insert(bedarf[i].end(), ziele.begin(), ziele.end());
        std::sort(bedarf[i].begin(), bedarf[i].end());
        bedarf[i].erase(std::unique(bedarf[i].begin(), bedarf[i].end()), bedarf[i].end());
        offen[i] = abgelehnt == 0 && !alle[i].freigeschaltet;
    }
    std::set<uint32_t> satz;
    std::vector<bool> dabei(alle.size(), false);
    for (;;) {
        size_t bester = alle.size(), wenigste = 0;
        for (size_t i = 0; i < alle.size(); ++i) {
            if (!offen[i]) continue;
            size_t neu = 0;
            for (uint32_t w : bedarf[i]) neu += !satz.count(w);
            if (bester == alle.size() || neu < wenigste) { bester = i; wenigste = neu; }
        }
        if (bester == alle.size() || satz.size() + wenigste > platz) break;
        satz.insert(bedarf[bester].begin(), bedarf[bester].end());
        dabei[bester] = true;
        offen[bester] = false;
    }
    std::vector<RaAchievement> aus;
    for (size_t i = 0; i < alle.size(); ++i) if (dabei[i]) aus.push_back(alle[i]);
    return aus;
}

static void ZeilenBauen(const std::vector<RaAchievement>& gewuenscht, SetupErgebnis* e,
                        bool sperre, const std::string& praesenz) {
    // Ein Eintrag gehoert dem Statuswort.
    constexpr size_t kPlatz = (size_t)kFirmwareMaxEintraege - 1;
    if (WatchAdressen(gewuenscht, nullptr).size() > kPlatz) {
        const std::vector<RaAchievement> teil = Auswahl(gewuenscht, kPlatz);
        int offen = 0;
        for (const RaAchievement& a : gewuenscht) offen += !a.freigeschaltet;
        ZeilenBauen(teil, e, sperre, praesenz);
        e->achievements = (int)gewuenscht.size();
        e->ausgelassen = offen - (int)teil.size();
        if (e->ausgelassen > 0) {
            char t[240];
            std::snprintf(t, sizeof(t),
                T("Sehr großes Set: %d von %d offenen Achievements sind aktiv. Geschaffte "
                  "machen Platz für weitere."), (int)teil.size(), offen);
            e->hinweis = t;
        }
        return;
    }
    const std::vector<RaAchievement>& achievements = gewuenscht;
    // Vorrang haben die Adressen der Achievements, dann die Ziele ihrer Verweise,
    // dann der Text fuer das Profil. Was nicht mehr passt, faellt von hinten weg.
    std::vector<uint32_t> ziele;
    WatchAdressen(achievements, nullptr, &ziele);
    std::vector<uint32_t> textziele;
    bool lesbar = false;
    const std::vector<uint32_t> text = PraesenzAdressen(praesenz, &textziele, &lesbar);
    auto versuch = [&](bool mit_zielen, bool mit_text, bool mit_textzielen) {
        SetupErgebnis mit = *e;
        std::vector<uint32_t> dazu;
        if (mit_zielen) dazu = ziele;
        if (mit_text) mit.praesenz_worte = text;
        if (mit_textzielen) mit.praesenz_worte.insert(mit.praesenz_worte.end(), textziele.begin(), textziele.end());
        dazu.insert(dazu.end(), mit.praesenz_worte.begin(), mit.praesenz_worte.end());
        ZeilenBauenMit(achievements, dazu, &mit, sperre);
        if (!mit.installierbar) return false;
        mit.praesenz = lesbar && (mit_text || text.empty());
        *e = std::move(mit);
        return true;
    };
    if (lesbar && !textziele.empty() && versuch(true, true, true)) return;
    if (lesbar && versuch(true, true, false)) return;
    if (!ziele.empty() && versuch(true, false, false)) return;
    if (lesbar && !textziele.empty() && versuch(false, true, true)) return;
    if (lesbar && versuch(false, true, false)) return;
    ZeilenBauenMit(achievements, {}, e, sperre);
}

SetupErgebnis HookFuerSpiel(const std::string& kennung, const std::string& name,
                            const std::string& md5, uint32_t gameid,
                            const std::vector<RaAchievement>& achievements,
                            bool sperre, const std::string& praesenz) {
    SetupErgebnis e;
    e.kennung = kennung;
    e.name = name;
    e.md5 = md5;
    e.gameid = gameid;
    ZeilenBauen(achievements, &e, sperre, praesenz);
    return e;
}

std::string HookDateiInhalt(const SetupErgebnis& e) {
    std::string titel;
    for (char c : e.name) {
        if ((unsigned char)c < 0x20) continue;      // keine Zeilenumbrueche o. Ae.
        titel += c;
    }
    const size_t kMaxTitel = 60;
    if (titel.size() > kMaxTitel) {
        size_t n = kMaxTitel;
        while (n > 0 && ((unsigned char)titel[n] & 0xC0) == 0x80) --n;
        titel.resize(n);
    }

    std::string inhalt;
    if (!titel.empty()) inhalt = "; " + titel + "\n";
    for (const std::string& z : e.zeilen) { inhalt += z; inhalt += "\n"; }
    return inhalt;
}

}  // namespace core
