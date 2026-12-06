#include "Infrastructure/Net/LanZeroconfServer.h"
#include "Infrastructure/Config/nvs_config.h"
#include "Application/Services/CryptoUtils.h"
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_system.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace glp::infra {

static constexpr uint16_t DISCOVERY_UDP_PORT = 48899;

LanZeroconfServer::LanZeroconfServer(domain::IIndicator& indicator,
                                     domain::IConfigRepository& configRepo,
                                     uint16_t port)
    : indicator_(indicator),
      configRepo_(configRepo),
      port_(port),
      server_(port) {}

bool LanZeroconfServer::hasSeenRawIv(const uint8_t iv[16]) const {
    for (size_t i = 0; i < seenRawIvCount_; ++i) {
        uint8_t diff = 0;
        for (size_t b = 0; b < 16; ++b) {
            diff |= static_cast<uint8_t>(seenRawIvs_[i][b] ^ iv[b]);
        }
        if (diff == 0) {
            return true;
        }
    }
    return false;
}

void LanZeroconfServer::recordRawIv(const uint8_t iv[16]) {
    std::memcpy(seenRawIvs_[seenRawIvWriteIdx_], iv, 16);
    seenRawIvWriteIdx_ = (seenRawIvWriteIdx_ + 1) % kSeenIvRingSize;
    if (seenRawIvCount_ < kSeenIvRingSize) {
        ++seenRawIvCount_;
    }
}

void LanZeroconfServer::registerEndpoint(const char* uri) {
    server_.on(uri, HTTP_POST, [this, uri]() {
        String body = server_.arg("plain");
        char responseBuf[1024] = {0};
        dispatchZeroconf(uri, body, responseBuf, sizeof(responseBuf));
        server_.send(200, "application/json", responseBuf);
    });
}

void LanZeroconfServer::startServer() {
    if (running_) return;

    domain::DeviceConfig devCfg;
    configRepo_.load(devCfg);
    const std::string devId = !devCfg.deviceId.empty() ? devCfg.deviceId : "GLP0001";

    char hostName[48];
    std::snprintf(hostName, sizeof(hostName), "iot_%s", devId.c_str());
    if (MDNS.begin(hostName)) {
        MDNS.addService("_iot", "_tcp", port_);
        MDNS.addServiceTxt("_iot", "_tcp", "txtvers", "1");
        MDNS.addServiceTxt("_iot", "_tcp", "id", devId.c_str());
        MDNS.addServiceTxt("_iot", "_tcp", "type", "glp_pressure");
        MDNS.addServiceTxt("_iot", "_tcp", "apivers", "1");
    }

    server_.on("/zeroconf/info", HTTP_GET, [this]() {
        char responseBuf[896] = {0};
        dispatchZeroconf("/zeroconf/info", "{}", responseBuf, sizeof(responseBuf));
        server_.send(200, "application/json", responseBuf);
    });

    registerEndpoint("/zeroconf/sled");
    registerEndpoint("/zeroconf/info");
    registerEndpoint("/zeroconf/signal_strength");
    registerEndpoint("/zeroconf/wifi");
    registerEndpoint("/zeroconf/config");
    registerEndpoint("/zeroconf/ota_unlock");
    registerEndpoint("/zeroconf/unlink");

    server_.begin();
    udpRunning_ = (udp_.begin(DISCOVERY_UDP_PORT) == 1);
    running_ = true;
    notifyMdnsStateChange();
    Serial.printf("[LAN] Servidor HTTP Zeroconf GLP iniciado en puerto %u (mDNS: %s.local)\n", port_, hostName);
}

void LanZeroconfServer::stopServer() {
    if (!running_) return;
    if (udpRunning_) {
        udp_.stop();
        udpRunning_ = false;
    }
    server_.stop();
    MDNS.end();
    running_ = false;
}

void LanZeroconfServer::handleUdpDiscovery() {
    if (!udpRunning_) return;
    int pktLen = udp_.parsePacket();
    if (pktLen <= 0 || pktLen > 256) return;

    char pkt[257] = {0};
    int n = udp_.read(pkt, 256);
    if (n <= 0) return;
    pkt[n] = '\0';

    if (std::strstr(pkt, "IOT_DISCOVER") == nullptr && std::strstr(pkt, "VESIS_DISCOVER") == nullptr) {
        return;
    }

    domain::DeviceConfig devCfg;
    configRepo_.load(devCfg);
    const char* credMode = resolveDeviceCredentialMode(true);
    const String effectiveApn = config.apn.length() > 0 ? config.apn : String(getCellularResolvedApn());

    StaticJsonDocument<512> doc;
    doc["deviceid"]          = devCfg.deviceId.c_str();
    doc["device_id"]         = devCfg.deviceId.c_str();
    doc["device_family"]     = "glp_pressure";
    doc["device_code"]       = 4;
    doc["device_type"]       = "GLP-Sensor";
    doc["model"]             = "VESIS-GLP-S3";
    doc["fwVersion"]         = GLP_FIRMWARE_VERSION;
    doc["ip"]                = WiFi.localIP().toString();
    doc["port"]              = port_;
    doc["credential_mode"]   = credMode;
    doc["apn_auto_detected"] = isCellularApnAutoDetected();
    doc["adopt_ready"]       = (std::strcmp(credMode, "adopt_only") == 0);
    doc["apn"]               = effectiveApn;
    doc["account_bound"]     = isAccountBound();

    char out[512];
    size_t outLen = serializeJson(doc, out, sizeof(out));
    udp_.beginPacket(udp_.remoteIP(), udp_.remotePort());
    udp_.write(reinterpret_cast<const uint8_t*>(out), outLen);
    udp_.endPacket();
}

void LanZeroconfServer::loop(bool wifiConnected) {
    if (!wifiConnected) {
        if (running_) stopServer();
        return;
    }
    if (!running_) {
        startServer();
    }
    server_.handleClient();
    handleUdpDiscovery();
}

void LanZeroconfServer::notifyMdnsStateChange() {
    if (!running_) return;

    ++sequence_;
    char seqBuf[16];
    std::snprintf(seqBuf, sizeof(seqBuf), "%u", sequence_);

    domain::DeviceConfig devCfg;
    configRepo_.load(devCfg);

    char plainData[220];
    std::snprintf(plainData, sizeof(plainData),
                  "{\"deviceid\":\"%s\",\"sledOnline\":\"%s\",\"tankR\":%.1f,\"tankL\":%.1f}",
                  devCfg.deviceId.c_str(),
                  indicator_.isSledOnline() ? "on" : "off",
                  devCfg.tankRadiusCm,
                  devCfg.tankLengthCm);

    MDNS.addServiceTxt("_iot", "_tcp", "seq", static_cast<const char*>(seqBuf));

    if (!devCfg.deviceKey.empty()) {
        uint8_t rawIv[16] = {0};
        esp_fill_random(rawIv, sizeof(rawIv));
        char ivB64[32] = {0};
        app::CryptoUtils::base64Encode(rawIv, 16, ivB64, sizeof(ivB64));
        char dataB64[360] = {0};
        if (app::CryptoUtils::encryptZeroconfPayload(
                devCfg.deviceKey.c_str(), ivB64, plainData, dataB64, sizeof(dataB64))) {
            MDNS.addServiceTxt("_iot", "_tcp", "encrypt", "true");
            MDNS.addServiceTxt("_iot", "_tcp", "iv", static_cast<const char*>(ivB64));
            MDNS.addServiceTxt("_iot", "_tcp", "data1", static_cast<const char*>(dataB64));
            return;
        }
    }

    MDNS.addServiceTxt("_iot", "_tcp", "data1", static_cast<const char*>(plainData));
}

void LanZeroconfServer::dispatchZeroconf(const char* uri, const String& rawBody, char* respBuf, size_t respBufSize) {
    auto writeError = [&](int errCode) {
        std::snprintf(respBuf, respBufSize,
                      "{\"sequence\":\"%u\",\"seq\":%u,\"error\":%d}",
                      sequence_, sequence_, errCode);
    };

    if (rawBody.length() == 0 || rawBody.length() > 2048) {
        writeError(400);
        return;
    }

    StaticJsonDocument<1536> outerDoc;
    if (deserializeJson(outerDoc, rawBody) != DeserializationError::Ok) {
        writeError(400);
        return;
    }

    bool isEncrypted = outerDoc["encrypt"].as<bool>();
    char decryptedJson[768] = {0};
    StaticJsonDocument<768> innerDoc;
    JsonVariant dataObj;

    domain::DeviceConfig devCfg;
    configRepo_.load(devCfg);

    const bool isPublicReadUri =
        std::strcmp(uri, "/zeroconf/info") == 0 ||
        std::strcmp(uri, "/zeroconf/signal_strength") == 0;
    const bool isSelfAuthenticatedUnlink =
        std::strcmp(uri, "/zeroconf/unlink") == 0;
    if ((isAccountBound() || !devCfg.deviceKey.empty()) && !isEncrypted && !isPublicReadUri && !isSelfAuthenticatedUnlink) {
        writeError(401);
        return;
    }

    if (isEncrypted) {
        const char* ivB64 = outerDoc["iv"];
        const char* dataB64 = outerDoc["data"];
        const char* sigHex = outerDoc["sig"];
        String seqVal = outerDoc["sequence"].is<const char*>()
                            ? String(outerDoc["sequence"].as<const char*>())
                            : (outerDoc.containsKey("sequence") ? String(outerDoc["sequence"].as<uint32_t>()) : String(""));
        seqVal.trim();
        if (!ivB64 || !dataB64 || devCfg.deviceKey.empty()) {
            writeError(400);
            return;
        }
        if (!sigHex || !app::CryptoUtils::verifyZeroconfHmac(
                devCfg.deviceKey.c_str(), uri, seqVal.c_str(), ivB64, dataB64, sigHex)) {
            writeError(401);
            return;
        }
        uint8_t decodedIv[24] = {0};
        if (app::CryptoUtils::base64Decode(ivB64, decodedIv, sizeof(decodedIv)) != 16) {
            writeError(400);
            return;
        }
        if (hasSeenRawIv(decodedIv)) {
            writeError(409);
            return;
        }
        if (!app::CryptoUtils::decryptZeroconfPayload(devCfg.deviceKey.c_str(), ivB64, dataB64, decryptedJson, sizeof(decryptedJson))) {
            writeError(400);
            return;
        }
        if (deserializeJson(innerDoc, decryptedJson) != DeserializationError::Ok) {
            writeError(400);
            return;
        }
        recordRawIv(decodedIv);
        dataObj = innerDoc.as<JsonVariant>();
    } else if (outerDoc["data"].is<JsonObject>()) {
        dataObj = outerDoc["data"];
    } else if (outerDoc["data"].is<const char*>()) {
        if (deserializeJson(innerDoc, outerDoc["data"].as<const char*>()) != DeserializationError::Ok) {
            writeError(400);
            return;
        }
        dataObj = innerDoc.as<JsonVariant>();
    } else {
        dataObj = outerDoc.as<JsonVariant>();
    }

    if (std::strcmp(uri, "/zeroconf/sled") == 0) {
        const char* sl = dataObj["sledOnline"];
        if (!sl) {
            writeError(400);
            return;
        }
        const bool en = (std::strcmp(sl, "on") == 0);
        indicator_.setSledOnline(en);
        configRepo_.saveSledOnline(en);
        notifyMdnsStateChange();
        writeError(0);
        return;
    }

    if (std::strcmp(uri, "/zeroconf/signal_strength") == 0) {
        ++sequence_;
        std::snprintf(respBuf, respBufSize,
                      "{\"sequence\":\"%u\",\"seq\":%u,\"error\":0,\"data\":{\"signalStrength\":%d}}",
                      sequence_, sequence_, (int)WiFi.RSSI());
        return;
    }

    if (std::strcmp(uri, "/zeroconf/info") == 0) {
        ++sequence_;
        const char* credMode = resolveDeviceCredentialMode(true);
        const String effectiveApn = !devCfg.apn.empty() ? String(devCfg.apn.c_str()) : String(getCellularResolvedApn());
        StaticJsonDocument<640> respDoc;
        respDoc["sequence"] = String(sequence_);
        respDoc["seq"]      = sequence_;
        respDoc["error"]    = 0;
        JsonObject d = respDoc.createNestedObject("data");
        d["deviceid"]          = devCfg.deviceId.c_str();
        d["device_family"]     = "glp_pressure";
        d["device_code"]       = 4;
        d["device_type"]       = "GLP-Sensor";
        d["model"]             = "VESIS-GLP-S3";
        d["fwVersion"]         = GLP_FIRMWARE_VERSION;
        d["credential_mode"]   = credMode;
        d["apn_auto_detected"] = isCellularApnAutoDetected();
        d["adopt_ready"]       = (std::strcmp(credMode, "adopt_only") == 0);
        d["account_bound"]     = devCfg.accountBound;
        d["sledOnline"]        = indicator_.isSledOnline() ? "on" : "off";
        d["apn"]               = effectiveApn;
        d["mqttBroker"]        = devCfg.mqttBroker.c_str();
        d["mqttPort"]          = devCfg.mqttPort;
        d["tankRadiusCm"]      = devCfg.tankRadiusCm;
        d["tankLengthCm"]      = devCfg.tankLengthCm;
        d["rssi"]              = (int)WiFi.RSSI();
        if (!devCfg.accountBound) {
            d["apikey"] = devCfg.deviceKey.c_str();
        }
        serializeJson(respDoc, respBuf, respBufSize);
        return;
    }

    if (std::strcmp(uri, "/zeroconf/unlink") == 0) {
        const char* proof = dataObj["unlink_proof"] | dataObj["proof"];
        if (!proof || !verifyUnlinkProof(devCfg.deviceKey.c_str(), devCfg.deviceId.c_str(), proof)) {
            writeError(403);
            return;
        }
        writeError(0);
        if (unlinkCb_) {
            unlinkCb_();
        }
        return;
    }

    if (std::strcmp(uri, "/zeroconf/wifi") == 0 || std::strcmp(uri, "/zeroconf/config") == 0) {
        const bool alreadyBound = isAccountBound() || devCfg.accountBound;
        const char* ssid = dataObj["ssid"] | dataObj["wifi_ssid"];
        if (std::strcmp(uri, "/zeroconf/wifi") == 0 && (!ssid || std::strlen(ssid) == 0 || std::strlen(ssid) > 32)) {
            writeError(400);
            return;
        }
        if (ssid && std::strlen(ssid) > 0 && std::strlen(ssid) <= 32) {
            devCfg.wifiSsid = ssid;
            devCfg.wifiPass = dataObj["password"] | (dataObj["wifi_pass"] | "");
        }
        if (const char* apn = dataObj["apn"]) {
            if (std::strlen(apn) > 0) devCfg.apn = apn;
        }
        if (const char* au = dataObj["apn_user"]) {
            devCfg.apnUser = au;
        }
        if (const char* ap = dataObj["apn_pass"]) {
            devCfg.apnPass = ap;
        }

        const char* incomingBrk = dataObj["mqtt_broker"] | (dataObj["serverName"] | dataObj["server"]);
        const char* incomingUsr = dataObj["mqtt_user"] | (dataObj["apikey"] | dataObj["account"]);
        const char* incomingTok = dataObj["bind_token"] | dataObj["token"];
        const char* incomingOtaKey = dataObj["ota_hmac_key"] | dataObj["ota_key"];
        const bool ownerAuthorized = !alreadyBound || isEncrypted;
        const bool attemptsCredentialChange =
            (incomingBrk && std::strlen(incomingBrk) > 0 && devCfg.mqttBroker != incomingBrk) ||
            (incomingUsr && std::strlen(incomingUsr) > 0 && devCfg.mqttUser != incomingUsr) ||
            (dataObj.containsKey("mqtt_pass") && std::strlen(dataObj["mqtt_pass"] | "") > 0) ||
            (incomingTok && std::strlen(incomingTok) > 0) ||
            (incomingOtaKey && std::strlen(incomingOtaKey) > 0 && !devCfg.otaHmacKey.empty() && devCfg.otaHmacKey != incomingOtaKey);

        if (!ownerAuthorized && attemptsCredentialChange) {
            writeError(403);
            return;
        }

        bool hasBrokerBundle = false;
        if (ownerAuthorized) {
            if (incomingBrk && std::strlen(incomingBrk) > 0) {
                devCfg.mqttBroker = incomingBrk;
                hasBrokerBundle = true;
            }
            if (incomingUsr && std::strlen(incomingUsr) > 0) {
                devCfg.mqttUser = incomingUsr;
                hasBrokerBundle = true;
            }
            if (const char* mp = dataObj["mqtt_pass"]) {
                devCfg.mqttPass = mp;
            }
            if (incomingTok && std::strlen(incomingTok) > 0) {
                devCfg.bindToken = incomingTok;
                hasBrokerBundle = true;
            }
            if (incomingOtaKey && std::strlen(incomingOtaKey) > 0) {
                devCfg.otaHmacKey = incomingOtaKey;
            }
        }

        if (dataObj.containsKey("mqtt_port") || dataObj.containsKey("port")) {
            int p = dataObj["mqtt_port"] | (dataObj["port"] | 0);
            if (p <= 0 || p > 65535) {
                writeError(400);
                return;
            }
            if (ownerAuthorized) {
                devCfg.mqttPort = p;
            }
        }
        if (hasBrokerBundle) {
            devCfg.accountBound = true;
        }

        if (dataObj.containsKey("tank_radius_cm")) {
            float r = dataObj["tank_radius_cm"].as<float>();
            if (!std::isfinite(r) || r < 5.0f || r > 500.0f) {
                writeError(400);
                return;
            }
            devCfg.tankRadiusCm = r;
            devCfg.tankHeightCm = 2.0f * devCfg.tankRadiusCm;
        }
        if (dataObj.containsKey("tank_length_cm")) {
            float l = dataObj["tank_length_cm"].as<float>();
            if (!std::isfinite(l) || l < 10.0f || l > 2000.0f) {
                writeError(400);
                return;
            }
            devCfg.tankLengthCm = l;
        }
        if (dataObj.containsKey("tank_height_cm")) {
            float h = dataObj["tank_height_cm"].as<float>();
            if (!std::isfinite(h) || h < 10.0f || h > 1000.0f) {
                writeError(400);
                return;
            }
            devCfg.tankHeightCm = h;
        }
        if (dataObj.containsKey("propane_fraction")) {
            float pf = dataObj["propane_fraction"].as<float>();
            if (!std::isfinite(pf) || pf < 0.0f || pf > 1.0f) {
                writeError(400);
                return;
            }
            devCfg.propaneFraction = pf;
        }
        configRepo_.save(devCfg);
        if (configReloadCb_) {
            configReloadCb_();
        }
        notifyMdnsStateChange();
        writeError(0);
        return;
    }

    if (std::strcmp(uri, "/zeroconf/ota_unlock") == 0) {
        otaUnlocked_ = true;
        writeError(0);
        return;
    }

    writeError(404);
}

} // namespace glp::infra
