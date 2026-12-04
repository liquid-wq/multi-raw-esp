#include "krypto.h"

#include <cstring>

#include "esp_log.h"
#include "esp_random.h"
#include "psa/crypto.h"

namespace basis {
namespace {

const char* TAG = "KRYPTO";
const char kKontext[] = "MULTI-RAW";

psa_key_id_t s_paar = 0;
psa_key_id_t s_sitzung = 0;

void Vernichten(psa_key_id_t* k) {
    if (*k) psa_destroy_key(*k);
    *k = 0;
}

bool Start() {
    const psa_status_t s = psa_crypto_init();
    if (s != PSA_SUCCESS) ESP_LOGE(TAG, "psa_crypto_init: %d", (int)s);
    return s == PSA_SUCCESS;
}

}  // namespace

bool KryptoNeu(std::vector<uint8_t>* oeffentlich) {
    if (!Start()) return false;
    Vernichten(&s_sitzung);
    Vernichten(&s_paar);

    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDH);
    psa_status_t s = psa_generate_key(&a, &s_paar);
    if (s != PSA_SUCCESS) {
        ESP_LOGE(TAG, "Schluesselpaar: %d", (int)s);
        s_paar = 0;
        return false;
    }
    oeffentlich->assign(kOeffentlichLaenge, 0);
    size_t n = 0;
    s = psa_export_public_key(s_paar, oeffentlich->data(), oeffentlich->size(), &n);
    if (s != PSA_SUCCESS || n != (size_t)kOeffentlichLaenge) {
        ESP_LOGE(TAG, "Export: %d", (int)s);
        Vernichten(&s_paar);
        return false;
    }
    return true;
}

bool KryptoSchluessel(const std::vector<uint8_t>& gegenseite) {
    Vernichten(&s_sitzung);
    if (!s_paar || gegenseite.size() != (size_t)kOeffentlichLaenge) return false;

    uint8_t z[32];
    size_t n = 0;
    psa_status_t s = psa_raw_key_agreement(PSA_ALG_ECDH, s_paar, gegenseite.data(),
                                           gegenseite.size(), z, sizeof(z), &n);
    // Das Schluesselpaar gilt fuer genau einen Austausch.
    Vernichten(&s_paar);
    if (s != PSA_SUCCESS || n != sizeof(z)) {
        ESP_LOGE(TAG, "Schluesselaustausch: %d", (int)s);
        return false;
    }

    uint8_t eingabe[sizeof(z) + sizeof(kKontext) - 1];
    std::memcpy(eingabe, z, sizeof(z));
    std::memcpy(eingabe + sizeof(z), kKontext, sizeof(kKontext) - 1);
    uint8_t k[32];
    s = psa_hash_compute(PSA_ALG_SHA_256, eingabe, sizeof(eingabe), k, sizeof(k), &n);
    std::memset(z, 0, sizeof(z));
    std::memset(eingabe, 0, sizeof(eingabe));
    if (s != PSA_SUCCESS) return false;

    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&a, PSA_ALG_GCM);
    s = psa_import_key(&a, k, sizeof(k), &s_sitzung);
    std::memset(k, 0, sizeof(k));
    if (s != PSA_SUCCESS) {
        s_sitzung = 0;
        return false;
    }
    return true;
}

bool KryptoBereit() { return s_sitzung != 0; }

bool KryptoEntschluesseln(const std::vector<uint8_t>& nonce, const std::vector<uint8_t>& geheim,
                          const std::vector<uint8_t>& tag, std::string* klar) {
    if (!s_sitzung || nonce.size() != (size_t)kNonceLaenge || tag.size() != (size_t)kTagLaenge)
        return false;
    std::vector<uint8_t> ein(geheim);
    ein.insert(ein.end(), tag.begin(), tag.end());
    std::vector<uint8_t> aus(geheim.size() + 1);
    size_t n = 0;
    const psa_status_t s = psa_aead_decrypt(s_sitzung, PSA_ALG_GCM, nonce.data(), nonce.size(),
                                            nullptr, 0, ein.data(), ein.size(),
                                            aus.data(), aus.size(), &n);
    if (s != PSA_SUCCESS) return false;
    klar->assign((const char*)aus.data(), n);
    std::memset(aus.data(), 0, aus.size());
    return true;
}

bool KryptoVerschluesseln(const std::string& klar, std::vector<uint8_t>* nonce,
                          std::vector<uint8_t>* geheim, std::vector<uint8_t>* tag) {
    if (!s_sitzung) return false;
    nonce->assign(kNonceLaenge, 0);
    esp_fill_random(nonce->data(), nonce->size());
    std::vector<uint8_t> aus(klar.size() + kTagLaenge);
    size_t n = 0;
    const psa_status_t s = psa_aead_encrypt(s_sitzung, PSA_ALG_GCM, nonce->data(), nonce->size(),
                                            nullptr, 0, (const uint8_t*)klar.data(), klar.size(),
                                            aus.data(), aus.size(), &n);
    if (s != PSA_SUCCESS || n != klar.size() + kTagLaenge) return false;
    geheim->assign(aus.begin(), aus.begin() + (long)klar.size());
    tag->assign(aus.begin() + (long)klar.size(), aus.end());
    return true;
}

}  // namespace basis
