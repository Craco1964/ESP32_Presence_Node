#include "SensorsManager.h"

/* Wiring:
 *   ESP32-C6            LD2410C
 *   GG_TXPIN (GPIO 5) ── RX
 *   GG_RXPIN (GPIO 4) ── TX
 *   5V                ── VCC  (Attenzione: 5V, non 3.3V!)
 *   GND               ── GND
 */

SensorsManager::SensorsManager() {}

bool SensorsManager::begin() {
    // Inizializza la UART hardware Serial1 sui pin definiti in platformio.ini
    Serial1.begin(GG_BAUDRATE, SERIAL_8N1, GG_RXPIN, GG_TXPIN);
    delay(200);

    if (!radar.begin(Serial1)) {
        Serial.println("❌ Sensore Radar LD2410C non trovato (Controlla 5V, TX/RX e baudrate 256000)!");
        return false;
    }

    Serial.println("📡 Radar LD2410C Inizializzato via UART (Serial1)");
    
    // Nota: su LD2410C le soglie si salvano in memoria interna anche via app Bluetooth (HLKRadarTool).
    // De-commenta la riga sotto solo se vuoi forzare le soglie da codice a ogni avvio:
    // applyCustomThresholds();

    delay(300);
    return true;
}

void SensorsManager::update() {

    // --- GESTIONE RICHIESTA CALIBRAZIONE ---
    if (_calibrationRequested) {
        _calibrationRequested = false;
        Serial.println("ℹ️ [CALIBRAZIONE] Su LD2410C usa l'app Bluetooth 'HLKRadarTool' per tarare i gate in tempo reale.");
    }

    // --- LETTURA POLLING RADAR ---
    radar.read();

    if (radar.isConnected()) {
        bool present = radar.presenceDetected();
        bool moving = radar.movingTargetDetected();
        bool stationary = radar.stationaryTargetDetected();

        int rawStatus = 0;
        int rawDistance = 0;

        if (present) {
            if (moving) {
                rawStatus = 1; // MOTION
                rawDistance = radar.movingTargetDistance();
            } else if (stationary) {
                rawStatus = 2; // PRESENCE
                rawDistance = radar.stationaryTargetDistance();
            }
        }

        currentRadarPresence = present;
        currentRadarDistance = rawDistance;

        // Mantiene la stessa logica di protezione dello stato PRESENCE
        if (rawStatus == 0) {
            currentRadarStatus = 0;
        } else if (rawStatus == 1 && currentRadarStatus == 2) {
            // Resta in PRESENCE finché l'heartbeat non rileva uno spostamento reale
        } else {
            currentRadarStatus = rawStatus;
        }

        if (currentRadarPresence != lastRadarPresence || (currentRadarPresence && millis() - lastRadarUpdate > 250)) {
            lastRadarUpdate = millis();
            _radarUpdatedFlag = true;
            lastRadarPresence = currentRadarPresence;
        }
    }

    // --- LOGICA SOFTWARE "PRESENZA STATICA" E HEARTBEAT ---
    const int DISTANCE_TOLERANCE = 15;     
    const int REQUIRED_STABLE_SECONDS = 5; 

    static int savedDistance = 0;
    static int stableSeconds = 0;
    static unsigned long lastHeartbeat = 0;

    if (millis() - lastHeartbeat > 1000) {
        
        if (currentRadarStatus == 1 || currentRadarStatus == 2) { 
            if (savedDistance == 0) savedDistance = currentRadarDistance;

            int delta = abs(currentRadarDistance - savedDistance);
            
            if (delta <= DISTANCE_TOLERANCE) {
                if (stableSeconds < REQUIRED_STABLE_SECONDS) {
                    stableSeconds++; 
                }
                if (stableSeconds >= REQUIRED_STABLE_SECONDS) {
                    currentRadarStatus = 2; // PRESENCE
                    savedDistance = currentRadarDistance; 
                }
            } else {
                currentRadarStatus = 1; // MOTION
                savedDistance = currentRadarDistance;
                stableSeconds = 0;
            }
        } else { 
            stableSeconds = 0;
            savedDistance = 0;
        }

        String stateStr = (currentRadarStatus == 1) ? "🏃 MOTION  " : 
                          (currentRadarStatus == 2) ? "🧘 PRESENCE" : 
                                                      "👻 NONE    ";
        
        int logDistance = (currentRadarStatus == 0) ? 0 : currentRadarDistance;
        
        Serial.printf("💓 [LIVE] Stato: %s | Distanza: %4d cm | Stabilità: %ds | Loop: OK\n", 
                      stateStr.c_str(), logDistance, stableSeconds);
                      
        lastHeartbeat = millis();
    }
}

bool SensorsManager::radarUpdated() {
    return _radarUpdatedFlag;
}

void SensorsManager::clearRadarUpdated() {
    _radarUpdatedFlag = false;
}

void SensorsManager::requestCalibration() {
    _calibrationRequested = true;
}

void SensorsManager::factoryReset() {
    Serial.println("🔄 [FACTORY RESET] Ripristino valori di fabbrica LD2410C...");
    if (radar.requestFactoryReset()) {
        radar.requestRestart();
        Serial.println("⏳ Attendo il riavvio del sensore...");
        delay(2000);
        Serial.println("✅ [FACTORY RESET] Sensore LD2410C ripristinato!");
    } else {
        Serial.println("❌ [FACTORY RESET] Comando fallito.");
    }
}

void SensorsManager::applyCustomThresholds() {
    Serial.println("⚙️ [RADAR] Applicazione soglie personalizzate LD2410C (Gate 0-6)...");

    // Imposta gate massimo movimento (6 = ~4.5m), gate massimo presenza (6), timeout inattività (5s)
    radar.setMaxValues(6, 6, 5);

    // Imposta sensibilità (0-100, più basso = più sensibile) per i gate da 0 a 8
    for (uint8_t gate = 0; gate <= 8; gate++) {
        // Esempio: movimento a 50, presenza statica a 30
        radar.setGateSensitivityThreshold(gate, 50, 30);
    }

    Serial.println("✅ [RADAR] Soglie applicate e salvate nel sensore.");
}