#ifndef SENSORSMANAGER_H
#define SENSORSMANAGER_H

#include <Arduino.h>
#include "Config.h"
#include <ld2410.h>

class SensorsManager {
public:
    SensorsManager();
    bool begin();
    
    void update(); 

    bool getRadarPresence() const { return currentRadarPresence; }
    int getRadarDistance() const { return currentRadarDistance; }
    
    // --- NUOVO: Restituisce 0 (Vuoto), 1 (Movimento), 2 (Presenza Statica) ---
    int getRadarStatus() const { return currentRadarStatus; } 

    unsigned long getLastRadarUpdateTime() const { return lastRadarUpdate; }
    bool radarUpdated();
    void clearRadarUpdated();

    void requestCalibration();
    void factoryReset();
    void applyCustomThresholds();

    void setGlobalThreshold(uint8_t moveThr, uint8_t statThr);

    bool getPirState() const { return _pirActive; }
    bool getPirRecent(unsigned long holdMs = 4000) const;

    void setPirEnabled(bool enabled);
    bool isPirEnabled() const { return _pirEnabled; }

private:
   
    bool firstRun = true;

    ld2410 radar;
    bool currentRadarPresence = false;
    int currentRadarDistance = 0;
    int currentRadarStatus = 0; 

    bool lastRadarPresence = false;
    unsigned long lastRadarUpdate = 0;
    bool _radarUpdatedFlag = false;

    bool _calibrationRequested = false;

    bool _resetRequested = false;
    
    void runAutoCalibration();

    bool _thresholdUpdateRequested = false;
    uint8_t _pendingMoveThr = 35;
    uint8_t _pendingStatThr = 25;

    static const int PIR_PIN = 0;
    bool _pirActive = false;
    bool _lastPirState = false;
    unsigned long _lastPirTriggerTime = 0;
    bool _pirEnabled = false;
};

#endif