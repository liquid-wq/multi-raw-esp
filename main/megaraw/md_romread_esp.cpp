#include "md_romread_esp.h"

#include <cstdio>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

namespace mdrom {

namespace {

const char *TAG = "ROMID";

// Jeder Zugriff auf den Menuepuffer in Stuecken dieser Groesse. Siehe
// Kommentar im Header: ueber USB ist ein 8192-Byte-Transfer ungetestet,
// ueber die serielle Schnittstelle der PC-Fassung war er unkritisch.
constexpr uint32_t kStueck = 1024;

std::vector<uint8_t> readChunked(EdUsb& ed, uint32_t addr, uint32_t len) {
    std::vector<uint8_t> out;
    out.reserve(len);
    for (uint32_t off = 0; off < len; off += kStueck) {
        uint32_t n = (len - off < kStueck) ? (len - off) : kStueck;
        auto teil = ed.memrd(addr + off, n);
        if (teil.size() != n) return std::vector<uint8_t>();
        out.insert(out.end(), teil.begin(), teil.end());
    }
    return out;
}

void writeChunked(EdUsb& ed, uint32_t addr, const std::vector<uint8_t>& data) {
    for (size_t off = 0; off < data.size(); off += kStueck) {
        size_t n = (data.size() - off < kStueck) ? (data.size() - off) : kStueck;
        std::vector<uint8_t> teil(data.begin() + off, data.begin() + off + n);
        ed.memwr(addr + (uint32_t)off, teil);
    }
}

} // namespace

bool startBlock(EdUsb& ed, uint32_t byteAddr, uint32_t base, int retries) {
    std::vector<uint8_t> cmd(4, 0);
    cmd[0] = (uint8_t)((byteAddr >> 16) & 0x7F);
    cmd[1] = (uint8_t)((byteAddr >> 8) & 0xFF);
    cmd[2] = (uint8_t)(byteAddr & 0xFF);
    cmd[3] = 1;
    ed.memwr(base + kFcmOffset, cmd);

    for (int i = 0; i < retries; ++i) {
        auto st = ed.memrd(base + kFcmOffset, 1);
        if (st.empty()) return false;
        if ((st[0] & 1) == 0) return true;
        if ((i & 0x0F) == 0x0F) vTaskDelay(pdMS_TO_TICKS(1));
    }
    return false;
}

std::vector<uint8_t> fetchBuffer(EdUsb& ed, uint32_t base) {
    return readChunked(ed, base + kBufOffset, kBlockSize);
}

std::vector<uint8_t> readBlockVerified(EdUsb& ed, uint32_t byteAddr, uint32_t base, Stats& st) {
    // Den Block ZWEIMAL neu fuellen lassen, nicht denselben Puffer zweimal
    // lesen: die Uebertragung ist fehlerfrei, falsche Bytes entstehen beim
    // Fuellen im Mapper. Nur ein zweiter Fuellvorgang faengt das ab.
    std::vector<uint8_t> a, b;
    for (int k = 0; k < 6; ++k) {
        if (!startBlock(ed, byteAddr, base)) return std::vector<uint8_t>();
        b = fetchBuffer(ed, base);
        if (k == 0) {
            ++st.blocks;
            auto rj = ed.memrd(base + kFcmOffset + 1, 2);
            if (rj.size() == 2) st.rejected += ((uint32_t)rj[0] << 8) | rj[1];
            a = b;
            continue;
        }
        if (a.size() == (size_t)kBlockSize && a == b) return a;
        ++st.rereadNeeded;
        a = b;
    }
    ++st.giveUp;
    return a;
}

std::vector<uint8_t> readHeaderSafe(EdUsb& ed, uint32_t base) {
    const uint32_t n = kBlockSize;

    std::vector<uint8_t> keep = readChunked(ed, base + kBufOffset, n);
    if (keep.size() != n) {
        // Original: "if (keep.size() == n) ed.memwr(...)" - dort wuerde
        // jetzt still weitergelesen und der Menuecode bliebe zerstoert.
        ESP_LOGE(TAG, "Menuepuffer nicht sicherbar (%u statt %u Byte) - Erkennung "
                      "abgebrochen, es wird nichts angefasst.",
                 (unsigned)keep.size(), (unsigned)n);
        return std::vector<uint8_t>();
    }

    Stats st;
    std::vector<uint8_t> head = readBlockVerified(ed, 0x000100, base, st);

    writeChunked(ed, base + kBufOffset, keep);
    auto zurueck = readChunked(ed, base + kBufOffset, n);
    if (zurueck != keep) {
        ESP_LOGE(TAG, "Menuepuffer nach Wiederherstellung abweichend - Ingame-Menue "
                      "koennte unbrauchbar sein.");
    }
    return head;
}

uint32_t romSizeFromHeader(const std::vector<uint8_t>& headerBlock) {
    const size_t off = 0x1A4 - 0x100;
    if (headerBlock.size() < off + 4) return 0;
    uint32_t end = 0;
    for (size_t i = 0; i < 4; ++i) end = (end << 8) | headerBlock[off + i];
    if (end == 0 || end > 0x3FFFFF) return 0;
    return end + 1;
}

uint32_t romSizeProbe(EdUsb& ed, uint32_t base, uint32_t hdrSize) {
    if (hdrSize == 0) return 0;
    const uint32_t n = kBlockSize;

    std::vector<uint8_t> keep = readChunked(ed, base + kBufOffset, n);
    if (keep.size() != n) {
        ESP_LOGE(TAG, "Menuepuffer nicht sicherbar - Groessenprobe uebersprungen.");
        return hdrSize;
    }

    Stats st;
    std::vector<uint8_t> erster = readBlockVerified(ed, 0, base, st);
    uint32_t size = hdrSize;

    // Hoechstens EINE Verdopplung und nur innerhalb der 4 MB, die der 68000
    // adressieren kann. Begruendung steht im Original: Zero Wing (Europe)
    // meldet 512 KB bei 1 MB; Lion King lief ohne diese Grenzen
    // faelschlich von 3 MB auf 6 MB hoch.
    if (size * 2 <= 0x400000) {
        std::vector<uint8_t> blk = readBlockVerified(ed, size, base, st);
        if (blk.size() == n) {
            bool leer = true;
            for (uint32_t i = 0; i < n; ++i) {
                if (blk[i] != 0xFF && blk[i] != 0x00) { leer = false; break; }
            }
            const bool spiegel = (erster.size() == n && blk == erster);
            if (!leer && !spiegel) size *= 2;
        }
    }

    writeChunked(ed, base + kBufOffset, keep);
    auto zurueck = readChunked(ed, base + kBufOffset, n);
    if (zurueck != keep) {
        ESP_LOGE(TAG, "Menuepuffer nach Wiederherstellung abweichend - Ingame-Menue "
                      "koennte unbrauchbar sein.");
    }
    return size;
}

std::vector<uint8_t> romMd5(EdUsb& ed, uint32_t size, uint32_t base) {
    // Kein Parken der CPU: der Core arbitriert den ROM-Bus selbst
    // (fetch_act = hsh_busy & cpu.as). Fasst den Menuepuffer nicht an.
    std::vector<uint8_t> cmd(4, 0);
    cmd[0] = (uint8_t)((size >> 16) & 0x7F);
    cmd[1] = (uint8_t)((size >> 8) & 0xFF);
    cmd[2] = (uint8_t)(size & 0xFF);
    cmd[3] = 1;                       // Schreiben auf +3 startet
    ed.memwr(base + kHshOffset, cmd);

    for (int i = 0; i < 60000; ++i) {
        auto st = ed.memrd(base + kHshOffset + 4, 1);
        if (st.empty()) return std::vector<uint8_t>();
        if ((st[0] & 1) == 0) return ed.memrd(base + kDigOffset, 16);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return std::vector<uint8_t>();
}

std::string md5Hex(EdUsb& ed, uint32_t size, uint32_t base) {
    ESP_LOGI(TAG, "ROM %u KB - Hash wird im Mapper gerechnet...", (unsigned)(size / 1024));
    std::vector<uint8_t> dig = romMd5(ed, size, base);
    if (dig.size() != 16) {
        ESP_LOGW(TAG, "Hash nicht fertig geworden.");
        return std::string();
    }
    char hex[33];
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", dig[i]);
    hex[32] = '\0';
    return hex;
}

bool romGroessen(EdUsb& ed, uint32_t base, uint32_t& header, uint32_t& groesser) {
    groesser = 0;
    std::vector<uint8_t> head = readHeaderSafe(ed, base);
    header = romSizeFromHeader(head);
    if (header == 0) {
        ESP_LOGW(TAG, "ROM-Header nicht lesbar - laeuft ein Spiel?");
        return false;
    }
    const uint32_t probe = romSizeProbe(ed, base, header);
    if (probe > header) {
        ESP_LOGI(TAG, "Header meldet %u KB, dahinter liegen Daten (%u KB) - Ersatzweg, falls unbekannt.",
                 (unsigned)(header / 1024), (unsigned)(probe / 1024));
        groesser = probe;
    }
    return true;
}
} // namespace mdrom
