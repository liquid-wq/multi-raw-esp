#pragma once
#include <string>
#include <map>
#include "ra_client.h"

// ESP-IDF-Ersatz fuer ra_network.h (Qt-Fassung). Gleiche Aufgabe: baut die
// RA-Request-URL und liefert eine RequestFn, die einen echten HTTP-GET via
// esp_http_client macht. Verhalten bewusst 1:1 an der Qt-Fassung
// (ra_network.cpp) ausgerichtet: gleicher Host, gleicher User-Agent,
// gleiches Timeout (12s), gleiche 429/Retry-After-Behandlung.

constexpr const char* RA_HOST = "retroachievements.org";
constexpr const char* RA_USER_AGENT = "MegaDriveRA/2.0";

std::string ra_urlencode(const std::map<std::string, std::string>& params);
std::string ra_build_url(const std::map<std::string, std::string>& params);

// Erfordert CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y (sdkconfig/menuconfig:
// Component config -> mbedTLS -> Certificate Bundle), damit HTTPS gegen
// retroachievements.org ohne manuell mitgeliefertes CA-Zertifikat
// funktioniert.
RequestFn make_esp_request_fn();
