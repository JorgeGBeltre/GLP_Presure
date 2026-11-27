#include "Infrastructure/Net/LanZeroconfServer.h"
#include "Infrastructure/Config/nvs_config.h"
#include "Application/Services/CryptoUtils.h"
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <WiFi.h>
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

void LanZeroconfServer::registerEndpoint(const char* uri) {
    server_.on(uri, HTTP_POST, [this, uri]() {
        String body = server_.arg("plain");
        char responseBuf[896] = {0};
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
        std::snprintf(reinterpret_cast<char*>(rawIv), sizeof(rawIv), "%015u", sequence_);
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

    if (rawBody.length() == 0 || rawBody.length() > 1024) {
        writeError(400);
        return;
    }

    StaticJsonDocument<768> outerDoc;
    if (deserializeJson(outerDoc, rawBody) != DeserializationError::Ok) {
        writeError(400);
        return;
    }

    bool isEncrypted = outerDoc["encrypt"].as<bool>();
    char decryptedJson[512] = {0};
    StaticJsonDocument<512> innerDoc;
    JsonVariant dataObj;

    domain::DeviceConfig devCfg;
    configRepo_.load(devCfg);

    const bool isPublicReadUri =
        std::strcmp(uri, "/zeroconf/info") == 0 ||
        std::strcmp(uri, "/zeroconf/signal_strength") == 0;
    if (isAccountBound() && !isEncrypted && !isPublicReadUri) {
        writeError(401);
        return;
    }

    if (isEncrypted) {
        const char* ivB64 = outerDoc["iv"];
        const char* dataB64 = outerDoc["data"];
        if (!ivB64 || !dataB64 || devCfg.deviceKey.empty()) {
            writeError(400);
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
        bool hasBrokerBundle = false;
        if (const char* brk = dataObj["mqtt_broker"] | (dataObj["serverName"] | dataObj["server"])) {
            if (std::strlen(brk) > 0) {
                devCfg.mqttBroker = brk;
                hasBrokerBundle = true;
            }
        }
        if (dataObj.containsKey("mqtt_port") || dataObj.containsKey("port")) {
            int p = dataObj["mqtt_port"] | (dataObj["port"] | 0);
            if (p > 0 && p <= 65535) devCfg.mqttPort = p;
        }
        if (const char* usr = dataObj["mqtt_user"] | (dataObj["apikey"] | dataObj["account"])) {
            if (std::strlen(usr) > 0) {
                devCfg.mqttUser = usr;
                hasBrokerBundle = true;
            }
        }
        if (const char* mp = dataObj["mqtt_pass"]) {
            devCfg.mqttPass = mp;
        }
        if (const char* tok = dataObj["bind_token"] | dataObj["token"]) {
            if (std::strlen(tok) > 0) {
                devCfg.bindToken = tok;
                hasBrokerBundle = true;
            }
        }
        if (hasBrokerBundle) {
            devCfg.accountBound = true;
        }
        if (dataObj.containsKey("tank_radius_cm")) {
            devCfg.tankRadiusCm = dataObj["tank_radius_cm"].as<float>();
            devCfg.tankHeightCm = 2.0f * devCfg.tankRadiusCm;
        }
        if (dataObj.containsKey("tank_length_cm")) {
            devCfg.tankLengthCm = dataObj["tank_length_cm"].as<float>();
        }
        if (dataObj.containsKey("tank_height_cm")) {
            devCfg.tankHeightCm = dataObj["tank_height_cm"].as<float>();
        }
        if (dataObj.containsKey("propane_fraction")) {
            devCfg.propaneFraction = dataObj["propane_fraction"].as<float>();
        }
        configRepo_.save(devCfg);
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
