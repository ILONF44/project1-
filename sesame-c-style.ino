#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Wire.h>
#include <ESP32Servo.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#include "config.h"
#include "face-bitmaps.h"
#include "movement-sequences.h"
#include "web-page.h"

DNSServer        dnsServer;
WebServer        server(80);
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
Servo            servos[SERVO_COUNT];

const int servoPins[SERVO_COUNT]  = SERVO_PINS;
int8_t    servoSubtrim[SERVO_COUNT] = SERVO_SUBTRIM;

#define DNS_PORT 53

int frameDelay        = DEFAULT_FRAME_DELAY;
int walkCycles        = DEFAULT_WALK_CYCLES;
int motorCurrentDelay = DEFAULT_MOTOR_DELAY;
int faceFps           = DEFAULT_FACE_FPS;

char currentCommand[24] = "";

char currentFaceName[24] = "default";
const unsigned char* const* currentFaceFrames = NULL;
uint8_t       currentFaceFrameCount = 0;
uint8_t       currentFaceFrameIndex = 0;
unsigned long lastFaceFrameMs       = 0;
FaceAnimMode  currentFaceMode       = FACE_ANIM_LOOP;
int8_t        faceFrameDirection    = 1;
bool          faceAnimFinished      = false;
int           currentFaceFps        = 0;

bool          idleActive           = false;
bool          idleBlinkActive      = false;
unsigned long nextIdleBlinkMs      = 0;
uint8_t       idleBlinkRepeatsLeft = 0;

unsigned long lastInputTime      = 0;
bool          firstInputReceived = false;
bool          showingWifiInfo    = false;
int           wifiScrollPos      = 0;
unsigned long lastWifiScrollMs   = 0;
char          wifiInfoText[200]  = "";

bool      networkConnected = false;
IPAddress networkIP;
bool      mdnsOk = false;

typedef enum {
  WIFI_SETUP_IDLE,
  WIFI_SETUP_QUEUED,
  WIFI_SETUP_CONNECTING
} WifiSetupState;

WifiSetupState wifiSetupState    = WIFI_SETUP_IDLE;
char           wifiSetupSsid[33] = "";
char           wifiSetupPass[65] = "";
char           wifiSetupError[64] = "";
unsigned long  wifiSetupQueuedMs = 0;
unsigned long  wifiSetupStartMs  = 0;
bool           wifiRestoreApOnly = false;

#define WIFI_CONNECT_TIMEOUT_MS   15000
#define WIFI_SETUP_START_DELAY_MS 300

typedef struct {
  const char* name;
  const unsigned char* const* frames;
  uint8_t maxFrames;
} FaceEntry;

#define MAX_FACE_FRAMES 6

#define MAKE_FACE_FRAMES(name) \
  const unsigned char* const face_##name##_frames[] = { \
    epd_bitmap_##name, epd_bitmap_##name##_1, epd_bitmap_##name##_2, \
    epd_bitmap_##name##_3, epd_bitmap_##name##_4, epd_bitmap_##name##_5 \
  };
#define X(name) MAKE_FACE_FRAMES(name)
FACE_LIST
#undef X
#undef MAKE_FACE_FRAMES

const FaceEntry faceEntries[] = {
#define X(name) { #name, face_##name##_frames, MAX_FACE_FRAMES },
  FACE_LIST
#undef X
  { "default", face_defualt_frames, MAX_FACE_FRAMES }
};
#define FACE_COUNT (sizeof(faceEntries) / sizeof(faceEntries[0]))

typedef struct {
  const char* name;
  uint8_t fps;
} FaceFpsEntry;

const FaceFpsEntry faceFpsEntries[] = {
  { "walk", 1 }, { "rest", 1 }, { "swim", 1 }, { "dance", 1 }, { "wave", 1 },
  { "point", 5 }, { "stand", 1 }, { "cute", 1 }, { "pushup", 1 }, { "freaky", 1 },
  { "bow", 1 }, { "worm", 1 }, { "shake", 1 }, { "shrug", 1 }, { "dead", 2 },
  { "crab", 1 }, { "idle", 1 }, { "idle_blink", 7 }, { "default", 1 },
  { "happy", 1 }, { "talk_happy", 1 }, { "sad", 1 }, { "talk_sad", 1 },
  { "angry", 1 }, { "talk_angry", 1 }, { "surprised", 1 }, { "talk_surprised", 1 },
  { "sleepy", 1 }, { "talk_sleepy", 1 }, { "love", 1 }, { "talk_love", 1 },
  { "excited", 1 }, { "talk_excited", 1 }, { "confused", 1 }, { "talk_confused", 1 },
  { "thinking", 1 }, { "talk_thinking", 1 },
};
#define FACE_FPS_COUNT (sizeof(faceFpsEntries) / sizeof(faceFpsEntries[0]))

void copyText(char* dst, size_t size, const char* src);
void appendText(char* buf, size_t size, size_t* pos, const char* fmt, ...);
void jsonEscape(char* out, size_t size, const char* in);
bool jsonGetString(const char* json, const char* key, char* out, size_t size);
void ipToText(IPAddress ip, char* out, size_t size);
void getArg(const char* name, char* out, size_t size);
int  getArgInt(const char* name);
void setCommand(const char* cmd);
void clearCommand(void);
bool isCommand(const char* cmd);
void runCommandFromLoop(void);
void handleSerial(void);
void printHelp(void);
void updateFaceBitmap(const unsigned char* bitmap);
uint8_t countFrames(const unsigned char* const* frames, uint8_t maxFrames);
int  getFaceFpsForName(const char* faceName);
void updateAnimatedFace(void);
void scheduleNextIdleBlink(unsigned long minMs, unsigned long maxMs);
void exitIdle(void);
void updateIdleBlink(void);
void recordInput(void);
void updateWifiInfoScroll(void);
bool startMdns(void);
void announceNetwork(const char* ssid);
void setApOnlyInfoText(void);
void showWifiInfoNow(void);
bool connectToWifi(const char* ssid, const char* pass, uint32_t timeoutMs);
void finishWifiSetup(const char* err);
void updateWifiSetup(void);
void handleRoot(void);
void handleCommandWeb(void);
void handleGetSettings(void);
void handleSetSettings(void);
void handleGetStatus(void);
void handleApiCommand(void);
void handleWifiScan(void);
void handleWifiConnect(void);
void handleWifiStatus(void);
void handleNotFound(void);
void sendJson(int code, const char* json);

void copyText(char* dst, size_t size, const char* src) {
  if (size == 0) return;
  if (src == NULL) src = "";
  strncpy(dst, src, size - 1);
  dst[size - 1] = '\0';
}

void appendText(char* buf, size_t size, size_t* pos, const char* fmt, ...) {
  if (*pos >= size - 1) return;
  va_list args;
  va_start(args, fmt);
  int written = vsnprintf(buf + *pos, size - *pos, fmt, args);
  va_end(args);
  if (written < 0) return;
  *pos += (size_t)written;
  if (*pos > size - 1) *pos = size - 1;
}

void jsonEscape(char* out, size_t size, const char* in) {
  size_t o = 0;
  for (; *in != '\0' && o + 7 < size; in++) {
    unsigned char c = (unsigned char)*in;
    if (c == '\\' || c == '"') {
      out[o++] = '\\';
      out[o++] = (char)c;
    } else if (c < 0x20) {
      o += snprintf(out + o, size - o, "\\u%04x", c);
    } else {
      out[o++] = (char)c;
    }
  }
  out[o] = '\0';
}

bool jsonGetString(const char* json, const char* key, char* out, size_t size) {
  char pattern[40];
  snprintf(pattern, sizeof(pattern), "\"%s\"", key);

  const char* p = strstr(json, pattern);
  if (p == NULL) return false;
  p += strlen(pattern);

  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  if (*p != ':') return false;
  p++;
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  if (*p != '"') return false;
  p++;

  size_t i = 0;
  while (*p != '\0' && *p != '"' && i < size - 1) {
    out[i++] = *p++;
  }
  out[i] = '\0';
  return (*p == '"');
}

void ipToText(IPAddress ip, char* out, size_t size) {
  snprintf(out, size, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

void getArg(const char* name, char* out, size_t size) {
  copyText(out, size, server.arg(name).c_str());
}

int getArgInt(const char* name) {
  return atoi(server.arg(name).c_str());
}

void sendJson(int code, const char* json) {
  server.send(code, "application/json", json);
}

void setCommand(const char* cmd) { copyText(currentCommand, sizeof(currentCommand), cmd); }
void clearCommand(void)          { currentCommand[0] = '\0'; }
bool isCommand(const char* cmd)  { return strcmp(currentCommand, cmd) == 0; }

void runCommandFromLoop(void) {
  if (currentCommand[0] == '\0') return;

  const RobotCommand* cmd = findCommandByName(currentCommand);
  if (cmd == NULL) {
    Serial.printf("Unknown command: %s\n", currentCommand);
    clearCommand();
    return;
  }

  cmd->run();

  if (!cmd->repeatWhileHeld && isCommand(cmd->name)) {
    clearCommand();
  }
}

void setup() {
  Serial.begin(115200);
  randomSeed(micros());

  Wire.begin(I2C_SDA, I2C_SCL);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR)) {
    Serial.println("OLED not found! Check wiring (SDA/SCL) and board in config.h");
    while (1) delay(1000);
  }
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.println("Setting up WiFi...");
  display.display();

  WiFi.persistent(false);

  if (ENABLE_NETWORK_MODE && strlen(NETWORK_SSID) > 0) {
    if (!connectToWifi(NETWORK_SSID, NETWORK_PASS, 10000)) {
      Serial.println("Failed to connect to network. Running in AP-only mode.");
      WiFi.mode(WIFI_AP);
    }
  } else {
    WiFi.mode(WIFI_AP);
    Serial.println("Network mode disabled. Running in AP-only mode.");
  }

  WiFi.softAP(AP_SSID, AP_PASS);
  IPAddress apIP = WiFi.softAPIP();
  char apIpText[16];
  ipToText(apIP, apIpText, sizeof(apIpText));
  Serial.printf("AP created: %s  IP: %s\n", AP_SSID, apIpText);

  if (networkConnected) {
    announceNetwork(NETWORK_SSID);
  } else {
    setApOnlyInfoText();
    startMdns();
  }

  lastInputTime      = millis();
  firstInputReceived = false;
  showingWifiInfo    = false;

  dnsServer.start(DNS_PORT, "*", apIP);

  server.on("/",                 handleRoot);
  server.on("/cmd",              handleCommandWeb);
  server.on("/getSettings",      handleGetSettings);
  server.on("/setSettings",      handleSetSettings);
  server.on("/api/status",       handleGetStatus);
  server.on("/api/command",      handleApiCommand);
  server.on("/api/wifi/scan",    handleWifiScan);
  server.on("/api/wifi/connect", handleWifiConnect);
  server.on("/api/wifi/status",  handleWifiStatus);
  server.onNotFound(handleNotFound);
  server.begin();

  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);
  ESP32PWM::allocateTimer(2);
  ESP32PWM::allocateTimer(3);
  for (int i = 0; i < SERVO_COUNT; i++) {
    servos[i].setPeriodHertz(50);
    servos[i].attach(servoPins[i], 732, 2929);
  }
  delay(10);

  setFace("rest");
  Serial.println("HTTP server & Captive Portal started. Type 'help' in Serial Monitor.");
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();
  updateWifiSetup();
  updateAnimatedFace();
  updateIdleBlink();
  updateWifiInfoScroll();

  runCommandFromLoop();

  if (Serial.available()) handleSerial();
}

void printHelp(void) {
  Serial.println("--- Commands ---");
  Serial.println("rn <code>         run move, codes:");
  for (size_t i = 0; i < COMMAND_COUNT; i++) {
    Serial.printf("   %s = %s\n", COMMANDS[i].shortCode, COMMANDS[i].name);
  }
  Serial.println("fc <name>         set face (happy, sad, love...)");
  Serial.println("<motor> <angle>   one motor, e.g. '0 90'");
  Serial.println("all <angle>       all motors");
  Serial.println("st                show subtrim");
  Serial.println("st <motor> <val>  set subtrim (-90..90)");
  Serial.println("st save           print line for config.h");
  Serial.println("st reset          subtrim to 0");
}

void handleSerial(void) {
  static char buffer[32];
  static uint8_t pos = 0;

  char c = (char)Serial.read();
  if (c != '\n' && c != '\r') {
    if (pos < sizeof(buffer) - 1) buffer[pos++] = c;
    return;
  }
  if (pos == 0) return;
  buffer[pos] = '\0';
  pos = 0;
  recordInput();

  int motor, angle;

  if (strcmp(buffer, "run walk") == 0)  copyText(buffer, sizeof(buffer), "rn wf");
  if (strcmp(buffer, "run rest") == 0)  copyText(buffer, sizeof(buffer), "rn rs");
  if (strcmp(buffer, "run stand") == 0) copyText(buffer, sizeof(buffer), "rn st");

  if (strcmp(buffer, "help") == 0 || strcmp(buffer, "?") == 0) {
    printHelp();
  }
  else if (strncmp(buffer, "rn ", 3) == 0) {
    const RobotCommand* cmd = findCommandByCode(buffer + 3);
    if (cmd == NULL) {
      Serial.println("Unknown code. Type 'help'.");
    } else {
      setCommand(cmd->name);
      exitIdle();
      cmd->run();
      if (isCommand(cmd->name)) clearCommand();
    }
  }
  else if (strncmp(buffer, "face ", 5) == 0 || strncmp(buffer, "fc ", 3) == 0) {
    const char* faceName = (buffer[1] == 'c') ? buffer + 3 : buffer + 5;
    clearCommand();
    exitIdle();
    setFace(faceName);
    Serial.printf("Face set to %s\n", currentFaceName);
  }
  else if (strcmp(buffer, "subtrim") == 0 || strcmp(buffer, "st") == 0) {
    Serial.println("Subtrim values:");
    for (int i = 0; i < SERVO_COUNT; i++) {
      Serial.printf("Motor %d (%s): %+d\n", i, SERVO_NAMES[i], servoSubtrim[i]);
    }
  }
  else if (strcmp(buffer, "subtrim save") == 0 || strcmp(buffer, "st save") == 0) {
    Serial.println("Copy this line into config.h:");
    Serial.print("#define SERVO_SUBTRIM { ");
    for (int i = 0; i < SERVO_COUNT; i++) {
      Serial.print(servoSubtrim[i]);
      if (i < SERVO_COUNT - 1) Serial.print(", ");
    }
    Serial.println(" }");
  }
  else if (strcmp(buffer, "subtrim reset") == 0 || strcmp(buffer, "st reset") == 0) {
    for (int i = 0; i < SERVO_COUNT; i++) servoSubtrim[i] = 0;
    Serial.println("All subtrim values reset to 0");
  }
  else if (strncmp(buffer, "subtrim ", 8) == 0 || strncmp(buffer, "st ", 3) == 0) {
    const char* params = (buffer[1] == 't') ? buffer + 3 : buffer + 8;
    int value;
    if (sscanf(params, "%d %d", &motor, &value) == 2) {
      if (motor < 0 || motor >= SERVO_COUNT)  Serial.println("Invalid motor number (0-7)");
      else if (value < -90 || value > 90)     Serial.println("Subtrim must be -90..+90");
      else {
        servoSubtrim[motor] = (int8_t)value;
        Serial.printf("Motor %d subtrim set to %+d\n", motor, value);
      }
    }
  }
  else if (strncmp(buffer, "all ", 4) == 0) {
    if (sscanf(buffer + 4, "%d", &angle) == 1) {
      for (int i = 0; i < SERVO_COUNT; i++) setServoAngle(i, angle);
      Serial.printf("All servos set to %d\n", angle);
    }
  }
  else if (sscanf(buffer, "%d %d", &motor, &angle) == 2) {
    if (motor >= 0 && motor < SERVO_COUNT) {
      setServoAngle(motor, angle);
      Serial.printf("Servo %d set to %d\n", motor, angle);
    } else {
      Serial.println("Invalid motor number (0-7)");
    }
  }
  else {
    Serial.println("Unknown command. Type 'help'.");
  }
}

void setServoAngle(uint8_t channel, int angle) {
  if (channel >= SERVO_COUNT) return;
  int adjusted = constrain(angle + servoSubtrim[channel], 0, 180);
  servos[channel].write(adjusted);
  delayWithFace(motorCurrentDelay);
}

bool pressingCheck(const char* cmd, int ms) {
  unsigned long start = millis();
  while (millis() - start < (unsigned long)ms) {
    server.handleClient();
    dnsServer.processNextRequest();
    updateAnimatedFace();
    if (!isCommand(cmd)) {
      runStandPose(1);
      return false;
    }
    yield();
  }
  return true;
}

void delayWithFace(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    updateAnimatedFace();
    server.handleClient();
    dnsServer.processNextRequest();
    delay(5);
  }
}

void updateFaceBitmap(const unsigned char* bitmap) {
  display.clearDisplay();
  display.drawBitmap(0, 0, bitmap, 128, 64, SSD1306_WHITE);
  display.display();
}

uint8_t countFrames(const unsigned char* const* frames, uint8_t maxFrames) {
  if (frames == NULL || frames[0] == NULL) return 0;
  uint8_t count = 0;
  for (uint8_t i = 0; i < maxFrames; i++) {
    if (frames[i] == NULL) break;
    count++;
  }
  return count;
}

int getFaceFpsForName(const char* faceName) {
  for (size_t i = 0; i < FACE_FPS_COUNT; i++) {
    if (strcasecmp(faceName, faceFpsEntries[i].name) == 0) return faceFpsEntries[i].fps;
  }
  return faceFps;
}

void setFace(const char* faceName) {
  if (faceName == NULL || faceName[0] == '\0') return;
  if (strcmp(faceName, currentFaceName) == 0 && currentFaceFrames != NULL) return;

  copyText(currentFaceName, sizeof(currentFaceName), faceName);
  currentFaceFrameIndex = 0;
  lastFaceFrameMs       = 0;
  faceFrameDirection    = 1;
  faceAnimFinished      = false;
  currentFaceFps        = getFaceFpsForName(faceName);

  currentFaceFrames     = face_defualt_frames;
  currentFaceFrameCount = countFrames(face_defualt_frames, MAX_FACE_FRAMES);

  for (size_t i = 0; i < FACE_COUNT; i++) {
    if (strcasecmp(faceName, faceEntries[i].name) == 0) {
      currentFaceFrames     = faceEntries[i].frames;
      currentFaceFrameCount = countFrames(faceEntries[i].frames, faceEntries[i].maxFrames);
      break;
    }
  }

  if (currentFaceFrameCount == 0) {
    currentFaceFrames     = face_defualt_frames;
    currentFaceFrameCount = countFrames(face_defualt_frames, MAX_FACE_FRAMES);
    copyText(currentFaceName, sizeof(currentFaceName), "default");
    currentFaceFps = getFaceFpsForName("default");
  }

  if (currentFaceFrameCount > 0) updateFaceBitmap(currentFaceFrames[0]);
}

void setFaceMode(FaceAnimMode mode) {
  currentFaceMode    = mode;
  faceFrameDirection = 1;
  faceAnimFinished   = false;
}

void setFaceWithMode(const char* faceName, FaceAnimMode mode) {
  setFaceMode(mode);
  setFace(faceName);
}

void updateAnimatedFace(void) {
  if (currentFaceFrames == NULL || currentFaceFrameCount <= 1) return;
  if (currentFaceMode == FACE_ANIM_ONCE && faceAnimFinished) return;

  unsigned long now = millis();
  int fps = (currentFaceFps > 0) ? currentFaceFps : faceFps;
  if (fps < 1) fps = 1;
  if (now - lastFaceFrameMs < 1000UL / (unsigned long)fps) return;
  lastFaceFrameMs = now;

  uint8_t last = currentFaceFrameCount - 1;

  if (currentFaceMode == FACE_ANIM_LOOP) {
    currentFaceFrameIndex = (currentFaceFrameIndex + 1) % currentFaceFrameCount;
  }
  else if (currentFaceMode == FACE_ANIM_ONCE) {
    if (currentFaceFrameIndex >= last) {
      currentFaceFrameIndex = last;
      faceAnimFinished = true;
    } else {
      currentFaceFrameIndex++;
    }
  }
  else {
    if (faceFrameDirection > 0) {
      if (currentFaceFrameIndex >= last) {
        faceFrameDirection = -1;
        if (currentFaceFrameIndex > 0) currentFaceFrameIndex--;
      } else {
        currentFaceFrameIndex++;
      }
    } else {
      if (currentFaceFrameIndex == 0) {
        faceFrameDirection = 1;
        currentFaceFrameIndex++;
      } else {
        currentFaceFrameIndex--;
      }
    }
  }
  updateFaceBitmap(currentFaceFrames[currentFaceFrameIndex]);
}

void scheduleNextIdleBlink(unsigned long minMs, unsigned long maxMs) {
  nextIdleBlinkMs = millis() + (unsigned long)random(minMs, maxMs);
}

void enterIdle(void) {
  idleActive           = true;
  idleBlinkActive      = false;
  idleBlinkRepeatsLeft = 0;
  setFaceWithMode("idle", FACE_ANIM_BOOMERANG);
  scheduleNextIdleBlink(3000, 7000);
}

void exitIdle(void) {
  idleActive      = false;
  idleBlinkActive = false;
}

void updateIdleBlink(void) {
  if (!idleActive) return;

  if (!idleBlinkActive) {
    if (millis() >= nextIdleBlinkMs) {
      idleBlinkActive = true;
      if (idleBlinkRepeatsLeft == 0 && random(0, 100) < 30) {
        idleBlinkRepeatsLeft = 1;
      }
      setFaceWithMode("idle_blink", FACE_ANIM_ONCE);
    }
    return;
  }

  if (currentFaceMode == FACE_ANIM_ONCE && faceAnimFinished) {
    idleBlinkActive = false;
    setFaceWithMode("idle", FACE_ANIM_BOOMERANG);
    if (idleBlinkRepeatsLeft > 0) {
      idleBlinkRepeatsLeft--;
      scheduleNextIdleBlink(120, 220);
    } else {
      scheduleNextIdleBlink(3000, 7000);
    }
  }
}

void recordInput(void) {
  lastInputTime = millis();
  if (!firstInputReceived) {
    firstInputReceived = true;
    showingWifiInfo    = false;
  }
}

void updateWifiInfoScroll(void) {
  if (firstInputReceived) {
    if (showingWifiInfo) {
      showingWifiInfo = false;
      if (currentFaceFrames != NULL && currentFaceFrameCount > 0) {
        updateFaceBitmap(currentFaceFrames[currentFaceFrameIndex]);
      }
    }
    return;
  }

  unsigned long now = millis();
  if (!showingWifiInfo && (now - lastInputTime >= 30000)) {
    showingWifiInfo  = true;
    wifiScrollPos    = 0;
    lastWifiScrollMs = now;
  }
  if (!showingWifiInfo) return;
  if (now - lastWifiScrollMs < 150) return;
  lastWifiScrollMs = now;

  display.clearDisplay();
  if (currentFaceFrames != NULL && currentFaceFrameCount > 0) {
    display.drawBitmap(0, 0, currentFaceFrames[currentFaceFrameIndex], 128, 64, SSD1306_WHITE);
  }
  display.fillRect(0, 0, 128, 10, SSD1306_BLACK);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setTextWrap(false);
  display.setCursor(-wifiScrollPos, 1);
  display.print(wifiInfoText);
  display.setTextWrap(true);
  display.display();

  wifiScrollPos += 2;
  if (wifiScrollPos >= (int)(strlen(wifiInfoText) * 6)) wifiScrollPos = 0;
}

bool startMdns(void) {
  mdnsOk = MDNS.begin(DEVICE_HOSTNAME);
  if (mdnsOk) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("mDNS started: http://%s.local\n", DEVICE_HOSTNAME);
  } else {
    Serial.println("Error setting up mDNS responder!");
  }
  return mdnsOk;
}

void announceNetwork(const char* ssid) {
  char apIp[16], netIp[16];
  MDNS.end();
  startMdns();
  ipToText(WiFi.softAPIP(), apIp, sizeof(apIp));
  ipToText(networkIP, netIp, sizeof(netIp));
  snprintf(wifiInfoText, sizeof(wifiInfoText),
           "AP: %s (%s)  |  Network: %s (%s) or %s.local  |  ",
           AP_SSID, apIp, ssid, netIp, DEVICE_HOSTNAME);
}

void setApOnlyInfoText(void) {
  char apIp[16];
  ipToText(WiFi.softAPIP(), apIp, sizeof(apIp));
  snprintf(wifiInfoText, sizeof(wifiInfoText),
           "Connect to WiFi: %s  |  Pass: %s  |  IP: %s  |  Captive Portal will auto-open!  |  ",
           AP_SSID, AP_PASS, apIp);
}

void showWifiInfoNow(void) {
  firstInputReceived = false;
  lastInputTime      = millis() - 30000;
  showingWifiInfo    = false;
}

bool connectToWifi(const char* ssid, const char* pass, uint32_t timeoutMs) {
  if (ssid == NULL || ssid[0] == '\0') return false;

  Serial.printf("Connecting to WiFi network: %s\n", ssid);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setHostname(DEVICE_HOSTNAME);
  WiFi.begin(ssid, pass);

  unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) break;
    if (millis() - start > 1000 && (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL)) break;
    delay(250);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi connect failed.");
    WiFi.disconnect();
    return false;
  }

  networkConnected = true;
  networkIP = WiFi.localIP();
  char ip[16];
  ipToText(networkIP, ip, sizeof(ip));
  Serial.printf("Connected! IP: %s\n", ip);
  return true;
}

void finishWifiSetup(const char* err) {
  copyText(wifiSetupError, sizeof(wifiSetupError), err);
  memset(wifiSetupPass, 0, sizeof(wifiSetupPass));
  wifiSetupState = WIFI_SETUP_IDLE;
}

void updateWifiSetup(void) {
  if (wifiSetupState == WIFI_SETUP_IDLE) {
    static unsigned long lastCheckMs = 0;
    if (millis() - lastCheckMs < 5000) return;
    lastCheckMs = millis();

    bool live = (WiFi.status() == WL_CONNECTED);
    if (live != networkConnected) {
      networkConnected = live;
      if (live) {
        networkIP = WiFi.localIP();
        announceNetwork(WiFi.SSID().c_str());
      } else {
        Serial.println("Station link lost.");
      }
    }
    return;
  }

  if (wifiSetupState == WIFI_SETUP_QUEUED) {
    if (millis() - wifiSetupQueuedMs < WIFI_SETUP_START_DELAY_MS) return;
    Serial.printf("Connecting to WiFi network: %s\n", wifiSetupSsid);
    WiFi.mode(WIFI_AP_STA);
    WiFi.setHostname(DEVICE_HOSTNAME);
    WiFi.begin(wifiSetupSsid, wifiSetupPass);
    wifiSetupStartMs = millis();
    wifiSetupState   = WIFI_SETUP_CONNECTING;
    return;
  }

  wl_status_t st = WiFi.status();
  if (st == WL_CONNECTED) {
    networkConnected = true;
    networkIP = WiFi.localIP();
    char ip[16];
    ipToText(networkIP, ip, sizeof(ip));
    Serial.printf("Connected! IP: %s\n", ip);
    announceNetwork(wifiSetupSsid);
    showWifiInfoNow();
    finishWifiSetup("");
    return;
  }

  bool terminal = (millis() - wifiSetupStartMs > 1000) &&
                  (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL);
  if (terminal || millis() - wifiSetupStartMs >= WIFI_CONNECT_TIMEOUT_MS) {
    const char* err;
    if (st == WL_NO_SSID_AVAIL)       err = "Network not found";
    else if (st == WL_CONNECT_FAILED) err = "Wrong password or connection rejected";
    else                              err = "Connection timed out";

    Serial.printf("WiFi connect failed: %s\n", err);
    WiFi.disconnect();
    networkConnected = false;
    setApOnlyInfoText();
    finishWifiSetup(err);
  }
}

void handleRoot(void) {
  server.send(200, "text/html", index_html);
}

void handleCommandWeb(void) {
  char value[24];

  if (server.hasArg("pose") || server.hasArg("go")) {
    getArg(server.hasArg("pose") ? "pose" : "go", value, sizeof(value));
    setCommand(value);
    recordInput();
    exitIdle();
    server.send(200, "text/plain", "OK");
  }
  else if (server.hasArg("stop")) {
    clearCommand();
    recordInput();
    server.send(200, "text/plain", "OK");
  }
  else if (server.hasArg("motor") && server.hasArg("value")) {
    char motorText[8];
    getArg("motor", motorText, sizeof(motorText));
    int motorNum = atoi(motorText);
    int servoIdx = servoNameToIndex(motorText);
    int angle    = getArgInt("value");

    if (angle < 0 || angle > 180) {
      server.send(400, "text/plain", "Invalid motor or angle");
    } else if (motorNum >= 1 && motorNum <= SERVO_COUNT) {
      setServoAngle(motorNum - 1, angle);
      recordInput();
      server.send(200, "text/plain", "OK");
    } else if (servoIdx != -1) {
      setServoAngle(servoIdx, angle);
      recordInput();
      server.send(200, "text/plain", "OK");
    } else {
      server.send(400, "text/plain", "Invalid motor or angle");
    }
  }
  else {
    server.send(400, "text/plain", "Bad Args");
  }
}

void handleGetSettings(void) {
  char json[128];
  snprintf(json, sizeof(json),
           "{\"frameDelay\":%d,\"walkCycles\":%d,\"motorCurrentDelay\":%d,\"faceFps\":%d}",
           frameDelay, walkCycles, motorCurrentDelay, faceFps);
  sendJson(200, json);
}

void handleSetSettings(void) {
  if (server.hasArg("frameDelay"))        frameDelay        = constrain(getArgInt("frameDelay"), 10, 2000);
  if (server.hasArg("walkCycles"))        walkCycles        = constrain(getArgInt("walkCycles"), 1, 100);
  if (server.hasArg("motorCurrentDelay")) motorCurrentDelay = constrain(getArgInt("motorCurrentDelay"), 0, 500);
  if (server.hasArg("faceFps"))           faceFps           = constrain(getArgInt("faceFps"), 1, 30);
  server.send(200, "text/plain", "OK");
}

void handleGetStatus(void) {
  char json[256];
  size_t pos = 0;
  char ip[16];

  ipToText(WiFi.softAPIP(), ip, sizeof(ip));
  appendText(json, sizeof(json), &pos,
             "{\"currentCommand\":\"%s\",\"currentFace\":\"%s\",\"networkConnected\":%s,\"apIP\":\"%s\"",
             currentCommand, currentFaceName, networkConnected ? "true" : "false", ip);
  if (networkConnected) {
    ipToText(networkIP, ip, sizeof(ip));
    appendText(json, sizeof(json), &pos, ",\"networkIP\":\"%s\"", ip);
  }
  appendText(json, sizeof(json), &pos, "}");
  sendJson(200, json);
}

void handleApiCommand(void) {
  if (server.method() != HTTP_POST) {
    sendJson(405, "{\"error\":\"Method not allowed\"}");
    return;
  }

  char body[256];
  char command[24] = "";
  char face[24]    = "";
  getArg("plain", body, sizeof(body));
  Serial.printf("API Command received: %s\n", body);

  bool hasFace         = jsonGetString(body, "face", face, sizeof(face));
  bool hasCommandField = (strstr(body, "\"command\"") != NULL);

  if (!hasFace && !hasCommandField) {
    sendJson(400, "{\"error\":\"Missing command field\"}");
    return;
  }
  if (hasCommandField && !jsonGetString(body, "command", command, sizeof(command))) {
    sendJson(400, "{\"error\":\"Invalid command format\"}");
    return;
  }

  if (hasFace) {
    if (!hasCommandField) exitIdle();
    setFace(face);
  }
  recordInput();

  if (!hasCommandField) {
    sendJson(200, "{\"status\":\"ok\",\"message\":\"Face updated\"}");
  } else if (strcmp(command, "stop") == 0) {
    clearCommand();
    sendJson(200, "{\"status\":\"ok\",\"message\":\"Command stopped\"}");
  } else {
    setCommand(command);
    exitIdle();
    sendJson(200, "{\"status\":\"ok\",\"message\":\"Command executed\"}");
  }
}

void handleWifiScan(void) {
  int n = WiFi.scanComplete();

  if (n == WIFI_SCAN_RUNNING) {
    sendJson(200, "{\"scanning\":true}");
    return;
  }
  if (n < 0) {
    if (wifiSetupState == WIFI_SETUP_IDLE) {
      if (WiFi.getMode() == WIFI_AP) {
        WiFi.mode(WIFI_AP_STA);
        wifiRestoreApOnly = true;
      }
      WiFi.scanNetworks(true);
    }
    sendJson(200, "{\"scanning\":true}");
    return;
  }

  static char json[3072];
  size_t pos = 0;
  char ssid[200];

  appendText(json, sizeof(json), &pos, "[");
  for (int i = 0; i < n; i++) {
    if (sizeof(json) - pos < 260) break;
    jsonEscape(ssid, sizeof(ssid), WiFi.SSID(i).c_str());
    appendText(json, sizeof(json), &pos, "%s{\"ssid\":\"%s\",\"rssi\":%d,\"secure\":%s}",
               (i > 0) ? "," : "", ssid, (int)WiFi.RSSI(i),
               (WiFi.encryptionType(i) == WIFI_AUTH_OPEN) ? "false" : "true");
  }
  appendText(json, sizeof(json), &pos, "]");
  WiFi.scanDelete();

  if (wifiRestoreApOnly && wifiSetupState == WIFI_SETUP_IDLE && WiFi.status() != WL_CONNECTED) {
    WiFi.mode(WIFI_AP);
  }
  wifiRestoreApOnly = false;
  sendJson(200, json);
}

void handleWifiConnect(void) {
  if (server.method() != HTTP_POST) {
    sendJson(405, "{\"success\":false,\"error\":\"Method not allowed\"}");
    return;
  }
  if (server.arg("ssid").length() == 0) {
    sendJson(400, "{\"success\":false,\"error\":\"SSID required\"}");
    return;
  }
  if (wifiSetupState != WIFI_SETUP_IDLE) {
    sendJson(409, "{\"success\":false,\"error\":\"Connection attempt already in progress\"}");
    return;
  }

  getArg("ssid", wifiSetupSsid, sizeof(wifiSetupSsid));
  getArg("password", wifiSetupPass, sizeof(wifiSetupPass));
  wifiSetupError[0] = '\0';
  wifiSetupQueuedMs = millis();
  wifiSetupState    = WIFI_SETUP_QUEUED;
  wifiRestoreApOnly = false;
  sendJson(200, "{\"success\":true,\"pending\":true}");
}

void handleWifiStatus(void) {
  char json[384];
  char text[200];
  size_t pos = 0;
  bool connected = (WiFi.status() == WL_CONNECTED);

  appendText(json, sizeof(json), &pos, "{\"connected\":%s,\"connecting\":%s",
             connected ? "true" : "false",
             (wifiSetupState != WIFI_SETUP_IDLE) ? "true" : "false");

  if (wifiSetupError[0] != '\0') {
    jsonEscape(text, sizeof(text), wifiSetupError);
    appendText(json, sizeof(json), &pos, ",\"lastError\":\"%s\"", text);
  }
  if (connected) {
    char ip[16];
    jsonEscape(text, sizeof(text), WiFi.SSID().c_str());
    ipToText(WiFi.localIP(), ip, sizeof(ip));
    appendText(json, sizeof(json), &pos,
               ",\"ssid\":\"%s\",\"ip\":\"%s\",\"host\":\"%s.local\",\"mdns\":%s,\"rssi\":%d",
               text, ip, DEVICE_HOSTNAME, mdnsOk ? "true" : "false", (int)WiFi.RSSI());
  }
  appendText(json, sizeof(json), &pos, "}");
  sendJson(200, json);
}

void handleNotFound(void) {
  if (strncmp(server.uri().c_str(), "/api/", 5) == 0) {
    sendJson(404, "{\"error\":\"Not found\"}");
    return;
  }
  handleRoot();
}
