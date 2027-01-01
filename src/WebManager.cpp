#include "WebManager.h"
#include "HueManager.h"
#include <time.h> // <-- NUOVO: Aggiunta per la gestione del tempo
#include <map>


WebManager::WebManager(SensorsManager* sensors, HueManager* hue) : _sensors(sensors), _hue(hue) {
    _server = new AsyncWebServer(80);
}

void WebManager::begin() {
    if(!LittleFS.begin(true)){ Serial.println("Errore LittleFS"); }

    // Hue Config Lettura
    _preferences.begin("hue_cfg", true);
    _hueBridgeIp = _preferences.getString("ip", "");
    _hueToken = _preferences.getString("token", "");
    _hueSelectedLights = _preferences.getString("lights", "");
    _preferences.end();

    // Stato PIR all'avvio
    _preferences.begin("radar_cfg", true);
    bool pirEn = _preferences.getBool("pirEnabled", false);
    _preferences.end();
    if (_sensors) _sensors->setPirEnabled(pirEn);

    if (_hueBridgeIp != "" && _hueToken != "") {
        _isHueConfigured = true;
        Serial.printf("🏠 Trovata configurazione Hue: %s\n", _hueBridgeIp.c_str());
    } else {
        _isHueConfigured = false;
        Serial.println("ℹ️ Nessuna configurazione Hue. Modalità Setup.");
    }

    setupWiFi();
    
    if (MDNS.begin(MDNS_HOSTNAME)) { 
        MDNS.addService("http", "tcp", 80); // Rende il nodo visibile agli scanner mDNS
        Serial.printf("mDNS: http://%s.local\n", MDNS_HOSTNAME);
    }

    setupRoutes();
    _server->begin();
    Serial.println("Server Web avviato!");
}

void WebManager::update() {
    // 1. Riavvio manuale (es. cambio credenziali Wi-Fi)
    if (_shouldReboot) {
        Serial.println("Riavvio in corso per applicare credenziali...");
        delay(1000);
        ESP.restart();
    }

    // 2. 🧹 MANUTENZIONE NOTTURNA (Pulizia RAM)
    static unsigned long lastTimeCheck = 0;
    if (millis() - lastTimeCheck > 30000) {
        lastTimeCheck = millis();
        
        // Il riavvio è permesso SOLO se la scheda è accesa da almeno 10 minuti (600.000 ms)
        if (millis() > 600000) { 
            struct tm timeinfo;
            if (getLocalTime(&timeinfo, 10)) { 
                // Impostato per le 04:00 del mattino
                if (timeinfo.tm_hour == 4 && timeinfo.tm_min == 0) {
                    Serial.println("\n🧹 [SYSTEM] Manutenzione notturna in corso... Riavvio!");
                    delay(1000);
                    ESP.restart();
                }
            }
        }
    }

    // 3. 🐕 WATCHDOG WI-FI (IL SALVAVITA)
    // Non eseguiamo il controllo se siamo in modalità Access Point (Setup iniziale)
    if (!isAPMode()) {
        static unsigned long wifiLostTime = millis();
        
        if (WiFi.status() == WL_CONNECTED) {
            wifiLostTime = millis(); // Finché è connesso, resetta il timer
        } else {
            // Se la connessione manca per più di 5 minuti (300.000 ms)
            if (millis() - wifiLostTime > 300000) {
                Serial.println("❌ [WATCHDOG] Wi-Fi perso da oltre 5 minuti. Riavvio di emergenza!");
                delay(1000);
                ESP.restart();
            }
        }
    }
}

bool WebManager::isAPMode() const {
    return WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA;
}

String WebManager::getSSID() const {
    return (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : WiFi.softAPSSID();
}

String WebManager::getIP() const {
    return (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
}

void WebManager::setupWiFi() {
    _preferences.begin("wifi_cfg", true); 
    String saved_ssid = _preferences.getString("ssid", "");
    String saved_pass = _preferences.getString("password", "");
    _preferences.end();

    if (saved_ssid == "") {
        Serial.println("Nessuna rete salvata. Avvio Access Point...");
        WiFi.mode(WIFI_AP);
        WiFi.softAP(AP_SSID, "12345678");
    } else {
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        WiFi.begin(saved_ssid.c_str(), saved_pass.c_str());
        
        int retries = 0;
        while (WiFi.status() != WL_CONNECTED && retries < 20) {
            delay(500); Serial.print("."); retries++;
        }

        if (WiFi.status() != WL_CONNECTED) {
            Serial.println("\nWi-Fi non trovato. Fallback AP...");
            WiFi.mode(WIFI_AP);
            WiFi.softAP(AP_SSID, "12345678");        
        } else {
            // --- NUOVO: SINCRONIZZAZIONE SERVER NTP DOPO LA CONNESSIONE WIFI ---
            Serial.println("\nWi-Fi Connesso! Configuro l'orologio NTP...");
            // Evita che il wi-fi vada in sleep mode per non perdere la sincronizzazione del tempo  
            WiFi.setSleep(false); // <-- TODO V2.0: Toggle da App React
            configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.nist.gov");
        }
    }
}

void WebManager::setupRoutes() {
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Origin", "*");
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Headers", "Origin, X-Requested-With, Content-Type, Accept");

    _server->onNotFound([](AsyncWebServerRequest *request) {
        if (request->method() == HTTP_OPTIONS) request->send(200);
        else request->send(404, "text/plain", "Not found");
    });

    _server->serveStatic("/", LittleFS, "/").setDefaultFile("index.html");

    // 1. GET Parametri Radar e Automazione
    _server->on("/api/settings/radar", HTTP_GET, [this](AsyncWebServerRequest *request){
        _preferences.begin("radar_cfg", true);
        int sens = _preferences.getInt("sensitivity", 250);
        int timeo = _preferences.getInt("timeout", 60);
        bool autoEn = _preferences.getBool("automation", true);
        bool ignOn = _preferences.getBool("ignoreIfOn", false);
        int radarThr = _preferences.getInt("radarThreshold", 35);
        bool pirEn = _preferences.getBool("pirEnabled", false);

        String rulesStr = _preferences.getString("rules", "[]");
        _preferences.end();
        
        String response = "{\"sensitivity\":" + String(sens) + ",\"timeout\":" + String(timeo) + ",\"radarThreshold\":" + String(radarThr) + ",\"automationEnabled\":" + (autoEn?"true":"false") + ",\"ignoreIfOn\":" + (ignOn?"true":"false") + ",\"pirEnabled\":" + (pirEn?"true":"false") + ",\"rules\":" + rulesStr + "}";
        request->send(200, "application/json", response);
    });

    // 2. POST Parametri (AGGIORNATO PER LE REGOLE)
    AsyncCallbackJsonWebHandler* radarSettingsHandler = new AsyncCallbackJsonWebHandler("/api/settings/radar", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        JsonObject jsonObj = json.as<JsonObject>();
        
        _preferences.begin("radar_cfg", false);
        _preferences.putInt("sensitivity", jsonObj["sensitivity"] | 250);
        _preferences.putInt("timeout", jsonObj["timeout"] | 60);
        _preferences.putBool("automation", jsonObj["automationEnabled"] | true);

        // Salviamo il nuovo parametro in memoria in modo sicuro
        if (!jsonObj["ignoreIfOn"].isNull()) {
            _preferences.putBool("ignoreIfOn", jsonObj["ignoreIfOn"].as<bool>());
        }

        if (!jsonObj["pirEnabled"].isNull()) {
            bool pirEn = jsonObj["pirEnabled"].as<bool>();
            _preferences.putBool("pirEnabled", pirEn);
            if (_sensors) _sensors->setPirEnabled(pirEn);
        }
        
        if (!jsonObj["rules"].isNull()) {
            String rulesStr;
            serializeJson(jsonObj["rules"], rulesStr); // Converte l'array JSON in stringa testuale
            _preferences.putString("rules", rulesStr); // Lo salva in NVRAM in modo sicuro
        }
        if (!jsonObj["radarThreshold"].isNull()) {
            int oldThr = _preferences.getInt("radarThreshold", 35);
            int newThr = jsonObj["radarThreshold"].as<int>();
            _preferences.putInt("radarThreshold", newThr);
            if (newThr != oldThr && _sensors) {
                // La presenza statica resta leggermente più sensibile (-10) rispetto al movimento
                _sensors->setGlobalThreshold(newThr, max(10, newThr - 10));
            }
        }
        
        _preferences.end();

        if (_hue) _hue->reloadConfig(); 
        
        request->send(200, "application/json", "{\"status\":\"saved\"}");
    });
    _server->addHandler(radarSettingsHandler);

    // 3. API MANUAL
    AsyncCallbackJsonWebHandler* manualHueHandler = new AsyncCallbackJsonWebHandler("/api/hue/manual", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        JsonObject jsonObj = json.as<JsonObject>();
        bool state = jsonObj["state"] | false;
        
        if (_hue) {
            _hue->forceLightsState(state); // Questa chiamata ora ignora la luminosità (accende all'ultima nota)
            
            _preferences.begin("radar_cfg", false);
            _preferences.putBool("automation", state); 
            _preferences.end();
            
            _hue->reloadConfig(); 
            Serial.printf("🔒 [MANUAL] Forzato %s: Automazione Radar riscritta a %s\n", state ? "ON" : "OFF", state ? "ATTIVA" : "DISATTIVATA");
        }
        
        request->send(200, "application/json", "{\"status\":\"ok\"}");
    });
    _server->addHandler(manualHueHandler);

    // 4. Endpoint Calibrazione
    _server->on("/api/sensors/calibrate", HTTP_POST, [this](AsyncWebServerRequest *request){
        _sensors->requestCalibration();
        request->send(200, "application/json", "{\"status\":\"started\"}");
    });

    // 5. Endpoint Reset
    _server->on("/api/sensors/reset", HTTP_POST, [this](AsyncWebServerRequest *request){
        _sensors->factoryReset();
        request->send(200, "application/json", "{\"status\":\"reset\"}");
    });

    // 6. Endpoint Riavvio ESP32
    _server->on("/api/system/reboot", HTTP_POST, [this](AsyncWebServerRequest *request){
        request->send(200, "application/json", "{\"status\":\"rebooting\"}");
        _shouldReboot = true;
    });

    _server->on("/api/wifi/scan", HTTP_GET, [](AsyncWebServerRequest *request){
        int n = WiFi.scanNetworks();
        JsonDocument doc;
        JsonArray networks = doc["networks"].to<JsonArray>();
        for (int i = 0; i < n; ++i) { networks.add(WiFi.SSID(i)); }
        String response;
        serializeJson(doc, response);
        request->send(200, "application/json", response);
    });

    AsyncCallbackJsonWebHandler* connectHandler = new AsyncCallbackJsonWebHandler("/api/wifi/connect", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        String new_ssid = json["ssid"].as<String>();
        String new_pass = json["password"].as<String>();
        
        _preferences.begin("wifi_cfg", false); 
        _preferences.putString("ssid", new_ssid);
        _preferences.putString("password", new_pass);
        _preferences.end();
        
        request->send(200, "application/json", "{\"status\":\"ok\"}");
        _shouldReboot = true; 
    });
    _server->addHandler(connectHandler);

    _server->on("/api/wifi/status", HTTP_GET, [this](AsyncWebServerRequest *request){
        JsonDocument doc;
        if (WiFi.status() == WL_CONNECTED) {
            doc["status"] = "connected"; doc["ip"] = getIP(); doc["ssid"] = getSSID();
        } else {
            doc["status"] = "ap"; doc["ip"] = getIP(); doc["ssid"] = getSSID();
        }
        String response;
        serializeJson(doc, response);
        request->send(200, "application/json", response);
    });

    _server->on("/api/sensors", HTTP_GET, [this](AsyncWebServerRequest *request){
        JsonDocument doc;
        
        doc["lastRadarUpdate"]   = _sensors->getLastRadarUpdateTime();
        doc["lastRadarPresence"] = _sensors->getRadarPresence();
        doc["lastRadarDistance"] = _sensors->getRadarDistance();
        
        int status = _sensors->getRadarStatus();
        doc["radarStatus"] = status; 
        doc["pirActive"] = _sensors->getPirRecent(1500); //_sensors->getPirState();
        doc["lastRadarDistance"] = (status == 0) ? 0 : _sensors->getRadarDistance();

        if (_hue) {
            doc["hueLightOn"] = _hue->isLightOn();
        } else {
            doc["hueLightOn"] = false;
        }

        String response;
        serializeJson(doc, response);
        request->send(200, "application/json", response);
    });

    _server->on("/api/hue/proxy", HTTP_OPTIONS, [](AsyncWebServerRequest *request){ request->send(200); });
    
    _server->on("/api/hue-discovery", HTTP_GET, [](AsyncWebServerRequest *request) {
        WiFiClientSecure client; client.setInsecure();
        HTTPClient http;
        http.begin(client, "https://discovery.meethue.com/");
        int httpCode = http.GET();
        if (httpCode > 0) request->send(200, "application/json", http.getString());
        else request->send(500, "application/json", "[]"); 
        http.end();
    });

    _server->on("/api/hue/status", HTTP_GET, [this](AsyncWebServerRequest *request){
        JsonDocument doc;
        doc["configured"] = _isHueConfigured; doc["ip"] = _hueBridgeIp;
        doc["token"] = _hueToken; doc["lights"] = _hueSelectedLights;
        String response;
        serializeJson(doc, response);
        request->send(200, "application/json", response);
    });

    _server->on("/api/hue/scenes", HTTP_GET, [this](AsyncWebServerRequest *request){
    if (!_isHueConfigured) {
        request->send(200, "application/json", "[]");
        return;
    }

    JsonDocument outDoc;
    JsonArray list = outDoc.to<JsonArray>();
    std::map<String, String> groupNames;

    // 0. Legge i nomi di Stanze e Zone (per distinguere le varie "Luce naturale")
    const char* groupEndpoints[2] = { "/clip/v2/resource/room", "/clip/v2/resource/zone" };
    for (int i = 0; i < 2; i++) {
        WiFiClientSecure client; client.setInsecure();
        HTTPClient http; http.setTimeout(5000);
        http.begin(client, "https://" + _hueBridgeIp + groupEndpoints[i]);
        http.addHeader("hue-application-key", _hueToken);
        if (http.GET() == 200) {
            String body = http.getString();
            JsonDocument filter;
            filter["data"][0]["id"] = true;
            filter["data"][0]["metadata"]["name"] = true;
            JsonDocument doc;
            if (!deserializeJson(doc, body, DeserializationOption::Filter(filter))) {
                for (JsonObject g : doc["data"].as<JsonArray>()) {
                    groupNames[g["id"].as<String>()] = g["metadata"]["name"].as<String>();
                }
            }
        }
        http.end();
    }

    // 1. Smart Scenes v2 (es. Luce Naturale) con nome stanza
    {
        WiFiClientSecure client; client.setInsecure();
        HTTPClient http; http.setTimeout(5000);
        http.begin(client, "https://" + _hueBridgeIp + "/clip/v2/resource/smart_scene");
        http.addHeader("hue-application-key", _hueToken);
        int codeV2 = http.GET();
        Serial.printf("🎬 [SCENES-V2] HTTP %d\n", codeV2);
        if (codeV2 == 200) {
            String body = http.getString();
            JsonDocument filterV2;
            filterV2["data"][0]["id"] = true;
            filterV2["data"][0]["metadata"]["name"] = true;
            filterV2["data"][0]["group"]["rid"] = true;

            JsonDocument docV2;
            DeserializationError err = deserializeJson(docV2, body, DeserializationOption::Filter(filterV2));
            if (err) {
                Serial.printf("❌ [SCENES-V2] Errore JSON: %s\n", err.c_str());
            } else {
                for (JsonObject s : docV2["data"].as<JsonArray>()) {
                    String rid = s["group"]["rid"].as<String>();
                    String roomPrefix = (groupNames.count(rid) && groupNames[rid].length() > 0) ? (groupNames[rid] + " — ") : "";
                    JsonObject item = list.add<JsonObject>();
                    item["id"] = "v2:" + s["id"].as<String>();
                    item["name"] = "✨ " + roomPrefix + s["metadata"]["name"].as<String>();
                    item["groupName"] = groupNames.count(rid) ? groupNames[rid] : "";
                }
            }
        }
        http.end();
    }

    // 2. Scene classiche v1 (con getString() per gestire correttamente chunked)
    {
        WiFiClientSecure client; client.setInsecure();
        HTTPClient http; http.setTimeout(6000);
        http.begin(client, "https://" + _hueBridgeIp + "/api/" + _hueToken + "/scenes");
        int codeV1 = http.GET();
        Serial.printf("🎬 [SCENES-V1] HTTP %d\n", codeV1);
        if (codeV1 == 200) {
            String body = http.getString();
            JsonDocument filterV1;
            filterV1["*"]["name"] = true;
            filterV1["*"]["group"] = true;

            JsonDocument docV1;
            DeserializationError err = deserializeJson(docV1, body, DeserializationOption::Filter(filterV1));
            if (err) {
                Serial.printf("❌ [SCENES-V1] Errore JSON: %s\n", err.c_str());
            } else {
                for (JsonPair kv : docV1.as<JsonObject>()) {
                    String sName = kv.value()["name"].as<String>();
                    if (sName.length() > 0) {
                        JsonObject item = list.add<JsonObject>();
                        item["id"] = String(kv.key().c_str());
                        item["name"] = "🎨 " + sName;
                        item["groupId"] = kv.value()["group"].as<String>();
                    }
                }
            }
        }
        http.end();
    }

    String response;
    serializeJson(outDoc, response);
    Serial.printf("🎬 [SCENES] Inviate %d scene a React\n", list.size());
    request->send(200, "application/json", response);
});

    AsyncCallbackJsonWebHandler* saveHueHandler = new AsyncCallbackJsonWebHandler("/api/hue/save", [this](AsyncWebServerRequest *request, JsonVariant &json) {
        JsonObject jsonObj = json.as<JsonObject>();
        
        _hueBridgeIp = jsonObj["bridgeIp"].as<String>();
        _hueToken = jsonObj["hueUsername"].as<String>();
        
        JsonArray lightsArray = jsonObj["selectedLights"].as<JsonArray>();
        _hueSelectedLights = "";
        for(size_t i = 0; i < lightsArray.size(); i++) {
            if(i > 0) _hueSelectedLights += ",";
            _hueSelectedLights += lightsArray[i].as<String>();
        }

        _preferences.begin("hue_cfg", false);
        _preferences.putString("ip", _hueBridgeIp);
        _preferences.putString("token", _hueToken);
        _preferences.putString("lights", _hueSelectedLights);
        _preferences.end();

        _isHueConfigured = true;

        if (_hue) _hue->reloadConfig(); 

        request->send(200, "application/json", "{\"status\":\"saved\"}");
    });
    _server->addHandler(saveHueHandler);

    AsyncCallbackJsonWebHandler* writeCacheHandler = new AsyncCallbackJsonWebHandler("/api/hue/write-cache", [](AsyncWebServerRequest *request, JsonVariant &json) {
        File cacheFile = LittleFS.open("/hue_cache.json", "w");
        if (cacheFile) {
            serializeJson(json, cacheFile);
            cacheFile.close();
            request->send(200, "application/json", "{\"status\":\"ok\"}");
        } else {
            request->send(500, "application/json", "{\"error\":\"fs_error\"}");
        }
    });
    writeCacheHandler->setMaxContentLength(30000); 
    _server->addHandler(writeCacheHandler);

    AsyncCallbackJsonWebHandler* hueProxy = new AsyncCallbackJsonWebHandler("/api/hue/proxy", [](AsyncWebServerRequest *request, JsonVariant &json) {
        JsonObject jsonObj = json.as<JsonObject>();
        String ip = jsonObj["ip"].as<String>();
        String endpoint = jsonObj["endpoint"].as<String>();
        String method = jsonObj["method"].as<String>();
        String payload = jsonObj["payload"].as<String>();

        WiFiClientSecure client; client.setInsecure(); 
        HTTPClient http;
        http.begin(client, "https://" + ip + endpoint);
        http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
        http.addHeader("Content-Type", "application/json");
        http.addHeader("Accept", "application/json");
        if (!jsonObj["hueKey"].isNull()) {
            http.addHeader("hue-application-key", jsonObj["hueKey"].as<String>());
        }

        int httpCode = (method == "POST") ? http.POST(payload) : http.GET();
        if (httpCode > 0) request->send(200, "application/json", http.getString());
        else request->send(500, "application/json", "{\"error\":\"Connessione al Bridge fallita\"}");
        http.end();
    });
    _server->addHandler(hueProxy);
}