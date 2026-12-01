#include "Application/Services/ConfigService.h"
#include <cmath>

namespace glp::app {

bool ConfigService::load() {
    const bool ok = repo_.load(config_);
    config_.provisioned = repo_.isProvisioned();
    return ok;
}

bool ConfigService::applyRemoteUpdate(const RemoteConfigUpdate& update) {
    bool changed = false;

    if (update.tankRadiusCm && std::isfinite(*update.tankRadiusCm) &&
        *update.tankRadiusCm >= 5.0f && *update.tankRadiusCm <= 500.0f) {
        config_.tankRadiusCm = *update.tankRadiusCm;
        changed = true;
    }
    if (update.tankLengthCm && std::isfinite(*update.tankLengthCm) &&
        *update.tankLengthCm >= 10.0f && *update.tankLengthCm <= 2000.0f) {
        config_.tankLengthCm = *update.tankLengthCm;
        changed = true;
    }
    if (update.mqttBroker && !update.mqttBroker->empty() && !config_.accountBound) {
        config_.mqttBroker = *update.mqttBroker;
        changed = true;
    }
    if (update.mqttPort && *update.mqttPort > 0 && *update.mqttPort <= 65535 &&
        (!config_.accountBound || *update.mqttPort != 1883)) {
        config_.mqttPort = *update.mqttPort;
        changed = true;
    }
    if (update.otaHmacKey && !update.otaHmacKey->empty() &&
        (!config_.accountBound || config_.otaHmacKey.empty())) {
        config_.otaHmacKey = *update.otaHmacKey;
        changed = true;
    }

    if (update.tankHeightCm && std::isfinite(*update.tankHeightCm) &&
        *update.tankHeightCm >= 10.0f && *update.tankHeightCm <= 1000.0f) {
        config_.tankHeightCm = *update.tankHeightCm;
        changed = true;
    }
    if (update.mountOffsetCm && std::isfinite(*update.mountOffsetCm) &&
        *update.mountOffsetCm >= -200.0f && *update.mountOffsetCm <= 500.0f) {
        config_.mountOffsetCm = *update.mountOffsetCm;
        changed = true;
    }
    if (update.pressSlope && std::isfinite(*update.pressSlope) && *update.pressSlope > 0.0f) {
        config_.calibration.pressSlope = *update.pressSlope;
        changed = true;
    }
    if (update.pressOffset && std::isfinite(*update.pressOffset)) {
        config_.calibration.pressOffset = *update.pressOffset;
        changed = true;
    }
    if (update.tempRRef && std::isfinite(*update.tempRRef) && *update.tempRRef > 0.0f) {
        config_.calibration.tempRRef = *update.tempRRef;
        changed = true;
    }
    if (update.tempVExc && std::isfinite(*update.tempVExc) && *update.tempVExc > 0.0f) {
        config_.calibration.tempVExc = *update.tempVExc;
        changed = true;
    }
    if (update.tempOffsetC && std::isfinite(*update.tempOffsetC) &&
        *update.tempOffsetC >= -50.0f && *update.tempOffsetC <= 50.0f) {
        config_.calibration.tempOffsetC = *update.tempOffsetC;
        changed = true;
    }
    if (update.propaneFraction && std::isfinite(*update.propaneFraction) &&
        *update.propaneFraction >= 0.0f && *update.propaneFraction <= 1.0f) {
        config_.propaneFraction = *update.propaneFraction;
        changed = true;
    }
    if (update.sensorAxialCm && std::isfinite(*update.sensorAxialCm) &&
        *update.sensorAxialCm >= -500.0f && *update.sensorAxialCm <= 2000.0f) {
        config_.sensorAxialCm = *update.sensorAxialCm;
        changed = true;
    }
    if (update.refDistanceCm && std::isfinite(*update.refDistanceCm) &&
        *update.refDistanceCm >= 0.0f && *update.refDistanceCm <= 1000.0f) {
        config_.refDistanceCm = *update.refDistanceCm;
        changed = true;
    }

    if (!changed) return false;
    return repo_.save(config_);
}

} // namespace glp::app
