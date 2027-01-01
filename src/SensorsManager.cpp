#include "SensorsManager.h"

/* Wiring:
 *   ESP32-C6            LD2410C
 *   GG_TXPIN (GPIO 5) ── RX
 *   GG_RXPIN (GPIO 4) ── TX
 *   5V                ── VCC  (Attenzione: 5V, non 3.3V!)
 *   GND               ── GND
 */

SensorsManager::SensorsManager() {}

bool SensorsManager::begin()
{
    pinMode(PIR_PIN, _pirEnabled ? INPUT : INPUT_PULLDOWN);
    Serial.printf("⚡ PIR AM312 Inizializzato su GPIO %d\n", PIR_PIN);

    // Inizializza la UART hardware Serial1 sui pin definiti in platformio.ini
    Serial1.begin(GG_BAUDRATE, SERIAL_8N1, GG_RXPIN, GG_TXPIN);
    delay(200);

    if (!radar.begin(Serial1))
    {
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

void SensorsManager::update()
{

    // --- GESTIONE RICHIESTA CALIBRAZIONE ---
    if (_calibrationRequested)
    {
        _calibrationRequested = false;
        // Serial.println("ℹ️ [CALIBRAZIONE] Su LD2410C usa l'app Bluetooth 'HLKRadarTool' per tarare i gate in tempo reale.");
        runAutoCalibration();
    }

    // --- GESTIONE FACTORY RESET (Nel loop, fuori dal WebServer) ---
    if (_resetRequested)
    {
        _resetRequested = false;
        Serial.println("🔄 [FACTORY RESET] Ripristino valori di fabbrica LD2410C...");
        if (radar.requestFactoryReset())
        {
            radar.requestRestart();
            Serial.println("⏳ Attendo il riavvio del sensore...");
            delay(2000);
            Serial.println("✅ [FACTORY RESET] Sensore LD2410C ripristinato!");
        }
        else
        {
            Serial.println("❌ [FACTORY RESET] Comando fallito.");
        }
    }

    // --- GESTIONE AGGIORNAMENTO SOGLIA IN TEMPO REALE ---
    if (_thresholdUpdateRequested) {
        _thresholdUpdateRequested = false;
        Serial.printf("⚙️ [RADAR] Applico nuova soglia -> Mov: %u | Stat: %u\n", _pendingMoveThr, _pendingStatThr);
        for (uint8_t gate = 0; gate <= 8; gate++) {
            radar.setGateSensitivityThreshold(gate, _pendingMoveThr, _pendingStatThr);
            delay(30);
        }
        Serial.println("✅ [RADAR] Nuove soglie salvate nel sensore!");
    }
    
    // --- LETTURA ISTANTANEA PIR (AM312) ---
    if (_pirEnabled) {
        bool pirNow = (digitalRead(PIR_PIN) == HIGH);
        if (pirNow) {
            _lastPirTriggerTime = millis();
            if (!_lastPirState) {
                Serial.println("⚡ [PIR] Movimento istantaneo rilevato!");
            }
        }
        _lastPirState = pirNow;
        _pirActive = pirNow;
    } else {
        _pirActive = false;
        _lastPirState = false;
    }

    // --- LETTURA POLLING RADAR ---
    radar.read();

    if (radar.isConnected())
    {
        bool present = radar.presenceDetected();
        bool moving = radar.movingTargetDetected();
        bool stationary = radar.stationaryTargetDetected();

        int rawStatus = 0;
        int rawDistance = 0;

        if (present)
        {
            if (moving)
            {
                rawStatus = 1; // MOTION
                rawDistance = radar.movingTargetDistance();
            }
            else if (stationary)
            {
                rawStatus = 2; // PRESENCE
                rawDistance = radar.stationaryTargetDistance();
            }
        }

        currentRadarPresence = present;
        currentRadarDistance = rawDistance;

        // Mantiene la stessa logica di protezione dello stato PRESENCE
        if (rawStatus == 0)
        {
            currentRadarStatus = 0;
        }
        else if (rawStatus == 1 && currentRadarStatus == 2)
        {
            // Resta in PRESENCE finché l'heartbeat non rileva uno spostamento reale
        }
        else
        {
            currentRadarStatus = rawStatus;
        }

        if (currentRadarPresence != lastRadarPresence || (currentRadarPresence && millis() - lastRadarUpdate > 250))
        {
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

    if (millis() - lastHeartbeat > 1000)
    {

        if (currentRadarStatus == 1 || currentRadarStatus == 2)
        {
            if (savedDistance == 0)
                savedDistance = currentRadarDistance;

            int delta = abs(currentRadarDistance - savedDistance);

            if (delta <= DISTANCE_TOLERANCE)
            {
                if (stableSeconds < REQUIRED_STABLE_SECONDS)
                {
                    stableSeconds++;
                }
                if (stableSeconds >= REQUIRED_STABLE_SECONDS)
                {
                    currentRadarStatus = 2; // PRESENCE
                    savedDistance = currentRadarDistance;
                }
            }
            else
            {
                currentRadarStatus = 1; // MOTION
                savedDistance = currentRadarDistance;
                stableSeconds = 0;
            }
        }
        else
        {
            stableSeconds = 0;
            savedDistance = 0;
        }

        String stateStr = (currentRadarStatus == 1) ? "🏃 MOTION  " : (currentRadarStatus == 2) ? "🧘 PRESENCE"
                                                                                                : "👻 NONE    ";

        int logDistance = (currentRadarStatus == 0) ? 0 : currentRadarDistance;

        const char* pirStr = !_pirEnabled ? "DIS" : (_pirActive ? "ON " : "OFF");
        
        Serial.printf("💓 [LIVE] Stato: %s | Distanza: %4d cm | PIR: %s | Stabilità: %ds | Loop: OK\n",
              stateStr.c_str(), logDistance, pirStr, stableSeconds);

        lastHeartbeat = millis();
    }
}

bool SensorsManager::radarUpdated()
{
    return _radarUpdatedFlag;
}

void SensorsManager::clearRadarUpdated()
{
    _radarUpdatedFlag = false;
}

void SensorsManager::requestCalibration()
{
    _calibrationRequested = true;
}

void SensorsManager::factoryReset()
{
    _resetRequested = true;
}

void SensorsManager::applyCustomThresholds()
{
    Serial.println("⚙️ [RADAR] Applicazione soglie personalizzate LD2410C (Gate 0-6)...");

    // Imposta gate massimo movimento (6 = ~4.5m), gate massimo presenza (6), timeout inattività (5s)
    radar.setMaxValues(6, 6, 5);

    // Imposta sensibilità (0-100, più basso = più sensibile) per i gate da 0 a 8
    for (uint8_t gate = 0; gate <= 8; gate++)
    {
        // Esempio: movimento a 50, presenza statica a 30
        radar.setGateSensitivityThreshold(gate, 50, 30);
    }

    Serial.println("✅ [RADAR] Soglie applicate e salvate nel sensore.");
}

void SensorsManager::runAutoCalibration()
{
    Serial.println("\n⚠️ [CALIBRAZIONE LD2410C] Inizio tra 5 secondi... USCIRE DALLA STANZA!");
    for (int i = 5; i > 0; i--)
    {
        Serial.printf("⏳ -%d...\n", i);
        delay(1000);
    }

    Serial.println("⚙️ [CALIBRAZIONE] Campionamento rumore di fondo (10 sec)...");
    uint8_t maxMoveNoise = 0;
    uint8_t maxStatNoise = 0;
    unsigned long startTime = millis();

    while (millis() - startTime < 10000)
    {
        radar.read();
        if (radar.isConnected())
        {
            uint8_t mEnergy = radar.movingTargetEnergy();
            uint8_t sEnergy = radar.stationaryTargetEnergy();
            if (mEnergy > maxMoveNoise)
                maxMoveNoise = mEnergy;
            if (sEnergy > maxStatNoise)
                maxStatNoise = sEnergy;
        }
        delay(20);
    }

    // Margine a +0 (o +5 se noti falsi positivi) e limite minimo abbassato a 15 / 10
    uint8_t newMoveThr = constrain(maxMoveNoise, 15, 95);
    uint8_t newStatThr = constrain(maxStatNoise, 10, 95);

    Serial.printf("📊 [CALIBRAZIONE] Picco rumore -> Mov: %u | Stat: %u\n", maxMoveNoise, maxStatNoise);
    Serial.printf("💾 [CALIBRAZIONE] Nuove soglie -> Mov: %u | Stat: %u\n", newMoveThr, newStatThr);

    for (uint8_t gate = 0; gate <= 8; gate++)
    {
        radar.setGateSensitivityThreshold(gate, newMoveThr, newStatThr);
        delay(30);
    }

    Serial.println("✅ [CALIBRAZIONE] Completata! Riprendo il funzionamento normale.\n");
}

void SensorsManager::setGlobalThreshold(uint8_t moveThr, uint8_t statThr)
{
    _pendingMoveThr = constrain(moveThr, 10, 95);
    _pendingStatThr = constrain(statThr, 10, 95);
    _thresholdUpdateRequested = true;
}

void SensorsManager::setPirEnabled(bool enabled) {
    _pirEnabled = enabled;
    pinMode(PIR_PIN, _pirEnabled ? INPUT : INPUT_PULLDOWN);
    if (!_pirEnabled) {
        _pirActive = false;
        _lastPirState = false;
        _lastPirTriggerTime = 0;
    }
    Serial.printf("⚡ [PIR] Sensore %s (GPIO %d -> %s)\n",
                  _pirEnabled ? "ABILITATO" : "DISABILITATO",
                  PIR_PIN,
                  _pirEnabled ? "INPUT" : "INPUT_PULLDOWN");
}

bool SensorsManager::getPirRecent(unsigned long holdMs) const {
    if (!_pirEnabled) return false;
    return _pirActive || (_lastPirTriggerTime > 0 && (millis() - _lastPirTriggerTime) < holdMs);
}