#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <LittleFS.h>
#include <EEPROM.h>
#include <Wire.h>
#include <time.h>
#include <U8g2lib.h>

#if __has_include("secrets.h")
  #include "secrets.h"
#endif
#if defined(OTA_PASSWORD)
  #include <ArduinoOTA.h>
  #define ENABLE_OTA 1
#else
  #define ENABLE_OTA 0
#endif

// ============================================================================
// MEDIDOR DE CORRENTE - NodeMCU ESP8266 + OLED I2C 128x64 (SSD1306)
// Arduino -> UART 115200 -> NodeMCU -> display
// Envia telemetria JSON por HTTP ao servidor local; display e OTA continuam ativos.
// ============================================================================

// I2C padrao do ESP8266: SDA=D2 (GPIO4), SCL=D1 (GPIO5).
// UART RX (GPIO3) permanece reservado para o Arduino.
constexpr uint8_t TOUCH_DOWN = D5;
constexpr uint8_t TOUCH_CONFIRM = D6;
#ifndef STOP_OUTPUT_PIN
  #define STOP_OUTPUT_PIN D0 // GPIO16, livre no hardware atual
#endif
#ifndef STOP_OUTPUT_ACTIVE_LEVEL
  #define STOP_OUTPUT_ACTIVE_LEVEL HIGH
#endif
constexpr uint32_t STOP_PULSE_MS = 1000UL;
constexpr uint8_t TOUCH_ACTIVE_LEVEL = HIGH;
constexpr uint16_t TOUCH_DEBOUNCE_MS = 35;

// O modulo fotografado nao identifica o controlador. Comecamos com SSD1306,
 // endereco I2C 0x3C. Se a tela ficar em branco, testar SH1106 via macro abaixo.
#ifdef OLED_DRIVER_SH1106
U8G2_SH1106_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
#else
U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
#endif

// Identificadores de cor logica: OLED monocromatico (1=aceso, 0=apagado).
constexpr uint16_t COLOR_BG = 0;
constexpr uint16_t COLOR_WHITE = 1;
constexpr uint16_t COLOR_CYAN = 1;
constexpr uint16_t COLOR_GREEN = 1;
constexpr uint16_t COLOR_YELLOW = 1;
constexpr uint16_t COLOR_RED = 1;
constexpr uint16_t COLOR_GREY = 1;
constexpr uint16_t COLOR_DARK = 1;

// Adaptador pequeno para preservar a API grafica usada pelo firmware anterior.
class OledDisplay : public Print {
public:
  void begin() {
    oled.setI2CAddress(0x3C * 2);
    oled.begin();
    oled.setFontMode(1);
    oled.setDrawColor(1);
    oled.clearBuffer();
  }
  void setRotation(uint8_t) {}
  void fillScreen(uint16_t color) {
    if (color == COLOR_BG) { oled.setDrawColor(0); oled.clearBuffer(); }
    else { oled.setDrawColor(1); oled.drawBox(0, 0, 128, 64); }
    oled.setDrawColor(1);
  }
  void setTextSize(uint8_t size) {
    textSize = size;
    if (size >= 3) oled.setFont(u8g2_font_logisoso18_tn);
    else oled.setFont(size > 1 ? u8g2_font_6x12_tf : u8g2_font_5x8_tf);
  }
  void setTextColor(uint16_t color, uint16_t = 0) { oled.setDrawColor(color == COLOR_BG ? 0 : 1); }
  void setCursor(int16_t x, int16_t y) { cursorX = x; cursorY = y; }
  size_t write(uint8_t ch) override {
    if (ch == '\n') { cursorX = 0; cursorY += textSize > 1 ? 12 : 8; return 1; }
    if (ch == '\r') return 1;
    char glyph[2] = {(char)ch, '\0'};
    uint16_t glyphWidth = oled.getStrWidth(glyph);
    oled.drawStr(cursorX, cursorY, glyph);
    cursorX += glyphWidth;
    return 1;
  }
  void getTextBounds(const char* s, int16_t, int16_t, int16_t* x, int16_t* y, uint16_t* w, uint16_t* h) {
    *x = 0; *y = 0; *w = oled.getStrWidth(s); *h = textSize > 1 ? 12 : 8;
  }
  void drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
    oled.setDrawColor(color == COLOR_BG ? 0 : 1); oled.drawHLine(x, y, w); oled.setDrawColor(1);
  }
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    oled.setDrawColor(color == COLOR_BG ? 0 : 1); oled.drawBox(x, y, w, h); oled.setDrawColor(1);
  }
  void fillCircle(int16_t x, int16_t y, int16_t r, uint16_t color) {
    oled.setDrawColor(color == COLOR_BG ? 0 : 1); oled.drawDisc(x, y, r); oled.setDrawColor(1);
  }
  void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) {
    oled.setDrawColor(color == COLOR_BG ? 0 : 1); oled.drawRBox(x, y, w, h, r); oled.setDrawColor(1);
  }
  void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) {
    oled.setDrawColor(color == COLOR_BG ? 0 : 1); oled.drawRFrame(x, y, w, h, r); oled.setDrawColor(1);
  }
  void sendBuffer() { oled.sendBuffer(); }
private:
  int16_t cursorX = 0, cursorY = 0;
  uint8_t textSize = 1;
};
OledDisplay tft;

#ifndef DASHBOARD_SERVER_URL
  #define DASHBOARD_SERVER_URL "http://192.168.100.170:5000/api/telemetry"
#endif
#ifndef DASHBOARD_STOP_URL
  #define DASHBOARD_STOP_URL "http://192.168.100.170:5000/api/test/pause"
#endif

// Dados recebidos do Arduino: deltas 1A,2A,1B,2B,3B e correntes 1A,2A,1B,2B,3B.
const char* const CHANNEL_NAMES[5] = {"1A", "2A", "1B", "2B", "3B"};
// Ordem de navegacao solicitada na tela: 1B, 2B, 3B, 1A, 2A.
const uint8_t HOME_CHANNEL_ORDER[5] = {2, 3, 4, 0, 1};
uint8_t homeChannelSelection = 0;
uint32_t cycleCount[5] = {0, 0, 0, 0, 0};
float currentA[5] = {0, 0, 0, 0, 0};

char serialLine[112];
uint8_t serialLength = 0;
bool serialOverflow = false;

unsigned long lastDataMs = 0;
unsigned long lastPersistMs = 0;
unsigned long lastDisplayMs = 0;
unsigned long stopOutputOffAt = 0;
bool stopOutputActive = false;
bool testActive = false;
const unsigned long TEST_TIMEOUT_MS = 20UL * 60UL * 1000UL;
const unsigned long PERSIST_INTERVAL_MS = 30000UL;

// Wi-Fi persistido em EEPROM
constexpr size_t EEPROM_SIZE = 128;
constexpr uint32_t CREDENTIAL_MAGIC = 0x4D5A5731; // MZW1
struct WifiCredentials {
  uint32_t magic;
  char ssid[33];
  char password[65];
};
WifiCredentials credentials = {};
String selectedSsid;
String enteredPassword;
String lastWifiMessage = "NAO CONFIGURADO";

constexpr uint8_t MAX_NETWORKS = 15;
char networkNames[MAX_NETWORKS][33];
int16_t networkRssi[MAX_NETWORKS];
uint8_t networkCount = 0;
int16_t networkSelection = 0;
bool scanRunning = false;
bool wifiConnectPending = false;
unsigned long wifiConnectStarted = 0;

const char* const KEYBOARD_ITEMS =
  "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"
  " !@#$%&*()-_=+.,:;?";
constexpr uint8_t KEYBOARD_CHAR_COUNT = sizeof("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 !@#$%&*()-_=+.,:;?") - 1;
constexpr uint8_t KEY_ACTION_DELETE = KEYBOARD_CHAR_COUNT;
constexpr uint8_t KEY_ACTION_CONNECT = KEYBOARD_CHAR_COUNT + 1;
constexpr uint8_t KEY_ACTION_BACK = KEYBOARD_CHAR_COUNT + 2;
constexpr uint8_t KEY_ITEM_COUNT = KEYBOARD_CHAR_COUNT + 3;
uint8_t keyboardSelection = 0;

enum class Screen : uint8_t {
  HOME, MENU, STOP_CONFIRM, STOP_PULSE, WIFI_SCANNING, WIFI_LIST, WIFI_PASSWORD, WIFI_CONNECTING, WIFI_STATUS
};
Screen currentScreen = Screen::HOME;
uint8_t menuSelection = 0;
bool screenNeedsDraw = true;

struct TouchState {
  uint8_t pin;
  bool raw;
  bool stable;
  unsigned long rawChangedAt;
  unsigned long pressedAt;
  bool longHandled;
};
TouchState touchButtons[2] = {
  {TOUCH_DOWN, false, false, 0, 0, false},
  {TOUCH_CONFIRM, false, false, 0, 0, false}
};

bool otaStarted = false;
bool timeConfigured = false;

void centeredText(const String& text, int16_t y, uint8_t size, uint16_t color);

void notifyServerStop() {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(500);
  if (!http.begin(client, DASHBOARD_STOP_URL)) return;
  http.addHeader("Content-Type", "application/json");
  const char payload[] = R"({"source":"oled"})";
  http.POST((uint8_t*)payload, sizeof(payload)-1);
  http.end();
}

void triggerStopOutput() {
  digitalWrite(STOP_OUTPUT_PIN, STOP_OUTPUT_ACTIVE_LEVEL);
  stopOutputActive = true;
  stopOutputOffAt = millis() + STOP_PULSE_MS;
  notifyServerStop();
  currentScreen = Screen::STOP_PULSE;
  screenNeedsDraw = true;
}

void serviceStopOutput() {
  if (stopOutputActive && (int32_t)(millis() - stopOutputOffAt) >= 0) {
    digitalWrite(STOP_OUTPUT_PIN, STOP_OUTPUT_ACTIVE_LEVEL == HIGH ? LOW : HIGH);
    stopOutputActive = false;
  }
}

void sendTelemetryToServer(bool resetEvent = false) {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(350);
  if (!http.begin(client, DASHBOARD_SERVER_URL)) return;
  http.addHeader("Content-Type", "application/json");

  char payload[420];
  if (resetEvent) {
    snprintf(payload, sizeof(payload), R"({"device":"medidor-corrente","event":"reset"})");
  } else {
    snprintf(payload, sizeof(payload),
      R"({"device":"medidor-corrente","uptime_ms":%lu,"cycles":{"1A":%lu,"2A":%lu,"1B":%lu,"2B":%lu,"3B":%lu},"currents_a":{"1A":%.3f,"2A":%.3f,"1B":%.3f,"2B":%.3f,"3B":%.3f}})",
      millis(),
      (unsigned long)cycleCount[0], (unsigned long)cycleCount[1],
      (unsigned long)cycleCount[2], (unsigned long)cycleCount[3],
      (unsigned long)cycleCount[4],
      currentA[0], currentA[1], currentA[2], currentA[3], currentA[4]);
  }
  http.POST((uint8_t*)payload, strlen(payload));
  http.end();
}

// ---------------------------------------------------------------------------
// Persistencia dos dados de medicao
// ---------------------------------------------------------------------------
void saveLiveData() {
  File file = LittleFS.open("/live.dat", "w");
  if (!file) return;
  file.printf("%lu,%lu,%lu,%lu,%lu,%.3f,%.3f,%.3f,%.3f,%.3f",
    (unsigned long)cycleCount[0], (unsigned long)cycleCount[1],
    (unsigned long)cycleCount[2], (unsigned long)cycleCount[3],
    (unsigned long)cycleCount[4], currentA[0], currentA[1],
    currentA[2], currentA[3], currentA[4]);
  file.close();
}

void loadLiveData() {
  File file = LittleFS.open("/live.dat", "r");
  if (!file) return;
  char buffer[112] = {};
  size_t n = file.readBytesUntil('\n', buffer, sizeof(buffer) - 1);
  buffer[n] = '\0';
  file.close();

  unsigned long c[5] = {};
  float a[5] = {};
  if (sscanf(buffer, "%lu,%lu,%lu,%lu,%lu,%f,%f,%f,%f,%f",
      &c[0], &c[1], &c[2], &c[3], &c[4],
      &a[0], &a[1], &a[2], &a[3], &a[4]) == 10) {
    for (uint8_t i = 0; i < 5; i++) {
      cycleCount[i] = c[i];
      currentA[i] = a[i];
    }
    for (uint8_t i = 0; i < 5; i++) {
      if (cycleCount[i] > 0) testActive = true;
    }
  }
}

void archiveTest() {
  File file = LittleFS.open("/dados.csv", "a");
  if (file) {
    time_t now = time(nullptr);
    if (now > 100000) {
      struct tm* tmInfo = localtime(&now);
      char stamp[24];
      strftime(stamp, sizeof(stamp), "%d/%m/%Y %H:%M:%S", tmInfo);
      file.printf("%lu,%lu,%lu,%lu,%lu,%.2f,%.2f,%.2f,%.2f,%.2f,%s\n",
        (unsigned long)cycleCount[0], (unsigned long)cycleCount[1],
        (unsigned long)cycleCount[2], (unsigned long)cycleCount[3],
        (unsigned long)cycleCount[4], currentA[0], currentA[1],
        currentA[2], currentA[3], currentA[4], stamp);
    } else {
      file.printf("%lu,%lu,%lu,%lu,%lu,%.2f,%.2f,%.2f,%.2f,%.2f,SEM_HORA\n",
        (unsigned long)cycleCount[0], (unsigned long)cycleCount[1],
        (unsigned long)cycleCount[2], (unsigned long)cycleCount[3],
        (unsigned long)cycleCount[4], currentA[0], currentA[1],
        currentA[2], currentA[3], currentA[4]);
    }
    file.close();
  }

  for (uint8_t i = 0; i < 5; i++) {
    cycleCount[i] = 0;
    currentA[i] = 0.0f;
  }
  testActive = false;
  saveLiveData();
  screenNeedsDraw = true;
}

// ---------------------------------------------------------------------------
// Recepcao serial nao bloqueante
// ---------------------------------------------------------------------------
void processSerialLine(char* line) {
  while (*line == ' ' || *line == '\r' || *line == '\t') line++;
  size_t len = strlen(line);
  while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\r' || line[len - 1] == '\t')) {
    line[--len] = '\0';
  }
  if (len == 0) return;

  if (strcmp(line, "RESET") == 0) {
    sendTelemetryToServer(true);
    archiveTest();
    lastDataMs = millis();
    return;
  }

  char* token = strtok(line, ",");
  long deltas[5] = {};
  float currents[5] = {};
  uint8_t field = 0;

  while (token != nullptr && field < 10) {
    if (field < 5) deltas[field] = atol(token);
    else currents[field - 5] = atof(token);
    field++;
    token = strtok(nullptr, ",");
  }

  if (field != 10 || token != nullptr) return;

  for (uint8_t i = 0; i < 5; i++) {
    if (deltas[i] > 0) cycleCount[i] += (uint32_t)deltas[i];
    currentA[i] = currents[i];
  }

  lastDataMs = millis();
  testActive = true;
  sendTelemetryToServer(false);
  screenNeedsDraw = true;
}

void serviceSerial() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n') {
      if (!serialOverflow) {
        serialLine[serialLength] = '\0';
        processSerialLine(serialLine);
      }
      serialLength = 0;
      serialOverflow = false;
    } else if (c != '\r') {
      if (serialLength < sizeof(serialLine) - 1) serialLine[serialLength++] = c;
      else serialOverflow = true;
    }
  }
}

// ---------------------------------------------------------------------------
// Credenciais Wi-Fi e conexao sem bloquear o loop
// ---------------------------------------------------------------------------
void loadWifiCredentials() {
  EEPROM.begin(EEPROM_SIZE);
  EEPROM.get(0, credentials);
  if (credentials.magic != CREDENTIAL_MAGIC || credentials.ssid[0] == '\0') {
    memset(&credentials, 0, sizeof(credentials));
  }
}

void saveWifiCredentials() {
  WifiCredentials data = {};
  data.magic = CREDENTIAL_MAGIC;
  selectedSsid.toCharArray(data.ssid, sizeof(data.ssid));
  enteredPassword.toCharArray(data.password, sizeof(data.password));
  EEPROM.put(0, data);
  EEPROM.commit();
  credentials = data;
}

void beginWifiConnection(const char* ssid, const char* password) {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(1);
  WiFi.begin(ssid, password);
  wifiConnectStarted = millis();
  wifiConnectPending = true;
  lastWifiMessage = "CONECTANDO";
  currentScreen = Screen::WIFI_CONNECTING;
  screenNeedsDraw = true;
}

void beginWifiScan() {
  WiFi.mode(WIFI_STA);
  networkCount = 0;
  scanRunning = true;
  currentScreen = Screen::WIFI_SCANNING;
  screenNeedsDraw = true;
  int result = WiFi.scanNetworks(true, true);
  if (result == WIFI_SCAN_FAILED) {
    scanRunning = false;
    currentScreen = Screen::WIFI_LIST;
    screenNeedsDraw = true;
  }
}

void serviceWifi() {
  if (WiFi.status() == WL_CONNECTED && !timeConfigured) {
    configTime(-3 * 3600, 0, "pool.ntp.org");
    timeConfigured = true;
  }

  if (scanRunning) {
    int result = WiFi.scanComplete();
    if (result >= 0) {
      for (int i = 0; i < result && networkCount < MAX_NETWORKS; i++) {
        String ssid = WiFi.SSID(i);
        if (ssid.length() == 0) continue;
        bool duplicate = false;
        for (uint8_t j = 0; j < networkCount; j++) {
          if (ssid.equals(networkNames[j])) {
            duplicate = true;
            if (WiFi.RSSI(i) > networkRssi[j]) networkRssi[j] = WiFi.RSSI(i);
            break;
          }
        }
        if (!duplicate) {
          ssid.toCharArray(networkNames[networkCount], sizeof(networkNames[networkCount]));
          networkRssi[networkCount] = WiFi.RSSI(i);
          networkCount++;
        }
      }
      WiFi.scanDelete();
      scanRunning = false;
      networkSelection = 0;
      currentScreen = Screen::WIFI_LIST;
      screenNeedsDraw = true;
    } else if (result == WIFI_SCAN_FAILED) {
      scanRunning = false;
      currentScreen = Screen::WIFI_LIST;
      screenNeedsDraw = true;
    }
  }

  if (wifiConnectPending) {
    if (WiFi.status() == WL_CONNECTED) {
      wifiConnectPending = false;
      lastWifiMessage = "CONECTADO";
      saveWifiCredentials();
      currentScreen = Screen::WIFI_STATUS;
      screenNeedsDraw = true;
    } else if (millis() - wifiConnectStarted > 18000UL) {
      wifiConnectPending = false;
      lastWifiMessage = "FALHA NA CONEXAO";
      currentScreen = Screen::WIFI_PASSWORD;
      screenNeedsDraw = true;
    }
  }

#if ENABLE_OTA
  if (WiFi.status() == WL_CONNECTED) {
    if (!otaStarted) {
      ArduinoOTA.setHostname("medidor-corrente");
      ArduinoOTA.setPassword(OTA_PASSWORD);
      ArduinoOTA.onStart([]() {
        tft.fillScreen(COLOR_BG);
        centeredText("ATUALIZANDO", 25, 1, COLOR_YELLOW);
        centeredText("NAO DESLIGUE", 38, 1, COLOR_WHITE);
        tft.sendBuffer();
      });
      ArduinoOTA.onEnd([]() {
        tft.fillScreen(COLOR_BG);
        centeredText("ATUALIZACAO", 25, 1, COLOR_GREEN);
        centeredText("CONCLUIDA", 38, 1, COLOR_GREEN);
        tft.sendBuffer();
      });
      ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
        uint8_t percent = total ? (progress * 100U) / total : 0;
        tft.fillRect(4, 48, 120, 8, COLOR_DARK);
        tft.fillRect(4, 48, (uint16_t)(120U * percent / 100U), 8, COLOR_CYAN);
        tft.sendBuffer();
      });
      ArduinoOTA.onError([](ota_error_t error) {
        (void)error;
        tft.fillScreen(COLOR_BG);
        centeredText("FALHA NA OTA", 30, 1, COLOR_RED);
        tft.sendBuffer();
      });
      ArduinoOTA.begin();
      otaStarted = true;
    }
    ArduinoOTA.handle();
  }
#endif
}

// ---------------------------------------------------------------------------
// Interface grafica
// ---------------------------------------------------------------------------
void centeredText(const String& text, int16_t y, uint8_t size, uint16_t color) {
  int16_t x1, y1;
  uint16_t w, h;
  tft.setTextSize(size);
  tft.setTextColor(color, COLOR_BG);
  tft.getTextBounds(text.c_str(), 0, 0, &x1, &y1, &w, &h);
  tft.setCursor((128 - (int16_t)w) / 2, y);
  tft.print(text);
}

void drawHeader(const char* title) {
  centeredText(title, 10, 1, COLOR_CYAN);
  tft.drawFastHLine(2, 15, 124, COLOR_DARK);
}

void drawFooter(const char* text) {
  tft.drawFastHLine(2, 55, 124, COLOR_DARK);
  centeredText(text, 63, 1, COLOR_GREY);
}

void drawHomeStatic() {
  tft.fillScreen(COLOR_BG);
  drawHeader("MEDICAO");
  screenNeedsDraw = false;
  lastDisplayMs = 0;
}

void drawHome() {
  if (screenNeedsDraw) drawHomeStatic();

  const uint8_t channel = HOME_CHANNEL_ORDER[homeChannelSelection];
  char countText[14];
  char currentText[16];
  snprintf(countText, sizeof(countText), "%lu", (unsigned long)cycleCount[channel]);
  snprintf(currentText, sizeof(currentText), "%.2f A", currentA[channel]);

  // Identificacao do canal em destaque.
  tft.setTextSize(2);
  tft.setTextColor(COLOR_CYAN, COLOR_BG);
  tft.setCursor(4, 30);
  tft.print(CHANNEL_NAMES[channel]);

  // Contagem em fonte grande, sem comprimir os cinco canais na mesma tela.
  tft.setTextSize(1);
  tft.setTextColor(COLOR_GREY, COLOR_BG);
  tft.setCursor(4, 39);
  tft.print("CICLOS");

  tft.setTextSize(3);
  tft.setTextColor(COLOR_YELLOW, COLOR_BG);
  int16_t countWidth = 0;
  int16_t y1 = 0;
  uint16_t textWidth = 0, textHeight = 0;
  tft.getTextBounds(countText, 0, 0, &countWidth, &y1, &textWidth, &textHeight);
  uint8_t countFontSize = strlen(countText) > 8 ? 2 : 3;
  tft.setTextSize(countFontSize);
  tft.setCursor(4, 55);
  tft.print(countText);

  // Corrente com leitura destacada na parte inferior direita.
  tft.setTextSize(2);
  tft.setTextColor(COLOR_GREEN, COLOR_BG);
  tft.setCursor(76, 61);
  tft.print(currentText);

  // Indicador de rede e posicao no conjunto de canais.
  tft.fillCircle(122, 7, 3, WiFi.status() == WL_CONNECTED ? COLOR_GREEN : COLOR_GREY);
  tft.setTextSize(1);
  tft.setTextColor(COLOR_GREY, COLOR_BG);
  char position[8];
  snprintf(position, sizeof(position), "%u/5", homeChannelSelection + 1);
  tft.setCursor(104, 14);
  tft.print(position);
}

void drawListItem(uint8_t index, uint8_t selected, int16_t y, const String& label) {
  bool active = index == selected;
  if (active) {
    tft.fillRoundRect(2, y - 8, 124, 11, 2, COLOR_DARK);
    tft.drawRoundRect(2, y - 8, 124, 11, 2, COLOR_CYAN);
  }
  tft.setTextSize(1);
  tft.setTextColor(active ? COLOR_YELLOW : COLOR_WHITE, COLOR_BG);
  tft.setCursor(5, y);
  tft.print(active ? "> " : "  ");
  String shown = label;
  if (shown.length() > 19) shown = shown.substring(0, 19);
  tft.print(shown);
}

void drawMenu() {
  tft.fillScreen(COLOR_BG);
  drawHeader("MENU");
  const char* items[] = {"PARAR ENSAIO", "CONFIGURAR WI-FI", "STATUS DA REDE", "VOLTAR"};
  for (uint8_t i = 0; i < 4; i++) drawListItem(i, menuSelection, 23 + i * 10, items[i]);
  drawFooter("BAIXO: AVANCAR  OK: ENTRAR");
}

void drawStopConfirm() {
  tft.fillScreen(COLOR_BG);
  drawHeader("CONFIRMAR PARADA");
  centeredText("ACIONAR PARADA", 30, 1, COLOR_YELLOW);
  centeredText("DO EQUIPAMENTO?", 42, 1, COLOR_WHITE);
  drawFooter("OK: CONFIRMAR  BAIXO: CANCELAR");
}

void drawStopPulse() {
  tft.fillScreen(COLOR_BG);
  drawHeader("PARADA");
  centeredText("COMANDO ENVIADO", 29, 1, COLOR_GREEN);
  centeredText("AO EQUIPAMENTO", 41, 1, COLOR_WHITE);
  drawFooter("OK: VOLTAR AO MENU");
}

void drawWifiScanning() {
  tft.fillScreen(COLOR_BG);
  drawHeader("WI-FI");
  centeredText("PROCURANDO REDES", 29, 1, COLOR_WHITE);
  centeredText("AGUARDE...", 43, 1, COLOR_YELLOW);
  drawFooter("BUSCANDO SINAIS");
}

void drawWifiList() {
  tft.fillScreen(COLOR_BG);
  drawHeader("REDES WI-FI");
  uint8_t total = networkCount + 1; // ultimo item: VOLTAR
  if (networkCount == 0) centeredText("NENHUMA REDE", 83, 1, COLOR_YELLOW);

  uint8_t first = networkSelection > 2 ? networkSelection - 2 : 0;
  for (uint8_t row = 0; row < 3 && first + row < total; row++) {
    uint8_t index = first + row;
    String label = index == networkCount ? "VOLTAR" : String(networkNames[index]);
    if (index < networkCount) label += "  " + String(networkRssi[index]) + "dBm";
    drawListItem(index, networkSelection, 25 + row * 12, label);
  }
  drawFooter("BAIXO: AVANCAR  OK: SELECIONAR");
}

void drawPassword() {
  tft.fillScreen(COLOR_BG);
  drawHeader("SENHA WI-FI");
  String shownSsid = selectedSsid;
  if (shownSsid.length() > 23) shownSsid = shownSsid.substring(0, 23);
  centeredText(shownSsid, 22, 1, COLOR_WHITE);

  String masked;
  uint8_t start = enteredPassword.length() > 18 ? enteredPassword.length() - 18 : 0;
  for (uint8_t i = start; i < enteredPassword.length(); i++) masked += '*';
  centeredText(masked.length() ? masked : "(VAZIA)", 32, 1, COLOR_GREEN);

  String selected;
  if (keyboardSelection < KEYBOARD_CHAR_COUNT) selected = String(KEYBOARD_ITEMS[keyboardSelection]);
  else if (keyboardSelection == KEY_ACTION_DELETE) selected = "APAGAR";
  else if (keyboardSelection == KEY_ACTION_CONNECT) selected = "CONECTAR";
  else selected = "VOLTAR";

  tft.drawRoundRect(18, 36, 92, 12, 2, COLOR_CYAN);
  centeredText(selected, 45, 1, COLOR_YELLOW);
  drawFooter("OK: LETRA  SEGURE OK: CONECTAR");
}

void drawConnecting() {
  tft.fillScreen(COLOR_BG);
  drawHeader("WI-FI");
  centeredText("CONECTANDO...", 30, 1, COLOR_YELLOW);
  centeredText(selectedSsid, 42, 1, COLOR_WHITE);
  drawFooter("AGUARDE");
}

void drawWifiStatus() {
  tft.fillScreen(COLOR_BG);
  drawHeader("STATUS WI-FI");
  if (WiFi.status() == WL_CONNECTED) {
    centeredText("CONECTADO", 27, 1, COLOR_GREEN);
    centeredText(WiFi.SSID(), 37, 1, COLOR_WHITE);
    centeredText(WiFi.localIP().toString(), 47, 1, COLOR_CYAN);
  } else {
    centeredText("DESCONECTADO", 30, 1, COLOR_RED);
    centeredText(lastWifiMessage, 42, 1, COLOR_GREY);
  }
  drawFooter("OK: VOLTAR");
}

void drawCurrentScreen() {
  switch (currentScreen) {
    case Screen::HOME: drawHome(); break;
    case Screen::MENU: drawMenu(); break;
    case Screen::STOP_CONFIRM: drawStopConfirm(); break;
    case Screen::STOP_PULSE: drawStopPulse(); break;
    case Screen::WIFI_SCANNING: drawWifiScanning(); break;
    case Screen::WIFI_LIST: drawWifiList(); break;
    case Screen::WIFI_PASSWORD: drawPassword(); break;
    case Screen::WIFI_CONNECTING: drawConnecting(); break;
    case Screen::WIFI_STATUS: drawWifiStatus(); break;
  }
  tft.sendBuffer();
  screenNeedsDraw = false;
}

// ---------------------------------------------------------------------------
// Navegacao com dois sensores: BAIXO e CONFIRMAR
// ---------------------------------------------------------------------------
void goBack() {
  if (currentScreen == Screen::MENU) {
    currentScreen = Screen::HOME;
  } else if (currentScreen == Screen::STOP_CONFIRM || currentScreen == Screen::STOP_PULSE) {
    currentScreen = Screen::MENU;
  } else if (currentScreen == Screen::WIFI_LIST) {
    currentScreen = Screen::MENU;
    menuSelection = 0;
  } else if (currentScreen == Screen::WIFI_PASSWORD) {
    currentScreen = Screen::WIFI_LIST;
  } else if (currentScreen == Screen::WIFI_STATUS) {
    currentScreen = Screen::MENU;
    menuSelection = 1;
  } else if (currentScreen == Screen::WIFI_CONNECTING) {
    return;
  }
  screenNeedsDraw = true;
}

void handleShortPress(uint8_t button) {
  if (button == 0) { // BAIXO
    switch (currentScreen) {
      case Screen::HOME:
        homeChannelSelection = (homeChannelSelection + 1) % 5;
        screenNeedsDraw = true;
        break;
      case Screen::MENU:
        menuSelection = (menuSelection + 1) % 4;
        screenNeedsDraw = true;
        break;
      case Screen::STOP_CONFIRM:
        goBack();
        break;
      case Screen::WIFI_LIST:
        networkSelection = (networkSelection + 1) % (networkCount + 1);
        screenNeedsDraw = true;
        break;
      case Screen::WIFI_PASSWORD:
        keyboardSelection = (keyboardSelection + 1) % KEY_ITEM_COUNT;
        screenNeedsDraw = true;
        break;
      default:
        break;
    }
    return;
  }

  // CONFIRMAR
  switch (currentScreen) {
    case Screen::HOME:
      currentScreen = Screen::MENU;
      menuSelection = 0;
      screenNeedsDraw = true;
      break;

    case Screen::MENU:
      if (menuSelection == 0) {
        currentScreen = Screen::STOP_CONFIRM;
        screenNeedsDraw = true;
      } else if (menuSelection == 1) {
        beginWifiScan();
      } else if (menuSelection == 2) {
        currentScreen = Screen::WIFI_STATUS;
        screenNeedsDraw = true;
      } else {
        goBack();
      }
      break;

    case Screen::STOP_CONFIRM:
      triggerStopOutput();
      break;

    case Screen::STOP_PULSE:
      goBack();
      break;

    case Screen::WIFI_LIST:
      if (networkSelection == networkCount) {
        goBack();
      } else if (networkCount > 0) {
        selectedSsid = networkNames[networkSelection];
        enteredPassword = "";
        keyboardSelection = 0;
        currentScreen = Screen::WIFI_PASSWORD;
        screenNeedsDraw = true;
      }
      break;

    case Screen::WIFI_PASSWORD:
      if (keyboardSelection < KEYBOARD_CHAR_COUNT) {
        if (enteredPassword.length() < 63) enteredPassword += KEYBOARD_ITEMS[keyboardSelection];
        screenNeedsDraw = true;
      } else if (keyboardSelection == KEY_ACTION_DELETE) {
        if (enteredPassword.length() > 0) enteredPassword.remove(enteredPassword.length() - 1);
        screenNeedsDraw = true;
      } else if (keyboardSelection == KEY_ACTION_CONNECT) {
        beginWifiConnection(selectedSsid.c_str(), enteredPassword.c_str());
      } else {
        goBack();
      }
      break;

    case Screen::WIFI_STATUS:
      goBack();
      break;

    case Screen::WIFI_CONNECTING:
      break;
  }
}

void handleLongPress(uint8_t button) {
  // Segurar CONFIRMAR na tela de senha conclui a digitacao e inicia a conexao.
  if (button == 1 && currentScreen == Screen::WIFI_PASSWORD) {
    beginWifiConnection(selectedSsid.c_str(), enteredPassword.c_str());
    return;
  }

  // Pressionar BAIXO por mais tempo na tela inicial abre o menu rapidamente.
  if (button == 0 && currentScreen == Screen::HOME) {
    currentScreen = Screen::MENU;
    menuSelection = 0;
    screenNeedsDraw = true;
  }
}

void serviceButtons() {
  unsigned long now = millis();
  for (uint8_t i = 0; i < 2; i++) {
    TouchState& b = touchButtons[i];
    bool reading = digitalRead(b.pin) == TOUCH_ACTIVE_LEVEL;

    if (reading != b.raw) {
      b.raw = reading;
      b.rawChangedAt = now;
    }

    if ((now - b.rawChangedAt) >= TOUCH_DEBOUNCE_MS && b.stable != b.raw) {
      b.stable = b.raw;
      if (b.stable) {
        b.pressedAt = now;
        b.longHandled = false;
      } else if (!b.longHandled) {
        handleShortPress(i);
      }
    }

    if (b.stable && !b.longHandled && (now - b.pressedAt) >= 1200UL) {
      b.longHandled = true;
      handleLongPress(i);
    }
  }
}

// ---------------------------------------------------------------------------
// Inicializacao e loop
// ---------------------------------------------------------------------------
void setup() {
  digitalWrite(STOP_OUTPUT_PIN, STOP_OUTPUT_ACTIVE_LEVEL == HIGH ? LOW : HIGH);
  pinMode(STOP_OUTPUT_PIN, OUTPUT);
  pinMode(TOUCH_DOWN, INPUT);
  pinMode(TOUCH_CONFIRM, INPUT);

  Serial.begin(115200); // RX recebe o Arduino; nao imprimir diagnosticos nesta UART.
  Wire.begin(D2, D1); // SDA, SCL
  tft.begin();
  tft.setRotation(0);
  tft.fillScreen(COLOR_BG);
  centeredText("INICIALIZANDO", 110, 1, COLOR_CYAN);

  if (!LittleFS.begin()) {
    // O display continua funcionando mesmo se o sistema de arquivos falhar.
  }

  loadLiveData();
  loadWifiCredentials();

  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.mode(WIFI_STA);

  if (credentials.magic == CREDENTIAL_MAGIC && credentials.ssid[0] != '\0') {
    WiFi.begin(credentials.ssid, credentials.password);
  }

  lastDataMs = millis();
  lastPersistMs = millis();
  currentScreen = Screen::HOME;
  screenNeedsDraw = true;
}

void loop() {
  serviceSerial();
  serviceStopOutput();
  serviceButtons();
  serviceWifi();

  unsigned long now = millis();

  if (testActive && (now - lastDataMs > TEST_TIMEOUT_MS)) {
    archiveTest();
  }

  if (now - lastPersistMs >= PERSIST_INTERVAL_MS) {
    saveLiveData();
    lastPersistMs = now;
  }

  if (currentScreen == Screen::HOME) {
    if (screenNeedsDraw || now - lastDisplayMs >= 500UL) {
      drawCurrentScreen();
      lastDisplayMs = now;
    }
  } else if (screenNeedsDraw) {
    drawCurrentScreen();
  }

  if (screenNeedsDraw == false && currentScreen == Screen::HOME) { /* tela atualizada no ciclo de desenho */ }
  yield();
}
