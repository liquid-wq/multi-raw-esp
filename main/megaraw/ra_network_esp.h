#pragma once
#include <string>
#include <map>
#include "ra_client.h"

// Baut die RA-Request-URL und liefert eine RequestFn, die einen HTTP-GET
// ueber esp_http_client macht. Host, User-Agent und Behandlung von
// 429/Retry-After wie MEGA-RAW am PC.

constexpr const char* RA_HOST = "retroachievements.org";
constexpr const char* RA_USER_AGENT = "MegaDriveRA/2.0";

std::string ra_urlencode(const std::map<std::string, std::string>& params);
std::string ra_build_url(const std::map<std::string, std::string>& params);

// Erfordert CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y (sdkconfig/menuconfig:
// Component config -> mbedTLS -> Certificate Bundle), damit HTTPS gegen
// retroachievements.org ohne manuell mitgeliefertes CA-Zertifikat
// funktioniert.
//
// weiterbenutzen: Auf "gameid" folgt gleich "patch"; die Verbindung bleibt
// dazwischen offen. Ihr Aufbau dauert rund 3 s, die Anfrage selbst kaum etwas.
RequestFn make_esp_request_fn(bool weiterbenutzen = false);
