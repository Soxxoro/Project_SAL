#include <WiFi.h>
#include <WiFiClient.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <HardwareSerial.h>

// =====================================================
// WIFI CONFIG
// =====================================================
const char* ssid = "Somi";
const char* password = "12345678";

// =====================================================
// BACKEND URL
// CHANGE THIS TO YOUR LAPTOP IPV4
// Example:
// http://192.168.1.5:5000
// =====================================================
const String backendBaseURL = "http://192.168.1.5:5000";

// =====================================================
// RFID UART PINS
// RFID TX -> ESP32 GPIO7
// RFID RX -> ESP32 GPIO6
// =====================================================
#define RX_PIN 7
#define TX_PIN 6

// =====================================================
// BUZZER
// =====================================================
#define BUZZER_PIN 2

// =====================================================
// RFID UART
// =====================================================
HardwareSerial RFIDSerial(1);

// =====================================================
// GLOBAL VARIABLES
// =====================================================
String currentAction = "IDLE";
String lastPrintedState = "";
String targetTagID = "";
String lastSavedTag = "";

bool actionInProgress = false;
unsigned long lastFindScan = 0;

// =====================================================
// UPDATE STATE HELPER
// =====================================================
void updateState(String newState) {
  currentAction = newState;
  if (lastPrintedState != newState) {
    Serial.print("ESP32 STATE: ");
    Serial.println(newState);
    lastPrintedState = newState;
  }
}

unsigned long lastCommandPoll = 0;

// =====================================================
// SETUP
// =====================================================
void setup() {

  Serial.begin(115200);

  // ==========================================
  // BUZZER
  // ==========================================
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  // ==========================================
  // RFID UART
  // ==========================================
  RFIDSerial.begin(115200, SERIAL_8N1, RX_PIN, TX_PIN);

  Serial.println("=================================");
  Serial.println("SMART ASSET LOCATOR STARTED");
  Serial.println("=================================");
  
  updateState("IDLE");

  connectToWiFi();
}

// =====================================================
// MAIN LOOP
// =====================================================
void loop() {

  // ==========================================
  // WIFI CHECK
  // ==========================================
  if (WiFi.status() != WL_CONNECTED) {

    Serial.println("WiFi Lost");

    return;
  }

  // ==========================================
  // FETCH COMMAND EVERY 5 SEC
  // ==========================================
  if (millis() - lastCommandPoll > 5000) {

    fetchCommandFromBackend();

    lastCommandPoll = millis();
  }

  // ==========================================
  // ADD ASSET MODE
  // ==========================================
  if (currentAction == "ADD_ASSET" && !actionInProgress) {
    actionInProgress = true;
    scanAndSendAsset();
    actionInProgress = false;
  }

  // ==========================================
  // FIND ASSET MODE
  // ==========================================
  else if (currentAction == "FIND_ASSET") {
    if (millis() - lastFindScan > 300) {
      findTargetAsset();
      lastFindScan = millis();
    }
  }

  delay(100);
}

// =====================================================
// SIMPLE WIFI CONNECTION
// =====================================================
void connectToWiFi() {

  Serial.println("Connecting to WiFi...");

  WiFi.mode(WIFI_STA);

  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {

    delay(500);

    Serial.print(".");
  }

  Serial.println();
  Serial.println("=================================");
  Serial.println("WiFi Connected!");
  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());
  Serial.println("=================================");
}

// =====================================================
// FETCH COMMAND FROM BACKEND
// =====================================================
void fetchCommandFromBackend() {

  WiFiClient client;

  HTTPClient http;

  String url = backendBaseURL + "/api/device/command";

  http.begin(client, url);

  http.setReuse(false);

  http.setTimeout(5000);

  int httpCode = http.GET();

  if (httpCode > 0) {

    String response = http.getString();

    DynamicJsonDocument doc(512);

    DeserializationError error = deserializeJson(doc, response);

    if (!error) {

      String newAction = doc["action"].as<String>();

      if (doc.containsKey("targetTagId")) {

        targetTagID = doc["targetTagId"].as<String>();
      }

      updateState(newAction);
    }
  }

  http.end();

  client.stop();

  // Small delay to allow TCP stack to cleanup
  delay(100);
}

// =====================================================
// TRIGGER RFID INVENTORY
// =====================================================
void triggerRFIDScan(bool silent = false) {

  // Flush buffer to remove stale data
  while(RFIDSerial.available()) {
      RFIDSerial.read();
  }

  // UHF RFID INVENTORY COMMAND
  byte inventoryCmd[] = {
    0xBB,
    0x00,
    0x22,
    0x00,
    0x00,
    0x22,
    0x7E
  };

  RFIDSerial.write(inventoryCmd, sizeof(inventoryCmd));

  if (!silent) {
    Serial.println("Inventory Command Sent");
  }

  delay(200);
}

// =====================================================
// ADD ASSET FUNCTION
// =====================================================
void scanAndSendAsset() {

  Serial.println("Scanning RFID for ADD_ASSET...");
  Serial.println("RFID Reader Ready");
  Serial.println("Place Tag Near Reader...");

  unsigned long startTime = millis();

  while (millis() - startTime < 5000) {

    triggerRFIDScan(true);

    if (RFIDSerial.available()) {

      delay(100); // Wait for full UART packet

      byte buffer[128];
      int index = 0;
      unsigned long packetStart = millis();

      while (millis() - packetStart < 200) {
        while (RFIDSerial.available()) {
          buffer[index++] = RFIDSerial.read();
          if (index >= 128) break;
        }
        if (index >= 128) break;
      }

      // ==========================================
      // BINARY EPC FRAME PARSING
      // ==========================================
      String epc = "";
      bool validPacket = false;

      for (int i = 0; i < index - 10; i++) {
        // Look for Gen2 Inventory Response Header: BB 01 22 or BB 02 22
        if (buffer[i] == 0xBB && (buffer[i + 1] == 0x01 || buffer[i + 1] == 0x02) && buffer[i + 2] == 0x22) {
          int len = (buffer[i + 3] << 8) | buffer[i + 4]; // Payload length
          
          if (i + len + 6 <= index && buffer[i + len + 6] == 0x7E) {
            // Valid frame length and end byte
            int epcLen = len - 5; // Subtract RSSI(1), PC(2), CRC(2)
            
            if (epcLen > 0 && epcLen <= 32) {
              for (int j = 0; j < epcLen; j++) {
                if (buffer[i + 8 + j] < 0x10) epc += "0";
                epc += String(buffer[i + 8 + j], HEX);
              }
              epc.toUpperCase();
              validPacket = true;
              break;
            }
          }
        }
      }

      if (!validPacket) continue;

      // ==========================================
      // DUPLICATE FILTER
      // ==========================================
      if (epc == lastSavedTag) {
        // Duplicate, remain silent
        continue;
      }

      lastSavedTag = epc;

      // ==========================================
      // FINAL OUTPUT
      // ==========================================
      Serial.println("=================================");
      Serial.println("ASSET TAG DETECTED");
      Serial.println(epc);
      Serial.println("=================================");

      // SEND TO BACKEND
      sendAssetToBackend(epc);

      // SUCCESS BUZZER
      buzzerSuccess();

      // CLEAR RFID BUFFER
      while (RFIDSerial.available()) {
          RFIDSerial.read();
      }

      // RESET TO IDLE IMMEDIATELY
      updateState("IDLE");
      resetBackendToIdle();

      return;
    }
  }

  Serial.println("No RFID Tag Detected. Returning to IDLE.");
  
  // Timeout Beep
  tone(BUZZER_PIN, 500);
  delay(300);
  noTone(BUZZER_PIN);

  updateState("IDLE");
  resetBackendToIdle();
}

// =====================================================
// FIND TARGET ASSET
// =====================================================
void findTargetAsset() {
  triggerRFIDScan(true); // Silent scan

  if (RFIDSerial.available()) {

    delay(100); // Wait for full UART packet

    byte buffer[128];
    int index = 0;
    unsigned long packetStart = millis();

    while (millis() - packetStart < 200) {
      while (RFIDSerial.available()) {
        buffer[index++] = RFIDSerial.read();
        if (index >= 128) break;
      }
      if (index >= 128) break;
    }

    // ==========================================
    // BINARY EPC & RSSI FRAME PARSING
    // ==========================================
    String epc = "";
    int currentRssi = -60; // Default fallback
    bool validPacket = false;

    for (int i = 0; i < index - 10; i++) {
      if (buffer[i] == 0xBB && (buffer[i + 1] == 0x01 || buffer[i + 1] == 0x02) && buffer[i + 2] == 0x22) {
        int len = (buffer[i + 3] << 8) | buffer[i + 4];
        
        if (i + len + 6 <= index && buffer[i + len + 6] == 0x7E) {
          
          currentRssi = buffer[i + 5] - 129;
          if (currentRssi > 0) currentRssi = -50;
          
          int epcLen = len - 5;
          if (epcLen > 0 && epcLen <= 32) {
            for (int j = 0; j < epcLen; j++) {
              if (buffer[i + 8 + j] < 0x10) epc += "0";
              epc += String(buffer[i + 8 + j], HEX);
            }
            epc.toUpperCase();
            validPacket = true;
            break;
          }
        }
      }
    }

    if (!validPacket) return;

    // ==========================================
    // TARGET MATCH
    // ==========================================
    if (epc == targetTagID) {

      Serial.println("TARGET ASSET FOUND!");
      
      sendLocationToBackend(epc, currentRssi);

      smartBuzzer(currentRssi);
    }
    // If not matched, continue scanning silently without buzzing
  }
}

// =====================================================
// SEND ASSET TO BACKEND
// =====================================================
void sendAssetToBackend(String tagID) {

  WiFiClient client;

  HTTPClient http;

  String url = backendBaseURL + "/api/items";

  http.begin(client, url);

  http.setReuse(false);

  http.setTimeout(5000);

  http.addHeader("Content-Type", "application/json");

  DynamicJsonDocument doc(256);

  doc["tagId"] = tagID;
  doc["rssi"] = -45;

  String jsonData;

  serializeJson(doc, jsonData);

  int httpCode = http.POST(jsonData);

  Serial.print("POST Response Code: ");
  Serial.println(httpCode);

  if (httpCode > 0) {
    // Only print if there's an actual problem or if we need to parse it.
    // Silent success.
  }
  else {
    Serial.println("POST Failed");
  }

  http.end();

  client.stop();

  delay(500);
}

// =====================================================
// RESET BACKEND STATE TO IDLE
// =====================================================
void resetBackendToIdle() {
  WiFiClient client;
  HTTPClient http;

  String url = backendBaseURL + "/api/device/action";
  http.begin(client, url);
  http.setReuse(false);
  http.setTimeout(2000);
  http.addHeader("Content-Type", "application/json");

  int httpCode = http.POST("{\"action\":\"IDLE\",\"targetTagId\":\"\"}");
  
  if (httpCode == 200) {
    String response = http.getString();
    DynamicJsonDocument doc(256);
    DeserializationError error = deserializeJson(doc, response);
    if (!error && doc["success"] == true) {
      Serial.println("Backend reset successful");
    } else {
      Serial.println("Backend reset failed internally");
    }
  } else {
    Serial.println("Failed to reset backend action to IDLE");
  }

  http.end();
  client.stop();
}

// =====================================================
// SEND LIVE LOCATION TO BACKEND (FIND ASSET)
// =====================================================
void sendLocationToBackend(String tagID, int rssi) {

  WiFiClient client;
  HTTPClient http;

  String url = backendBaseURL + "/api/items/location";
  http.begin(client, url);
  http.setReuse(false);
  http.setTimeout(2000); // Shorter timeout for live tracking
  http.addHeader("Content-Type", "application/json");

  DynamicJsonDocument doc(256);
  doc["tagId"] = tagID;
  doc["rssi"] = rssi;

  String jsonData;
  serializeJson(doc, jsonData);

  int httpCode = http.POST(jsonData);

  if (httpCode <= 0) {
    Serial.println("Location POST Failed");
  }

  http.end();
  client.stop();
}

// =====================================================
// SUCCESS BUZZER
// =====================================================
void buzzerSuccess() {

  tone(BUZZER_PIN, 1000);
  delay(150);

  tone(BUZZER_PIN, 1500);
  delay(150);

  tone(BUZZER_PIN, 2000);
  delay(150);

  noTone(BUZZER_PIN);
}

// =====================================================
// FIND ASSET BUZZER
// =====================================================
void smartBuzzer(int currentRssi) {

  int delayTime = 1000;
  if (currentRssi >= -40) delayTime = 50;
  else if (currentRssi >= -50) delayTime = 200;
  else if (currentRssi >= -60) delayTime = 400;
  else if (currentRssi >= -70) delayTime = 700;
  else delayTime = 1000;

  tone(BUZZER_PIN, 2000);

  delay(100);

  noTone(BUZZER_PIN);

  delay(delayTime);
}