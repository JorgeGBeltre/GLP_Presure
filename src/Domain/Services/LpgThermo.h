#pragma once

#include <algorithm>
#include <cmath>

namespace glp::domain {

/**
 * Termodinámica del GLP: densidad por tabla (propano/butano), masa y volumen
 * corregido a 15 °C (VCF). PURA, testeable en host.
 *
 * Correcciones de diseño:
 *   - Densidad por tabla interpolada (no la recta 0.58−0.00125(T−15)).
 *   - masa = ρ(T)·V_medido, sin double-count de temperatura.
 *   - V15 (facturación) es una salida SEPARADA, no un eslabón hacia la masa.
 */
class LpgThermo {
public:
    // Densidad de líquido saturado (kg/L) por componente. Referencia NIST/GPA
    // (valores a confirmar contra fuente citada). Pendiente monotónica con T.
    static constexpr int   kN            = 4;
    static constexpr float kTemp[kN]     = {-20.0f, 0.0f, 20.0f, 40.0f};
    static constexpr float kPropane[kN]  = {0.554f, 0.529f, 0.501f, 0.467f};
    static constexpr float kButane[kN]   = {0.615f, 0.601f, 0.579f, 0.556f};

    /** Densidad del líquido (kg/L) a T (°C), mezcla por fracción de propano [0..1]. */
    static float densityKgL(float tempC, float propaneFraction) {
        const float safeT = std::isfinite(tempC) ? tempC : 15.0f;
        const float safeFrac = std::isfinite(propaneFraction) ? std::clamp(propaneFraction, 0.0f, 1.0f) : 0.7f;
        const float rhoP = interp(safeT, kPropane);
        const float rhoB = interp(safeT, kButane);
        return safeFrac * rhoP + (1.0f - safeFrac) * rhoB;
    }

    /** Masa (kg) = densidad (kg/L) · volumen (L). */
    static float massKg(float densityKgL, float volumeLiters) {
        if (!std::isfinite(densityKgL) || !std::isfinite(volumeLiters) || volumeLiters < 0.0f) return 0.0f;
        return densityKgL * volumeLiters;
    }

    /** Volumen corregido a 15 °C (L) para facturación: masa / ρ(15). Salida separada. */
    static float volume15C(float massKg, float propaneFraction) {
        if (!std::isfinite(massKg) || massKg < 0.0f) return 0.0f;
        const float rho15 = densityKgL(15.0f, propaneFraction);
        return (rho15 > 0.0f) ? massKg / rho15 : 0.0f;
    }

    /**
     * Presión de vapor saturado (bar) por Antoine (constantes NIST, bar/Kelvin):
     * log10(P_bar) = A − B/(C + T_K), con T convertida a Kelvin internamente.
     * Mezcla ponderada por fracción de propano. Es un chequeo de consistencia
     * P↔T para la salud del sensor, NO alimenta la masa.
     */
    static float vaporPressureBar(float tempC, float propaneFraction) {
        const float tK = std::max(1.0f, tempC + 273.15f);
        const float pP = antoine(tK, 3.98292f, 819.296f, -24.417f);  // propano
        const float pB = antoine(tK, 4.35576f, 1175.581f, -2.071f);  // butano
        const float frac = std::clamp(propaneFraction, 0.0f, 1.0f);
        return frac * pP + (1.0f - frac) * pB;
    }

    /**
     * Derivada analítica dP/dT (bar/°C) de la presión de vapor respecto a la temperatura.
     * Utilizada por el Jacobiano del Filtro de Kalman Extendido (EKF): H = [0, dP/dT].
     */
    static float vaporPressureDerivativeBarPerC(float tempC, float propaneFraction) {
        const float tK = std::max(1.0f, tempC + 273.15f);
        const float dP_propane = antoineDerivative(tK, 3.98292f, 819.296f, -24.417f);
        const float dP_butane  = antoineDerivative(tK, 4.35576f, 1175.581f, -2.071f);
        const float frac = std::clamp(propaneFraction, 0.0f, 1.0f);
        return frac * dP_propane + (1.0f - frac) * dP_butane;
    }

    /**
     * Inversa de vaporPressureBar: temperatura (°C) a partir de la presión de vapor
     * (bar), por bisección (la curva es monótona creciente). Conservada para utilidades
     * y chequeos fuera del loop principal del EKF.
     */
    static float temperatureFromVaporPressure(float pBar, float propaneFraction) {
        float lo = -40.0f, hi = 60.0f;                 // rango operativo del GLP
        for (int i = 0; i < 30; ++i) {
            const float mid = 0.5f * (lo + hi);
            if (vaporPressureBar(mid, propaneFraction) < pBar) lo = mid; else hi = mid;
        }
        return 0.5f * (lo + hi);
    }

    /**
     * Velocidad del sonido en el VAPOR de GLP (m/s): c = √(γ·Z·R·T/M), gas real con
     * factor de compresibilidad Z≈0.8 a saturación. γ y M ponderados por composición.
     * Propano puro a 25 °C ≈ 225 m/s (NO los 343 del aire).
     */
    static float soundSpeedVaporMs(float tempC, float propaneFraction) {
        const float frac  = std::clamp(propaneFraction, 0.0f, 1.0f);
        const float gamma = frac * 1.13f   + (1.0f - frac) * 1.09f;    // propano/butano
        const float M     = frac * 0.0441f + (1.0f - frac) * 0.0581f;  // kg/mol
        const float Z     = 0.80f;                                     // compresibilidad (saturado)
        const float R     = 8.314f;
        const float tK    = std::max(1.0f, tempC + 273.15f);
        return std::sqrt(gamma * Z * R * tK / M);
    }

private:
    static float antoine(float tK, float A, float B, float C) {
        const float denom = C + tK;
        if (denom <= 0.0f) return 0.0f;
        return std::pow(10.0f, A - B / denom);
    }

    static float antoineDerivative(float tK, float A, float B, float C) {
        const float denom = C + tK;
        if (denom <= 0.0f) return 0.0f;
        const float p = antoine(tK, A, B, C);
        constexpr float kLn10 = 2.302585092994046f;
        return kLn10 * p * B / (denom * denom);
    }

    /** Interpolación lineal; fuera del rango de la tabla, clamp al extremo. */
    static float interp(float t, const float table[kN]) {
        if (t <= kTemp[0])      return table[0];
        if (t >= kTemp[kN - 1]) return table[kN - 1];
        for (int i = 1; i < kN; ++i) {
            if (t <= kTemp[i]) {
                const float f = (t - kTemp[i - 1]) / (kTemp[i] - kTemp[i - 1]);
                return table[i - 1] + f * (table[i] - table[i - 1]);
            }
        }
        return table[kN - 1];
    }
};

} // namespace glp::domain
