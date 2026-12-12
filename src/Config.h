#pragma once
#include <Arduino.h>


// --- Pinout Radar LD2420 (I PIN CORRETTI!) ---
#define PIN_RADAR_RX  5  // Collegato al  TX del Radar (OT1) - filo giallo radar
#define PIN_RADAR_TX  4  // Collegato all'RX del Radar (RX1) - filo nero radar
#define PIN_RADAR_OUT 6  // Pin di presenza  del Radar (OT2)  - filo nero

// --- Identità Univoca Nodo ---
#define MDNS_HOSTNAME "smartcontroller2"   // Raggiungibile su http://smartcontroller2.local
#define AP_SSID       "Setup_Sensore_2"    // Nome AP di fallback univoco