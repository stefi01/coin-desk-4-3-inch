/*
  Coin desk — Freenove FNK0115B, 4.3 inch TN, 480x272.
  Face is a giant clock, a weather widget, one coin, and its graph.
  One MENU button. Wi-Fi, dim, light, coins, and about live in the menu.
  Prices and the graph come from Kraken's public feed. No account.
  Built-in coins plus up to 10 the user types. A typed coin is stored only
  after Kraken returns a price for that USD pair.
  XPT2046_Touchscreen.h and .cpp sit in this folder. Touch SPI is 1 MHz.
  The panel bounce buffer is 272 * 20 so the picture does not slide.
  Own prefs name cdesk. Does not clear weather, trains, the scope, or ships.
  Menu: ESP32S3 Dev Module, OPI PSRAM, Flash 16MB, USB CDC On Boot Enabled.
  Partition: 16M Flash (3MB APP/9.9MB FATFS). Two 3MB app slots, so a
  GitHub install has a place to land.
  About checks https://github.com/stefi01/coin-desk-4-3-inch.
  CHECK reads ota/version.txt. INSTALL reads ota/coin_43.bin.
*/

#include <Arduino_GFX_Library.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include "esp_ota_ops.h"
#include <Preferences.h>
#include <SPI.h>
#include "XPT2046_Touchscreen.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define GFX_BL 2
#define PW 480
#define PH 272
#define PIN_DE 40
#define PIN_VSYNC 41
#define PIN_HSYNC 39
#define PIN_PCLK 42
#define TOUCH_SCK 12
#define TOUCH_MISO 13
#define TOUCH_MOSI 11
#define TOUCH_CS 38
#define TOUCH_IRQ 18
#define KW 48
#define MAX_G 60

enum { PG_FACE = 0, PG_MENU, PG_COINS, PG_WIFI, PG_ADD, PG_ABOUT };

#define MAX_EXTRA 10
#define COIN_PAGE 16
#define CDESK_VER "1.0"
#define CDESK_GH_USER "stefi01"
#define CDESK_GH_REPO "coin-desk-4-3-inch"
#define CDESK_GH_BIN "coin_43.bin"

XPT2046_Touchscreen ts(TOUCH_CS, TOUCH_IRQ);
Arduino_ESP32RGBPanel *rgbBus = nullptr;
Arduino_RGB_Display *panel = nullptr;
Arduino_GFX *gfx = nullptr;
Preferences prefs;
portMUX_TYPE coinMux = portMUX_INITIALIZER_UNLOCKED;

uint16_t COL_BG, COL_TXT, COL_HOT, COL_DIM, COL_MID, COL_UP, COL_DN, COL_WHT;

struct CoinDef {
  const char *name;
  const char *pair;
};

static const CoinDef COINS[] = {
    {"BTC", "XBTUSD"},   {"ETH", "ETHUSD"},     {"SOL", "SOLUSD"},    {"XRP", "XRPUSD"},
    {"DOGE", "XDGUSD"},  {"ADA", "ADAUSD"},     {"AVAX", "AVAXUSD"},  {"LINK", "LINKUSD"},
    {"LTC", "LTCUSD"},   {"DOT", "DOTUSD"},     {"TRX", "TRXUSD"},    {"TON", "TONUSD"},
    {"UNI", "UNIUSD"},   {"NEAR", "NEARUSD"},   {"ATOM", "ATOMUSD"},  {"PEPE", "PEPEUSD"},
    {"BCH", "BCHUSD"},   {"XLM", "XLMUSD"},     {"ALGO", "ALGOUSD"},  {"FIL", "FILUSD"},
    {"AAVE", "AAVEUSD"}, {"APT", "APTUSD"},     {"ARB", "ARBUSD"},    {"OP", "OPUSD"},
    {"SUI", "SUIUSD"},   {"INJ", "INJUSD"},     {"SEI", "SEIUSD"},    {"TIA", "TIAUSD"},
    {"HBAR", "HBARUSD"}, {"ICP", "ICPUSD"},     {"ETC", "ETCUSD"},    {"SHIB", "SHIBUSD"},
    {"BONK", "BONKUSD"}, {"WIF", "WIFUSD"},     {"FET", "FETUSD"},    {"RENDER", "RENDERUSD"},
    {"POL", "POLUSD"},   {"TAO", "TAOUSD"},     {"PENGU", "PENGUUSD"},{"JUP", "JUPUSD"},
    {"ONDO", "ONDOUSD"}, {"WLD", "WLDUSD"},     {"FLOKI", "FLOKIUSD"},{"CRO", "CROUSD"},
    {"HYPE", "HYPEUSD"}, {"BERA", "BERAUSD"},   {"QNT", "QNTUSD"},    {"GRT", "GRTUSD"},
};
const int NCOIN = (int)(sizeof(COINS) / sizeof(COINS[0]));

static const int HOLD_SEC[] = {5, 10, 15, 30, 60, 300};
static const char *HOLD_NAME[] = {"5s", "10s", "15s", "30s", "1m", "5m"};
const int NHOLD = 6;

static const int RANGE_MIN[] = {1, 5, 30, 240};
static const int RANGE_SPAN[] = {3600, 4 * 3600, 86400, 7 * 86400};
static const char *RANGE_NAME[] = {"1H", "4H", "24H", "1W"};
const int NRANGE = 4;

static const char *WDAY[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

int page = PG_FACE;
int coinIx = 0;
int coinPage = 0;
int rangeIx = 2;
int holdIx = 3;
int lookIx = 0;
int blLevel = 2;
int useC = 0;
uint64_t coinMask = 0x3;
char extraSym[MAX_EXTRA][10];
int nExtra = 0;
char addBuf[10] = "";
char addMsg[32] = "";
char addCheck[10] = "";
volatile int addCheckPend = 0;
volatile int addCheckDone = 0;
bool addBusy = false;
char otaMsg[48] = "";
char otaLatest[12] = "";
volatile int otaKind = 0;
volatile bool otaBusy = false;
volatile int otaPct = -1;
bool otaNewer = false;
volatile bool aboutDirty = false;
volatile bool netPause = false;
volatile bool faceDirty = false;
volatile bool pullNow = true;

float price = 0;
float barO[MAX_G], barH[MAX_G], barL[MAX_G], barC[MAX_G];
int nGraph = 0;
bool graphUp = true;
bool quoteOk = false;
int8_t shock[64];
int8_t shockAck[64];
char place[20] = "";
float wxC = 0;
int wxCode = -1;
bool wxOk = false;
bool havePlace = false;
int fngVal = -1;
char fngName[16] = "";
bool fngOk = false;
float placeLat = 0, placeLon = 0;

char wifiSsid[64] = "";
char wifiPass[64] = "";
char wifiScan[16][33];
int nWifiScan = 0, wifiScanTop = 0, wifiFocus = 0;
bool wifiShift = false, wifiSym = false, wifiScanBusy = false;
char wifiMsg[28] = "";
uint32_t lastTouch = 0;
bool fingerDown = false;

void cols() {
  COL_BG = RGB565(8, 10, 14);
  COL_TXT = RGB565(236, 238, 242);
  COL_HOT = RGB565(255, 176, 48);
  COL_DIM = RGB565(22, 26, 34);
  COL_MID = RGB565(140, 148, 160);
  COL_UP = RGB565(46, 196, 96);
  COL_DN = RGB565(226, 64, 72);
  COL_WHT = RGB565(250, 250, 252);
}

void applyBl() {
  pinMode(GFX_BL, OUTPUT);
  if (blLevel >= 2) {
    digitalWrite(GFX_BL, HIGH);
    return;
  }
  analogWrite(GFX_BL, blLevel == 0 ? 70 : 150);
}

void centre(const char *s, int cx, int y) {
  int16_t x1, y1;
  uint16_t w, h;
  gfx->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  gfx->setCursor(cx - (int)w / 2, y);
  gfx->print(s);
}

bool hit(int x, int y, int x0, int y0, int x1, int y1) {
  return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

void chip(int x, int y, int w, int h, const char *t, bool on) {
  gfx->fillRoundRect(x, y, w, h, 3, on ? COL_HOT : COL_DIM);
  gfx->setTextColor(on ? COL_BG : COL_TXT, on ? COL_HOT : COL_DIM);
  gfx->setTextSize(1);
  centre(t, x + w / 2, y + (h / 2) - 4);
}

const char *blWord() {
  if (blLevel <= 0) return "LOW";
  if (blLevel == 1) return "MID";
  return "HIGH";
}

int coinCount() { return NCOIN + nExtra; }

bool coinOn(int i) {
  return i >= 0 && i < coinCount() && (coinMask & (1ULL << i));
}

void setCoin(int i, bool on) {
  if (i < 0 || i >= 64) return;
  uint64_t bit = 1ULL << i;
  if (on) coinMask |= bit;
  else coinMask &= ~bit;
}

int nextOn(int from) {
  int n = coinCount();
  if (n < 1) return 0;
  for (int k = 1; k <= n; k++) {
    int j = (from + k) % n;
    if (j < 0) j += n;
    if (coinOn(j)) return j;
  }
  return 0;
}

const char *coinName(int ix) {
  if (ix >= 0 && ix < NCOIN) return COINS[ix].name;
  int e = ix - NCOIN;
  if (e >= 0 && e < nExtra) return extraSym[e];
  return "";
}

void coinPair(int ix, char *out, int n) {
  if (ix >= 0 && ix < NCOIN) {
    strlcpy(out, COINS[ix].pair, n);
    return;
  }
  int e = ix - NCOIN;
  if (e >= 0 && e < nExtra) snprintf(out, n, "%sUSD", extraSym[e]);
  else if (n > 0) out[0] = 0;
}

int findCoin(const char *name) {
  for (int i = 0; i < coinCount(); i++)
    if (!strcmp(coinName(i), name)) return i;
  return -1;
}

void packExtras(char *buf, int n) {
  buf[0] = 0;
  for (int i = 0; i < nExtra; i++) {
    if (i) strlcat(buf, ",", n);
    strlcat(buf, extraSym[i], n);
  }
}

void loadExtras(const char *s) {
  nExtra = 0;
  while (s && *s && nExtra < MAX_EXTRA) {
    while (*s == ',' || *s == ' ') s++;
    if (!*s) break;
    int k = 0;
    while (*s && *s != ',') {
      char c = *s++;
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (k < 9 && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) extraSym[nExtra][k++] = c;
    }
    extraSym[nExtra][k] = 0;
    if (k >= 1) nExtra++;
    while (*s && *s != ',') s++;
  }
}

void fmtPx(char *b, int n, float v) {
  if (v >= 1000.f) snprintf(b, n, "$%.0f", v);
  else if (v >= 1.f) snprintf(b, n, "$%.2f", v);
  else if (v >= 0.01f) snprintf(b, n, "$%.4f", v);
  else snprintf(b, n, "$%.6f", v);
}

const char *skyWord(int c) {
  if (c < 0) return "";
  if (c == 0) return "clear";
  if (c <= 3) return "cloud";
  if (c == 45 || c == 48) return "fog";
  if (c >= 51 && c <= 67) return "rain";
  if (c >= 71 && c <= 77) return "snow";
  if (c >= 80 && c <= 82) return "showers";
  if (c >= 95) return "storm";
  return "sky";
}

const char *jFind(const char *json, const char *key) {
  char pat[40];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = strstr(json, pat);
  if (!p) return nullptr;
  p += strlen(pat);
  while (*p == ' ') p++;
  return p;
}

bool jNum(const char *json, const char *key, float *out) {
  char pat[40];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = json;
  while ((p = strstr(p, pat)) != nullptr) {
    const char *v = p + strlen(pat);
    while (*v == ' ') v++;
    if (*v != '"') {
      char *end = nullptr;
      float n = strtof(v, &end);
      if (end != v) {
        *out = n;
        return true;
      }
    }
    p += strlen(pat);
  }
  return false;
}

bool jStr(const char *json, const char *key, char *out, int n) {
  const char *p = jFind(json, key);
  if (!p || *p != '"') {
    out[0] = 0;
    return false;
  }
  p++;
  int i = 0;
  while (*p && *p != '"' && i < n - 1) out[i++] = *p++;
  out[i] = 0;
  return i > 0;
}

void noteHttp(HTTPClient &http) {
  http.setTimeout(12000);
  http.setConnectTimeout(8000);
  http.setReuse(false);
  http.setUserAgent("CoinDesk/1.0");
}

bool httpGet(const char *url, char *body, int cap) {
  body[0] = 0;
  if (netPause) return false;
  WiFiClientSecure cli;
  cli.setInsecure();
  HTTPClient http;
  noteHttp(http);
  bool ok = false;
  if (http.begin(cli, url)) {
    int code = http.GET();
    if (code == 200) {
      String s = http.getString();
      int n = s.length();
      if (n >= cap) n = cap - 1;
      if (n > 0) memcpy(body, s.c_str(), n);
      body[n] = 0;
      ok = n > 2;
    }
    http.end();
  }
  cli.stop();
  return ok;
}

bool quoteField(const char *body, const char *key, int which, float *out) {
  const char *p = strstr(body, key);
  if (!p) return false;
  p += strlen(key);
  for (int i = 0; i <= which; i++) {
    const char *a = strchr(p, '"');
    if (!a) return false;
    if (i == which) {
      *out = (float)atof(a + 1);
      return *out > 0.f;
    }
    const char *b = strchr(a + 1, '"');
    if (!b) return false;
    p = b + 1;
  }
  return false;
}

void useZone(const char *id, long offsetSec) {
  const char *posix = nullptr;
  if (id && strstr(id, "Los_Angeles")) posix = "PST8PDT,M3.2.0,M11.1.0";
  else if (id && strstr(id, "Denver")) posix = "MST7MDT,M3.2.0,M11.1.0";
  else if (id && strstr(id, "Phoenix")) posix = "MST7";
  else if (id && strstr(id, "Chicago")) posix = "CST6CDT,M3.2.0,M11.1.0";
  else if (id && strstr(id, "New_York")) posix = "EST5EDT,M3.2.0,M11.1.0";
  else if (id && strstr(id, "Anchorage")) posix = "AKST9AKDT,M3.2.0,M11.1.0";
  else if (id && strstr(id, "Honolulu")) posix = "HST10";
  if (posix) {
    configTzTime(posix, "pool.ntp.org", "time.nist.gov");
    return;
  }
  int west = (int)(-offsetSec / 3600);
  char z[12];
  snprintf(z, sizeof(z), "XXX%d", west);
  configTzTime(z, "pool.ntp.org", "time.nist.gov");
}

void pullPlace() {
  if (havePlace) return;
  char body[1400];
  if (!httpGet("https://ipwho.is/", body, sizeof(body))) return;
  float lat = 0, lon = 0, off = 0;
  if (!jNum(body, "latitude", &lat) || !jNum(body, "longitude", &lon)) return;
  jNum(body, "offset", &off);
  char id[40];
  jStr(body, "id", id, sizeof(id));
  char city[24];
  city[0] = 0;
  jStr(body, "city", city, sizeof(city));
  if (strlen(city) > 12) city[12] = 0;
  placeLat = lat;
  placeLon = lon;
  havePlace = true;
  strlcpy(place, city, sizeof(place));
  useZone(id, (long)off);
  pullNow = true;
}

void pullWeather() {
  if (!havePlace) return;
  char url[180];
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f&current=temperature_2m,weather_code&temperature_unit=%s",
           placeLat, placeLon, useC ? "celsius" : "fahrenheit");
  char body[900];
  if (!httpGet(url, body, sizeof(body))) return;
  float t = 0, code = 0;
  if (!jNum(body, "temperature_2m", &t)) return;
  jNum(body, "weather_code", &code);
  wxC = t;
  wxCode = (int)code;
  wxOk = true;
  if (page == PG_FACE) faceDirty = true;
}

void pullFear() {
  char body[400];
  if (!httpGet("https://api.alternative.me/fng/?limit=1", body, sizeof(body))) return;
  char val[8];
  char name[16];
  if (!jStr(body, "value", val, sizeof(val))) return;
  if (!jStr(body, "value_classification", name, sizeof(name))) return;
  int n = atoi(val);
  if (n < 0 || n > 100) return;
  fngVal = n;
  strlcpy(fngName, name, sizeof(fngName));
  fngOk = true;
  if (page == PG_FACE) faceDirty = true;
}

void takeCloses(char *win, int *fill, float *o, float *h, float *l, float *c, int *n) {
  int f = *fill;
  int i = 0;
  while (i < f) {
    if (win[i] != '[') {
      i++;
      continue;
    }
    if (i + 1 >= f) break;
    if (win[i + 1] < '0' || win[i + 1] > '9') {
      i++;
      continue;
    }
    int q = i + 1;
    float v[4];
    int got = 0;
    bool shortBuf = false;
    while (got < 4) {
      int a = -1;
      for (int k = q; k < f; k++) {
        if (win[k] == '"') {
          a = k;
          break;
        }
      }
      if (a < 0) {
        shortBuf = true;
        break;
      }
      int b = -1;
      for (int k = a + 1; k < f; k++) {
        if (win[k] == '"') {
          b = k;
          break;
        }
      }
      if (b < 0) {
        shortBuf = true;
        break;
      }
      int len = b - (a + 1);
      if (len <= 0 || len >= 20) {
        q = b + 1;
        got = -1;
        break;
      }
      char num[20];
      memcpy(num, win + a + 1, (size_t)len);
      num[len] = 0;
      v[got++] = (float)atof(num);
      q = b + 1;
    }
    if (shortBuf) break;
    if (got == 4 && v[3] > 0.f) {
      if (*n < MAX_G) {
        o[*n] = v[0];
        h[*n] = v[1];
        l[*n] = v[2];
        c[*n] = v[3];
        (*n)++;
      } else {
        memmove(o, o + 1, (MAX_G - 1) * sizeof(float));
        memmove(h, h + 1, (MAX_G - 1) * sizeof(float));
        memmove(l, l + 1, (MAX_G - 1) * sizeof(float));
        memmove(c, c + 1, (MAX_G - 1) * sizeof(float));
        o[MAX_G - 1] = v[0];
        h[MAX_G - 1] = v[1];
        l[MAX_G - 1] = v[2];
        c[MAX_G - 1] = v[3];
      }
      i = q;
    } else
      i = (q > i) ? q : i + 1;
  }
  if (i > 0 && i <= f) {
    memmove(win, win + i, (size_t)(f - i));
    *fill = f - i;
    win[*fill] = 0;
  }
}

bool pullCandles(const char *pair, int rng, float *o, float *h, float *l, float *c, int *nout) {
  *nout = 0;
  time_t now = time(nullptr);
  if (now < 1700000000L || rng < 0 || rng >= NRANGE) return false;
  char url[140];
  snprintf(url, sizeof(url), "https://api.kraken.com/0/public/OHLC?pair=%s&interval=%d&since=%ld", pair,
           RANGE_MIN[rng], (long)(now - RANGE_SPAN[rng]));
  WiFiClientSecure cli;
  cli.setInsecure();
  HTTPClient http;
  noteHttp(http);
  bool bad = false;
  bool opened = http.begin(cli, url);
  if (opened) {
    int code = http.GET();
    if (code == 200) {
      WiFiClient *stream = http.getStreamPtr();
      if (!stream) bad = true;
      else {
        stream->setTimeout(2000);
        char win[768];
        int fill = 0;
        bool checked = false;
        uint32_t t0 = millis();
        while (millis() - t0 < 12000 && !bad) {
          int room = (int)sizeof(win) - 1 - fill;
          if (room < 64) {
            takeCloses(win, &fill, o, h, l, c, nout);
            if (fill > 500) {
              memmove(win, win + 200, (size_t)(fill - 200));
              fill -= 200;
              win[fill] = 0;
            }
            room = (int)sizeof(win) - 1 - fill;
            if (room < 64) break;
          }
          int av = stream->available();
          if (av <= 0) {
            if (!http.connected()) break;
            vTaskDelay(pdMS_TO_TICKS(8));
            continue;
          }
          if (av > room) av = room;
          int r = stream->read((uint8_t *)win + fill, (size_t)av);
          if (r <= 0) break;
          fill += r;
          win[fill] = 0;
          if (!checked && fill > 24) {
            checked = true;
            if (strstr(win, "\"error\":[\"")) bad = true;
          }
          if (!bad) takeCloses(win, &fill, o, h, l, c, nout);
        }
        if (!bad) takeCloses(win, &fill, o, h, l, c, nout);
      }
    } else
      bad = true;
    http.end();
  }
  cli.stop();
  return opened && !bad && *nout >= 2;
}

bool pullTicker(const char *pair, float *last) {
  char url[96];
  snprintf(url, sizeof(url), "https://api.kraken.com/0/public/Ticker?pair=%s", pair);
  char body[1400];
  if (!httpGet(url, body, sizeof(body))) return false;
  if (strstr(body, "\"error\":[\"")) return false;
  return quoteField(body, "\"c\":", 0, last);
}

void noteMove(int i, int rng, const float *c, int n) {
  if (i < 0 || i >= 64 || n < 2 || rng < 0 || rng >= NRANGE) return;
  int bars = 60 / RANGE_MIN[rng];
  if (bars < 1) bars = 1;
  if (bars > n - 1) bars = n - 1;
  float start = c[n - 1 - bars];
  float last = c[n - 1];
  int8_t now = 0;
  if (start > 0.f && last > 0.f) {
    float pct = (last - start) / start * 100.f;
    if (pct <= -10.f) now = -1;
    else if (pct >= 10.f) now = 1;
  }
  if (now == 0) shockAck[i] = 0;
  shock[i] = now;
}

bool alertLine(char *out, int n) {
  out[0] = 0;
  int on = 0, seen = 0, crashes = 0, pumps = 0;
  char down[72] = "";
  char up[72] = "";
  for (int i = 0; i < coinCount() && i < 64; i++) {
    if (!coinOn(i)) continue;
    on++;
    if (shock[i] < 0) {
      seen++;
      crashes++;
    } else if (shock[i] > 0) {
      seen++;
      pumps++;
    }
    if (!shock[i] || shock[i] == shockAck[i]) continue;
    char *list = shock[i] < 0 ? down : up;
    if (list[0]) strlcat(list, " ", shock[i] < 0 ? sizeof(down) : sizeof(up));
    strlcat(list, coinName(i), shock[i] < 0 ? sizeof(down) : sizeof(up));
  }
  if (!down[0] && !up[0]) return false;
  if (on > 0 && seen == on && crashes == on) {
    strlcpy(out, "MARKET CRASH IN PROGRESS", n);
    return true;
  }
  if (on > 0 && seen == on && pumps == on) {
    strlcpy(out, "MARKET PUMP IN PROGRESS", n);
    return true;
  }
  if (down[0]) snprintf(out, n, "CRASH %s", down);
  if (up[0]) {
    char both[96];
    if (out[0]) snprintf(both, sizeof(both), "%s   PUMP %s", out, up);
    else snprintf(both, sizeof(both), "PUMP %s", up);
    strlcpy(out, both, n);
  }
  return out[0] != 0;
}

void clearShock() {
  for (int i = 0; i < 64; i++)
    if (shock[i]) shockAck[i] = shock[i];
}

void pullCoin(int i, int rng) {
  if (i < 0 || i >= coinCount()) return;
  char pair[16];
  coinPair(i, pair, sizeof(pair));
  if (!pair[0]) return;
  float last = 0;
  float o[MAX_G], h[MAX_G], l[MAX_G], c[MAX_G];
  int n = 0;
  bool tok = pullTicker(pair, &last);
  bool cok = tok && pullCandles(pair, rng, o, h, l, c, &n);
  if (cok) noteMove(i, rng, c, n);
  if (i != coinIx || rng != rangeIx) return;
  portENTER_CRITICAL(&coinMux);
  if (tok) {
    price = last;
    quoteOk = true;
  }
  if (cok) {
    memcpy(barO, o, sizeof(float) * (size_t)n);
    memcpy(barH, h, sizeof(float) * (size_t)n);
    memcpy(barL, l, sizeof(float) * (size_t)n);
    memcpy(barC, c, sizeof(float) * (size_t)n);
    nGraph = n;
    graphUp = c[n - 1] >= c[0];
  }
  portEXIT_CRITICAL(&coinMux);
  if (page == PG_FACE) faceDirty = true;
}

void netTask(void *) {
  uint32_t shownAt = 0;
  uint32_t wxAt = 0;
  uint32_t fngAt = 0;
  for (;;) {
    if (addCheckPend && !netPause) {
      if (WiFi.status() != WL_CONNECTED) {
        addCheckPend = 0;
        addCheckDone = 3;
      } else {
        char sym[10];
        strlcpy(sym, addCheck, sizeof(sym));
        addCheckPend = 0;
        char pair[16];
        snprintf(pair, sizeof(pair), "%sUSD", sym);
        float last = 0;
        bool ok = sym[0] && pullTicker(pair, &last);
        addCheckDone = ok ? 1 : 2;
      }
      continue;
    }
    if (otaKind && !netPause) {
      int kind = otaKind;
      otaKind = 0;
      otaBusy = true;
      if (kind == 1) otaCheckGithub();
      else if (kind == 2) otaFlashGithub();
      otaBusy = false;
      aboutDirty = true;
      continue;
    }
    if (netPause || otaBusy || WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(300));
      continue;
    }
    if (!havePlace) pullPlace();
    if (!wxOk || (uint32_t)(millis() - wxAt) > 900000UL) {
      pullWeather();
      wxAt = millis();
    }
    if ((!fngOk && (uint32_t)(millis() - fngAt) > 20000UL) ||
        (fngOk && (uint32_t)(millis() - fngAt) > 1800000UL)) {
      pullFear();
      fngAt = millis();
    }
    int hold = HOLD_SEC[holdIx];
    bool due = pullNow || shownAt == 0 || (uint32_t)(millis() - shownAt) >= (uint32_t)hold * 1000UL;
    if (due && page == PG_FACE) {
      if (!pullNow && shownAt != 0) coinIx = nextOn(coinIx);
      if (!coinOn(coinIx)) coinIx = nextOn(-1);
      pullNow = false;
      pullCoin(coinIx, rangeIx);
      shownAt = millis();
    }
    vTaskDelay(pdMS_TO_TICKS(400));
  }
}

void paintClock() {
  gfx->fillRect(8, 12, 248, 58, COL_BG);
  time_t now = time(nullptr);
  struct tm ti;
  gfx->setTextColor(COL_WHT, COL_BG);
  if (now < 1700000000L || !localtime_r(&now, &ti)) {
    gfx->setTextSize(3);
    gfx->setCursor(12, 28);
    gfx->print("--:--");
    return;
  }
  int hr = ti.tm_hour % 12;
  if (!hr) hr = 12;
  char b[12];
  snprintf(b, sizeof(b), "%d:%02d", hr, ti.tm_min);
  gfx->setTextSize(6);
  gfx->setCursor(10, 14);
  gfx->print(b);
  gfx->setTextSize(2);
  gfx->setCursor(10 + (int)strlen(b) * 36 + 6, 36);
  gfx->print(ti.tm_hour >= 12 ? "PM" : "AM");
  gfx->setTextSize(1);
  gfx->setTextColor(COL_MID, COL_BG);
  snprintf(b, sizeof(b), "%s  %s %d", WDAY[ti.tm_wday], MON[ti.tm_mon], ti.tm_mday);
  gfx->setCursor(12, 66);
  gfx->print(b);
}

void paintWeather() {
  gfx->fillRoundRect(268, 14, 112, 58, 6, COL_DIM);
  gfx->setTextSize(1);
  gfx->setTextColor(COL_MID, COL_DIM);
  gfx->setCursor(276, 18);
  gfx->print(place[0] ? place : "weather");
  gfx->setTextColor(COL_WHT, COL_DIM);
  gfx->setTextSize(3);
  gfx->setCursor(276, 32);
  if (wxOk) {
    char b[16];
    snprintf(b, sizeof(b), useC ? "%dC" : "%dF", (int)(wxC + (wxC >= 0 ? 0.5f : -0.5f)));
    gfx->print(b);
    gfx->setTextSize(1);
    gfx->setTextColor(COL_MID, COL_DIM);
    gfx->setCursor(276, 58);
    gfx->print(skyWord(wxCode));
  } else {
    gfx->print("--");
  }
}

int gy(float v, float mn, float span, int y0, int h) {
  int y = y0 + h - 6 - (int)((v - mn) / span * (h - 12));
  if (y < y0 + 2) y = y0 + 2;
  if (y > y0 + h - 3) y = y0 + h - 3;
  return y;
}

void paintFear() {
  if (!fngOk) return;
  uint16_t col = COL_MID;
  if (fngVal <= 44) col = COL_DN;
  else if (fngVal >= 56) col = COL_UP;
  gfx->setTextSize(2);
  gfx->setTextColor(col, COL_BG);
  gfx->setCursor(12, 122);
  char b[28];
  snprintf(b, sizeof(b), "%s  %d", fngName, fngVal);
  gfx->print(b);
}

void paintGraph() {
  const int x0 = 8, y0 = 146, w = 464, h = 114;
  gfx->fillRect(0, 90, PW, PH - 90, COL_BG);
  float o[MAX_G], hi[MAX_G], lo[MAX_G], c[MAX_G];
  int n = 0;
  bool up = true;
  float px = 0;
  bool ok = false;
  int look = lookIx;
  portENTER_CRITICAL(&coinMux);
  n = nGraph;
  if (n > MAX_G) n = MAX_G;
  memcpy(o, barO, sizeof(float) * (size_t)n);
  memcpy(hi, barH, sizeof(float) * (size_t)n);
  memcpy(lo, barL, sizeof(float) * (size_t)n);
  memcpy(c, barC, sizeof(float) * (size_t)n);
  up = graphUp;
  px = price;
  ok = quoteOk;
  portEXIT_CRITICAL(&coinMux);

  uint16_t col = up ? COL_UP : COL_DN;
  gfx->setTextSize(3);
  gfx->setTextColor(COL_WHT, COL_BG);
  gfx->setCursor(12, 96);
  const char *coinLabel = coinName(coinIx);
  gfx->print(coinLabel);
  char b[24];
  if (ok) fmtPx(b, sizeof(b), px);
  else strlcpy(b, WiFi.status() == WL_CONNECTED ? "..." : "join wifi", sizeof(b));
  gfx->setCursor(12 + (int)strlen(coinLabel) * 18 + 10, 96);
  gfx->print(b);
  if (ok && n >= 2 && c[0] > 0.f) {
    float ch = (c[n - 1] - c[0]) / c[0] * 100.f;
    snprintf(b, sizeof(b), "%+.1f%%", ch);
    gfx->setTextSize(2);
    gfx->setTextColor(col, COL_BG);
    gfx->setCursor(300, 102);
    gfx->print(b);
  }
  if (n < 2) return;

  float mn = c[0], mx = c[0];
  for (int i = 0; i < n; i++) {
    float a = (look == 2) ? lo[i] : c[i];
    float z = (look == 2) ? hi[i] : c[i];
    if (a < mn) mn = a;
    if (z > mx) mx = z;
  }
  float span = mx - mn;
  if (span < mx * 0.0001f) span = mx * 0.0001f;
  if (span < 0.0000001f) span = 1.f;

  if (look == 2) {
    int slot = w / n;
    if (slot < 3) slot = 3;
    int bw = slot - 2;
    if (bw < 2) bw = 2;
    if (bw > 10) bw = 10;
    for (int i = 0; i < n; i++) {
      int x = x0 + (i * (w - slot)) / (n > 1 ? n - 1 : 1);
      int yHi = gy(hi[i], mn, span, y0, h);
      int yLo = gy(lo[i], mn, span, y0, h);
      int yO = gy(o[i], mn, span, y0, h);
      int yC = gy(c[i], mn, span, y0, h);
      uint16_t cc = c[i] >= o[i] ? COL_UP : COL_DN;
      gfx->drawFastVLine(x + bw / 2, yHi, yLo - yHi + 1, cc);
      int top = yO < yC ? yO : yC;
      int bh = abs(yC - yO);
      if (bh < 1) bh = 1;
      gfx->fillRect(x, top, bw, bh, cc);
    }
    return;
  }

  if (look == 1) {
    int base = y0 + h - 2;
    int prevX = x0;
    int prevY = gy(c[0], mn, span, y0, h);
    for (int i = 1; i < n; i++) {
      int x = x0 + (i * (w - 1)) / (n - 1);
      int y = gy(c[i], mn, span, y0, h);
      int xA = prevX < x ? prevX : x;
      int xB = prevX < x ? x : prevX;
      for (int xx = xA; xx <= xB; xx++) {
        int yy = prevY;
        if (xB != xA) yy = prevY + (y - prevY) * (xx - prevX) / (x - prevX);
        if (yy > base) yy = base;
        gfx->drawFastVLine(xx, yy, base - yy, col);
      }
      prevX = x;
      prevY = y;
    }
    return;
  }

  int py = gy(c[0], mn, span, y0, h);
  int px0 = x0;
  for (int i = 1; i < n; i++) {
    int x = x0 + (i * (w - 1)) / (n - 1);
    int y = gy(c[i], mn, span, y0, h);
    gfx->drawLine(px0, py, x, y, col);
    gfx->drawLine(px0, py + 1, x, y + 1, col);
    px0 = x;
    py = y;
  }
}

void paintAlert() {
  char line[96];
  if (!alertLine(line, sizeof(line))) return;
  bool crash = strstr(line, "CRASH") != nullptr;
  gfx->fillRect(0, 246, PW, 26, crash ? COL_DN : COL_UP);
  gfx->setTextSize(1);
  gfx->setTextColor(COL_WHT, crash ? COL_DN : COL_UP);
  gfx->setCursor(8, 254);
  gfx->print(line);
  chip(392, 246, 80, 24, "CLEAR", false);
}

void drawFace() {
  page = PG_FACE;
  netPause = false;
  faceDirty = false;
  gfx->fillScreen(COL_BG);
  paintClock();
  paintWeather();
  chip(396, 18, 72, 28, "MENU", true);
  paintGraph();
  paintFear();
  paintAlert();
}

void drawMenu() {
  page = PG_MENU;
  gfx->fillScreen(COL_BG);
  chip(8, 14, 84, 22, "< BACK", false);
  chip(396, 14, 72, 22, "HOME", false);
  gfx->setTextColor(COL_HOT, COL_BG);
  gfx->setTextSize(2);
  centre("MENU", PW / 2, 16);
  chip(16, 56, 216, 48, "WIFI", false);
  chip(248, 56, 216, 48, "DIM", false);
  chip(16, 116, 216, 48, "LIGHT", false);
  chip(248, 116, 216, 48, "COINS", true);
  gfx->setTextSize(2);
  gfx->setTextColor(COL_WHT, COL_BG);
  centre(blWord(), PW / 2, 184);
  chip(16, 176, 80, 28, "F", useC == 0);
  chip(384, 176, 80, 28, "C", useC == 1);
  gfx->setTextSize(1);
  gfx->setTextColor(COL_MID, COL_BG);
  centre("DIM darker    LIGHT brighter", PW / 2, 214);
  chip(16, 230, 216, 28, "ABOUT", false);
  chip(248, 230, 216, 28, "FACTORY RESET", false);
}

void drawCoins() {
  page = PG_COINS;
  gfx->fillScreen(COL_BG);
  chip(8, 14, 84, 22, "< BACK", false);
  chip(396, 14, 72, 22, "HOME", false);
  gfx->setTextColor(COL_HOT, COL_BG);
  gfx->setTextSize(2);
  centre("COINS", PW / 2, 16);
  for (int i = 0; i < NHOLD; i++) chip(6 + i * 79, 44, 74, 24, HOLD_NAME[i], i == holdIx);
  for (int i = 0; i < NRANGE; i++) chip(8 + i * 118, 74, 112, 24, RANGE_NAME[i], i == rangeIx);
  chip(8, 104, 150, 24, "LINE", lookIx == 0);
  chip(166, 104, 150, 24, "FILL", lookIx == 1);
  chip(324, 104, 150, 24, "CANDLE", lookIx == 2);
  int n = coinCount();
  int pages = (n + COIN_PAGE - 1) / COIN_PAGE;
  if (pages < 1) pages = 1;
  if (coinPage >= pages) coinPage = pages - 1;
  if (coinPage < 0) coinPage = 0;
  int page0 = coinPage * COIN_PAGE;
  for (int i = page0; i < n && i < page0 + COIN_PAGE; i++) {
    int k = i - page0;
    int col = k % 4;
    int row = k / 4;
    chip(8 + col * 118, 136 + row * 22, 112, 20, coinName(i), coinOn(i));
  }
  chip(8, 242, 56, 24, "<", false);
  chip(72, 242, 150, 24, "ADD", true);
  chip(416, 242, 56, 24, ">", false);
  char pg[12];
  snprintf(pg, sizeof(pg), "%d/%d", coinPage + 1, pages);
  gfx->setTextSize(1);
  gfx->setTextColor(COL_MID, COL_BG);
  centre(pg, 312, 250);
}

void drawWifiField(int focus, const char *raw, const char *empty, int y) {
  bool on = wifiFocus == focus;
  gfx->fillRoundRect(46, y, 428, 20, 3, on ? COL_HOT : COL_DIM);
  gfx->setTextColor(on ? COL_BG : COL_TXT, on ? COL_HOT : COL_DIM);
  gfx->setTextSize(1);
  gfx->setCursor(52, y + 6);
  gfx->print(raw[0] ? raw : empty);
}

void drawKey(int x, int y, int w, int h, const char *t) {
  gfx->fillRoundRect(x, y, w, h, 3, COL_DIM);
  gfx->setTextColor(COL_TXT, COL_DIM);
  gfx->setTextSize(1);
  centre(t, x + w / 2, y + h / 2 - 4);
}

void drawRow(const char *s, int y) {
  int n = (int)strlen(s);
  for (int i = 0; i < n; i++) {
    char t[2] = {s[i], 0};
    drawKey(i * KW + 1, y, KW - 2, 20, t);
  }
}

void drawWifi() {
  if (wifiScanBusy) return;
  if (page != PG_WIFI) settleTwice();
  page = PG_WIFI;
  netPause = true;
  gfx->fillScreen(COL_BG);
  chip(5, 5, 84, 20, "< BACK", false);
  chip(300, 5, 72, 20, "HOME", false);
  gfx->setTextColor(COL_HOT, COL_BG);
  gfx->setTextSize(1);
  centre("JOIN WIFI", PW / 2, 9);
  chip(391, 5, 84, 20, "SCAN", wifiScanBusy);
  chip(4, 30, 32, 22, "<", false);
  chip(444, 30, 32, 22, ">", false);
  for (int i = 0; i < 2; i++) {
    int idx = wifiScanTop + i;
    if (idx >= nWifiScan) break;
    char shownName[18];
    strlcpy(shownName, wifiScan[idx], sizeof(shownName));
    chip(40 + i * 200, 30, 196, 22, shownName, !strcmp(wifiScan[idx], wifiSsid));
  }
  if (wifiMsg[0] && nWifiScan == 0) {
    gfx->setTextColor(COL_HOT, COL_BG);
    gfx->setTextSize(1);
    centre(wifiMsg, PW / 2, 36);
  }
  gfx->setTextColor(COL_MID, COL_BG);
  gfx->setTextSize(1);
  gfx->setCursor(4, 60);
  gfx->print("SSID");
  drawWifiField(0, wifiSsid, "tap net or type", 56);
  gfx->setTextColor(COL_MID, COL_BG);
  gfx->setCursor(4, 84);
  gfx->print("PASS");
  drawWifiField(1, wifiPass, "type password", 80);
  const char *r0 = "1234567890";
  const char *r1 = wifiSym ? "!@#$%^&*()" : (wifiShift ? "QWERTYUIOP" : "qwertyuiop");
  const char *r2 = wifiSym ? "-_=+[]{};'" : (wifiShift ? "ASDFGHJKL" : "asdfghjkl");
  const char *r3 = wifiSym ? ",.<>/?\\|~`" : (wifiShift ? "ZXCVBNM.@-" : "zxcvbnm.@-");
  drawRow(r0, 106);
  drawRow(r1, 128);
  drawRow(r2, 150);
  drawRow(r3, 172);
  drawKey(432, 150, 46, 20, "DEL");
  chip(4, 196, 72, 22, wifiShift ? "ABC" : "abc", wifiShift);
  chip(80, 196, 240, 22, "SPACE", false);
  chip(324, 196, 72, 22, wifiSym ? "ABC" : "!#", wifiSym);
  chip(4, 222, 154, 28, "SAVE", true);
  chip(162, 222, 154, 28, "RESET WIFI", false);
  chip(320, 222, 156, 28, "FACTORY", false);
}

void startWifiScan() {
  nWifiScan = 0;
  wifiScanTop = 0;
  wifiScanBusy = false;
  strlcpy(wifiMsg, "scanning", sizeof(wifiMsg));
  drawWifi();
  wifiScanBusy = true;
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  WiFi.scanDelete();
  WiFi.scanNetworks(true, false);
}

void openWifi() {
  wifiFocus = wifiSsid[0] ? 1 : 0;
  wifiMsg[0] = 0;
  netPause = true;
  startWifiScan();
  settleTwice();
}

void wifiAppend(char c) {
  char *d = wifiFocus ? wifiPass : wifiSsid;
  int n = (int)strlen(d);
  if (n < 62) {
    d[n] = c;
    d[n + 1] = 0;
  }
}

void wifiDel() {
  char *d = wifiFocus ? wifiPass : wifiSsid;
  int n = (int)strlen(d);
  if (n) d[n - 1] = 0;
}

bool hitRow(int x, int y, const char *s, int y0) {
  if (y < y0 || y >= y0 + 20) return false;
  int i = x / KW;
  int n = (int)strlen(s);
  if (i < 0 || i >= n) return false;
  wifiAppend(s[i]);
  if (wifiShift && s[i] >= 'A' && s[i] <= 'Z') wifiShift = false;
  return true;
}

void pollWifiScan() {
  if (!wifiScanBusy) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  wifiScanBusy = false;
  if (n < 0) n = 0;
  nWifiScan = 0;
  for (int i = 0; i < n && nWifiScan < 16; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;
    strlcpy(wifiScan[nWifiScan], s.c_str(), 33);
    nWifiScan++;
  }
  WiFi.scanDelete();
  wifiScanTop = 0;
  if (nWifiScan) wifiMsg[0] = 0;
  else strlcpy(wifiMsg, "none found  type name", sizeof(wifiMsg));
  if (page == PG_WIFI) {
    settleTwice();
    drawWifi();
  }
}

void drawAdd() {
  page = PG_ADD;
  netPause = false;
  gfx->fillScreen(COL_BG);
  chip(5, 5, 84, 20, "< BACK", false);
  chip(300, 5, 72, 20, "HOME", false);
  gfx->setTextColor(COL_HOT, COL_BG);
  gfx->setTextSize(1);
  centre("ADD COIN", PW / 2, 9);
  gfx->fillRoundRect(46, 32, 388, 20, 3, COL_DIM);
  gfx->setTextColor(COL_TXT, COL_DIM);
  gfx->setTextSize(1);
  gfx->setCursor(52, 38);
  gfx->print(addBuf[0] ? addBuf : "TICKER");
  if (addMsg[0]) {
    gfx->setTextColor(COL_HOT, COL_BG);
    centre(addMsg, PW / 2, 58);
  }
  drawRow("1234567890", 78);
  drawRow("QWERTYUIOP", 100);
  drawRow("ASDFGHJKL", 122);
  drawRow("ZXCVBNM", 144);
  drawKey(336, 144, 70, 20, "DEL");
  drawKey(410, 144, 66, 20, "CLEAR");
  gfx->setTextColor(COL_MID, COL_BG);
  gfx->setTextSize(1);
  centre("up to 10    USD on Kraken", PW / 2, 176);
  chip(8, 198, 220, 28, "SAVE", true);
  chip(248, 198, 220, 28, "REMOVE", false);
  if (nExtra == 0) {
    gfx->setTextColor(COL_MID, COL_BG);
    gfx->setTextSize(1);
    centre("none added yet", PW / 2, 240);
  } else {
    for (int i = 0; i < nExtra; i++) {
      int col = i % 5;
      int row = i / 5;
      bool on = addBuf[0] && !strcmp(addBuf, extraSym[i]);
      chip(6 + col * 94, 230 + row * 20, 90, 18, extraSym[i], on);
    }
  }
}

bool addHitRow(int x, int y, const char *s, int y0) {
  if (addBusy) return false;
  if (y < y0 || y >= y0 + 20) return false;
  int i = x / KW;
  int n = (int)strlen(s);
  if (i < 0 || i >= n) return false;
  char c = s[i];
  int len = (int)strlen(addBuf);
  if (len < 8 && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
    addBuf[len] = c;
    addBuf[len + 1] = 0;
    addMsg[0] = 0;
  }
  return true;
}

void addSave() {
  if (addBusy) return;
  if (!addBuf[0]) {
    strlcpy(addMsg, "type the ticker", sizeof(addMsg));
    drawAdd();
    return;
  }
  if (!strcmp(addBuf, "XBT")) strlcpy(addBuf, "BTC", sizeof(addBuf));
  else if (!strcmp(addBuf, "XDG")) strlcpy(addBuf, "DOGE", sizeof(addBuf));
  int have = findCoin(addBuf);
  if (have >= 0) {
    setCoin(have, true);
    coinIx = have;
    coinPage = have / COIN_PAGE;
    saveCoins();
    pullNow = true;
    drawCoins();
    return;
  }
  if (nExtra >= MAX_EXTRA) {
    strlcpy(addMsg, "10 is the limit", sizeof(addMsg));
    drawAdd();
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    strlcpy(addMsg, "join wifi first", sizeof(addMsg));
    drawAdd();
    return;
  }
  strlcpy(addCheck, addBuf, sizeof(addCheck));
  addCheckDone = 0;
  addBusy = true;
  addCheckPend = 1;
  strlcpy(addMsg, "checking", sizeof(addMsg));
  drawAdd();
}

void takeAddCheck() {
  if (!addCheckDone) return;
  int result = addCheckDone;
  addCheckDone = 0;
  if (!addBusy || page != PG_ADD) {
    addBusy = false;
    return;
  }
  addBusy = false;
  if (result == 1) {
    int have = findCoin(addCheck);
    if (have < 0 && nExtra < MAX_EXTRA) {
      strlcpy(extraSym[nExtra], addCheck, sizeof(extraSym[0]));
      have = NCOIN + nExtra;
      nExtra++;
    }
    if (have < 0) {
      strlcpy(addMsg, "10 is the limit", sizeof(addMsg));
      drawAdd();
      return;
    }
    setCoin(have, true);
    coinIx = have;
    coinPage = have / COIN_PAGE;
    addBuf[0] = 0;
    addMsg[0] = 0;
    saveCoins();
    pullNow = true;
    drawCoins();
    return;
  }
  strlcpy(addMsg, result == 3 ? "join wifi first" : "not on the exchange", sizeof(addMsg));
  drawAdd();
}

void addRemove() {
  if (addBusy) return;
  int ix = findCoin(addBuf);
  if (ix >= 0 && ix < NCOIN) {
    strlcpy(addMsg, "that one stays", sizeof(addMsg));
    drawAdd();
    return;
  }
  if (ix < 0) {
    strlcpy(addMsg, "type one you added", sizeof(addMsg));
    drawAdd();
    return;
  }
  int e = ix - NCOIN;
  int last = coinCount() - 1;
  for (int i = ix; i < last; i++) setCoin(i, coinOn(i + 1));
  setCoin(last, false);
  for (int i = e; i < nExtra - 1; i++) strlcpy(extraSym[i], extraSym[i + 1], sizeof(extraSym[0]));
  nExtra--;
  extraSym[nExtra][0] = 0;
  if (coinIx > ix) coinIx--;
  else if (coinIx == ix) coinIx = nextOn(-1);
  if (coinIx < 0 || coinIx >= coinCount()) coinIx = 0;
  if (!coinOn(coinIx)) coinIx = nextOn(-1);
  addBuf[0] = 0;
  addMsg[0] = 0;
  saveCoins();
  pullNow = true;
  drawCoins();
}

void trimWord(char *s) {
  if (!s) return;
  char *a = s;
  while (*a && isspace((unsigned char)*a)) a++;
  char *e = a + strlen(a);
  while (e > a && isspace((unsigned char)e[-1])) e--;
  *e = 0;
  if (a != s) memmove(s, a, (size_t)(e - a) + 1);
  char *nl = strpbrk(s, "\r\n");
  if (nl) *nl = 0;
}

int verPack(const char *s) {
  if (!s || !s[0]) return 0;
  int a = 0, b = 0;
  while (*s && !isdigit((unsigned char)*s)) s++;
  while (*s && isdigit((unsigned char)*s)) a = a * 10 + (*s++ - '0');
  if (*s == '.') s++;
  while (*s && isdigit((unsigned char)*s)) b = b * 10 + (*s++ - '0');
  return a * 100 + b;
}

void otaNote(const char *s) { strlcpy(otaMsg, s ? s : "", sizeof(otaMsg)); }

void paintAboutMsg() {
  if (page != PG_ABOUT || !gfx) return;
  gfx->fillRect(8, 190, 464, 76, COL_BG);
  gfx->setTextSize(1);
  gfx->setTextColor(COL_MID, COL_BG);
  centre(otaMsg[0] ? otaMsg : "checks GitHub for a newer copy", PW / 2, 198);
  if (otaPct >= 0) {
    gfx->drawRect(40, 220, 400, 16, COL_DIM);
    int w = (400 * constrain(otaPct, 0, 100)) / 100;
    if (w > 0) gfx->fillRect(40, 220, w, 16, COL_HOT);
  }
  gfx->setTextColor(COL_MID, COL_BG);
  centre("github.com/stefi01/coin-desk-4-3-inch", PW / 2, 248);
}

void drawAbout() {
  page = PG_ABOUT;
  netPause = false;
  aboutDirty = false;
  gfx->fillScreen(COL_BG);
  chip(8, 14, 84, 22, "< BACK", false);
  chip(396, 14, 72, 22, "HOME", false);
  gfx->setTextColor(COL_HOT, COL_BG);
  gfx->setTextSize(2);
  centre("ABOUT", PW / 2, 16);
  gfx->setTextSize(2);
  gfx->setTextColor(COL_WHT, COL_BG);
  char ver[24];
  snprintf(ver, sizeof(ver), "version  %s", CDESK_VER);
  centre(ver, PW / 2, 56);
  chip(90, 96, 300, 36, "CHECK FOR UPDATES", false);
  chip(90, 144, 300, 36, "INSTALL", otaNewer);
  paintAboutMsg();
}

void otaCheckGithub() {
  otaNewer = false;
  otaLatest[0] = 0;
  otaPct = -1;
  if (WiFi.status() != WL_CONNECTED) {
    otaNote("join wifi first");
    return;
  }
  char url[180];
  snprintf(url, sizeof(url), "https://raw.githubusercontent.com/%s/%s/main/ota/version.txt", CDESK_GH_USER,
           CDESK_GH_REPO);
  char body[64];
  if (!httpGet(url, body, sizeof(body))) {
    otaNote("could not reach github");
    return;
  }
  trimWord(body);
  if (!body[0] || strlen(body) > 10) {
    otaNote("bad version file");
    return;
  }
  strlcpy(otaLatest, body, sizeof(otaLatest));
  if (verPack(otaLatest) > verPack(CDESK_VER)) {
    otaNewer = true;
    snprintf(otaMsg, sizeof(otaMsg), "version  %s  tap INSTALL", otaLatest);
  } else
    otaNote("newest copy is already on this desk");
}

void otaFlashGithub() {
  if (WiFi.status() != WL_CONNECTED) {
    otaNote("join wifi first");
    return;
  }
  if (!otaNewer) {
    otaNote("check for updates first");
    return;
  }
  if (!esp_ota_get_next_update_partition(NULL)) {
    otaNote("no update slot");
    return;
  }
  otaNote("downloading  do not unplug");
  otaPct = 0;
  aboutDirty = true;
  char url[180];
  snprintf(url, sizeof(url), "https://raw.githubusercontent.com/%s/%s/main/ota/%s", CDESK_GH_USER, CDESK_GH_REPO,
           CDESK_GH_BIN);
  WiFiClientSecure cli;
  cli.setInsecure();
  HTTPClient http;
  noteHttp(http);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  http.setTimeout(180000);
  if (!http.begin(cli, url)) {
    otaNote("download fail");
    return;
  }
  int code = http.GET();
  int len = http.getSize();
  if (code != 200 || len < 100000) {
    http.end();
    otaNote(code != 200 ? "download fail" : "file too small");
    return;
  }
  if (!Update.begin((size_t)len)) {
    http.end();
    otaNote("flash begin fail");
    return;
  }
  WiFiClient *stream = http.getStreamPtr();
  static uint8_t buf[1024];
  size_t got = 0;
  int shown = -1;
  while (got < (size_t)len) {
    int n = stream->readBytes(buf, sizeof(buf));
    if (n <= 0) {
      if (!http.connected()) break;
      delay(2);
      continue;
    }
    if (Update.write(buf, (size_t)n) != (size_t)n) {
      Update.abort();
      http.end();
      otaNote("flash write fail");
      return;
    }
    got += (size_t)n;
    otaPct = (int)((got * 100UL) / (size_t)len);
    if (otaPct != shown) {
      shown = otaPct;
      aboutDirty = true;
    }
  }
  http.end();
  if (got != (size_t)len || !Update.end(true)) {
    otaNote("download fail");
    return;
  }
  otaPct = 100;
  otaNote("done  rebooting");
  aboutDirty = true;
  delay(800);
  ESP.restart();
}

void askOta(int kind) {
  if (otaBusy || otaKind) return;
  otaPct = kind == 2 ? 0 : -1;
  otaNote(kind == 1 ? "checking github" : "starting update");
  otaKind = kind;
  aboutDirty = true;
}

void saveBl() {
  prefs.begin("cdesk", false);
  prefs.putInt("bl", blLevel);
  prefs.putInt("unit", useC);
  prefs.end();
}

void saveCoins() {
  char xtra[140];
  packExtras(xtra, sizeof(xtra));
  prefs.begin("cdesk", false);
  prefs.putUInt("mask", (uint32_t)coinMask);
  prefs.putUInt("mask2", (uint32_t)(coinMask >> 32));
  prefs.putString("xtra", xtra);
  prefs.putInt("hold", holdIx);
  prefs.putInt("hsec", HOLD_SEC[holdIx]);
  prefs.putInt("rng", rangeIx);
  prefs.putInt("look", lookIx);
  prefs.putInt("who", coinIx);
  prefs.end();
}

void loadPrefs() {
  prefs.begin("cdesk", true);
  strlcpy(wifiSsid, prefs.getString("ssid", "").c_str(), sizeof(wifiSsid));
  strlcpy(wifiPass, prefs.getString("pass", "").c_str(), sizeof(wifiPass));
  char xtra[140];
  strlcpy(xtra, prefs.getString("xtra", "").c_str(), sizeof(xtra));
  coinMask = prefs.getUInt("mask", 0x3);
  coinMask |= (uint64_t)prefs.getUInt("mask2", 0) << 32;
  holdIx = 3;
  if (prefs.isKey("hsec")) {
    int sec = prefs.getInt("hsec", 30);
    for (int i = 0; i < NHOLD; i++) if (HOLD_SEC[i] == sec) holdIx = i;
  } else if (prefs.isKey("hold")) {
    int old = prefs.getInt("hold", 1);
    static const int oldSec[] = {15, 30, 60, 300};
    int sec = (old >= 0 && old < 4) ? oldSec[old] : 30;
    for (int i = 0; i < NHOLD; i++) if (HOLD_SEC[i] == sec) holdIx = i;
  }
  rangeIx = prefs.getInt("rng", 2);
  lookIx = prefs.getInt("look", 0);
  coinIx = prefs.getInt("who", 0);
  blLevel = prefs.getInt("bl", 2);
  useC = prefs.getInt("unit", 0);
  prefs.end();
  loadExtras(xtra);
  if (coinMask == 0) coinMask = 0x3;
  if (holdIx < 0 || holdIx >= NHOLD) holdIx = 3;
  if (rangeIx < 0 || rangeIx >= NRANGE) rangeIx = 2;
  if (lookIx < 0 || lookIx > 2) lookIx = 0;
  if (coinIx < 0 || coinIx >= coinCount()) coinIx = 0;
  if (!coinOn(coinIx)) coinIx = nextOn(-1);
  if (blLevel < 0 || blLevel > 2) blLevel = 2;
  if (useC != 0 && useC != 1) useC = 0;
}

void saveWifi() {
  prefs.begin("cdesk", false);
  prefs.putString("ssid", wifiSsid);
  prefs.putString("pass", wifiPass);
  prefs.end();
}

void clearWifi() {
  wifiSsid[0] = 0;
  wifiPass[0] = 0;
  prefs.begin("cdesk", false);
  prefs.putString("ssid", "");
  prefs.putString("pass", "");
  prefs.end();
}

void factoryReset() {
  prefs.begin("cdesk", false);
  prefs.clear();
  prefs.end();
}

int readTouch(int *xs, int *ys, int maxN) {
  if (maxN < 1 || !ts.touched()) return 0;
  TS_Point a = ts.getPoint();
  delay(4);
  if (!ts.touched()) return 0;
  TS_Point b = ts.getPoint();
  if (abs(a.x - b.x) > 20 || abs(a.y - b.y) > 20) return 0;
  int px = map(((int)a.x + (int)b.x) / 2, 3800, 170, 0, PW - 1);
  int py = map(((int)a.y + (int)b.y) / 2, 250, 3800, 0, PH - 1);
  px = PW - 1 - px;
  py = PH - 1 - py;
  xs[0] = constrain(px, 0, PW - 1);
  ys[0] = constrain(py, 0, PH - 1);
  return 1;
}

void goHome() {
  if (page == PG_COINS) saveCoins();
  pullNow = true;
  drawFace();
}

void onTap(int x, int y) {
  if (page == PG_FACE) {
    if (hit(x, y, 392, 246, 472, 270)) {
      char line[96];
      if (alertLine(line, sizeof(line))) {
        clearShock();
        drawFace();
        return;
      }
    }
    if (hit(x, y, 396, 18, 468, 46)) drawMenu();
    return;
  }
  if (page == PG_MENU) {
    if (hit(x, y, 8, 14, 92, 36) || hit(x, y, 396, 14, 468, 36)) {
      goHome();
      return;
    }
    if (hit(x, y, 16, 56, 232, 104)) {
      openWifi();
      return;
    }
    if (hit(x, y, 248, 56, 464, 104)) {
      if (blLevel > 0) blLevel--;
      applyBl();
      saveBl();
      drawMenu();
      return;
    }
    if (hit(x, y, 16, 116, 232, 164)) {
      if (blLevel < 2) blLevel++;
      applyBl();
      saveBl();
      drawMenu();
      return;
    }
    if (hit(x, y, 248, 116, 464, 164)) {
      drawCoins();
      return;
    }
    if (hit(x, y, 16, 176, 96, 204) && useC != 0) {
      if (wxOk) wxC = wxC * 9.f / 5.f + 32.f;
      useC = 0;
      saveBl();
      drawMenu();
      return;
    }
    if (hit(x, y, 384, 176, 464, 204) && useC != 1) {
      if (wxOk) wxC = (wxC - 32.f) * 5.f / 9.f;
      useC = 1;
      saveBl();
      drawMenu();
      return;
    }
    if (hit(x, y, 16, 230, 232, 258)) {
      drawAbout();
      return;
    }
    if (hit(x, y, 248, 230, 464, 258)) {
      factoryReset();
      delay(200);
      ESP.restart();
      return;
    }
    return;
  }
  if (page == PG_COINS) {
    if (hit(x, y, 396, 14, 468, 36)) {
      goHome();
      return;
    }
    if (hit(x, y, 8, 14, 92, 36)) {
      saveCoins();
      pullNow = true;
      drawMenu();
      return;
    }
    if (y >= 44 && y <= 68) {
      int i = (x - 6) / 79;
      int left = 6 + i * 79;
      if (i >= 0 && i < NHOLD && x >= left && x < left + 74) {
        holdIx = i;
        saveCoins();
        drawCoins();
      }
      return;
    }
    if (y >= 74 && y <= 98) {
      int i = (x - 8) / 118;
      if (i >= 0 && i < NRANGE) {
        rangeIx = i;
        saveCoins();
        pullNow = true;
        drawCoins();
      }
      return;
    }
    if (y >= 104 && y <= 128) {
      int i = (x - 8) / 158;
      if (i >= 0 && i < 3 && i != lookIx) {
        lookIx = i;
        saveCoins();
        drawCoins();
      }
      return;
    }
    if (hit(x, y, 8, 242, 64, 266) && coinPage > 0) {
      coinPage--;
      drawCoins();
      return;
    }
    if (hit(x, y, 72, 242, 222, 266)) {
      addBusy = false;
      addBuf[0] = 0;
      addMsg[0] = 0;
      drawAdd();
      return;
    }
    if (hit(x, y, 416, 242, 472, 266)) {
      int pages = (coinCount() + COIN_PAGE - 1) / COIN_PAGE;
      if (pages < 1) pages = 1;
      if (coinPage + 1 < pages) {
        coinPage++;
        drawCoins();
      }
      return;
    }
    if (y >= 136 && y < 224) {
      int row = (y - 136) / 22;
      int col = (x - 8) / 118;
      int i = coinPage * COIN_PAGE + row * 4 + col;
      if (col >= 0 && col < 4 && row >= 0 && row < 4 && i >= 0 && i < coinCount()) {
        uint64_t bit = 1ULL << i;
        if (coinOn(i)) {
          if (coinMask & ~bit) setCoin(i, false);
        } else
          setCoin(i, true);
        if (!coinOn(coinIx)) coinIx = nextOn(-1);
        saveCoins();
        pullNow = true;
        drawCoins();
      }
    }
    return;
  }
  if (page == PG_ADD) {
    if (hit(x, y, 300, 5, 372, 25)) {
      addBusy = false;
      goHome();
      return;
    }
    if (hit(x, y, 5, 5, 89, 25)) {
      addBusy = false;
      drawCoins();
      return;
    }
    if (hit(x, y, 8, 198, 228, 226)) {
      addSave();
      return;
    }
    if (hit(x, y, 248, 198, 468, 226)) {
      addRemove();
      return;
    }
    if (y >= 230 && y < 270 && nExtra > 0) {
      int col = (x - 6) / 94;
      int row = (y - 230) / 20;
      int i = row * 5 + col;
      int left = 6 + col * 94;
      int top = 230 + row * 20;
      if (!addBusy && col >= 0 && col < 5 && row >= 0 && row < 2 && i >= 0 && i < nExtra &&
          x >= left && x < left + 90 && y >= top && y < top + 18) {
        strlcpy(addBuf, extraSym[i], sizeof(addBuf));
        addMsg[0] = 0;
        drawAdd();
      }
      return;
    }
    if (hit(x, y, 410, 144, 476, 164)) {
      if (addBusy) return;
      addBuf[0] = 0;
      addMsg[0] = 0;
      drawAdd();
      return;
    }
    if (hit(x, y, 336, 144, 406, 164)) {
      if (addBusy) return;
      int n = (int)strlen(addBuf);
      if (n) addBuf[n - 1] = 0;
      addMsg[0] = 0;
      drawAdd();
      return;
    }
    if (addHitRow(x, y, "1234567890", 78) || addHitRow(x, y, "QWERTYUIOP", 100) ||
        addHitRow(x, y, "ASDFGHJKL", 122) || addHitRow(x, y, "ZXCVBNM", 144))
      drawAdd();
    return;
  }
  if (page == PG_ABOUT) {
    if (hit(x, y, 396, 14, 468, 36)) {
      goHome();
      return;
    }
    if (hit(x, y, 8, 14, 92, 36)) {
      drawMenu();
      return;
    }
    if (hit(x, y, 90, 96, 390, 132)) {
      askOta(1);
      return;
    }
    if (hit(x, y, 90, 144, 390, 180)) {
      askOta(2);
      return;
    }
    return;
  }
  if (page != PG_WIFI) return;
  if (hit(x, y, 300, 5, 372, 25)) {
    goHome();
    return;
  }
  if (hit(x, y, 5, 5, 89, 25)) {
    drawMenu();
    return;
  }
  if (hit(x, y, 391, 5, 475, 25)) {
    startWifiScan();
    settleTwice();
    return;
  }
  if (hit(x, y, 4, 30, 36, 52) && wifiScanTop > 0) {
    wifiScanTop -= 2;
    if (wifiScanTop < 0) wifiScanTop = 0;
    drawWifi();
    return;
  }
  if (hit(x, y, 444, 30, 476, 52) && wifiScanTop + 2 < nWifiScan) {
    wifiScanTop += 2;
    drawWifi();
    return;
  }
  for (int i = 0; i < 2; i++) {
    int idx = wifiScanTop + i;
    if (idx >= nWifiScan) break;
    if (hit(x, y, 40 + i * 200, 30, 235 + i * 200, 52)) {
      strlcpy(wifiSsid, wifiScan[idx], sizeof(wifiSsid));
      wifiFocus = 1;
      drawWifi();
      return;
    }
  }
  if (hit(x, y, 46, 56, 474, 76)) {
    wifiFocus = 0;
    drawWifi();
    return;
  }
  if (hit(x, y, 46, 80, 474, 100)) {
    wifiFocus = 1;
    drawWifi();
    return;
  }
  if (hit(x, y, 4, 222, 158, 250)) {
    if (!wifiSsid[0]) {
      strlcpy(wifiMsg, "need wifi name", sizeof(wifiMsg));
      drawWifi();
      return;
    }
    saveWifi();
    gfx->fillScreen(COL_BG);
    gfx->setTextColor(COL_HOT, COL_BG);
    gfx->setTextSize(1);
    centre("saved", PW / 2, 120);
    delay(400);
    ESP.restart();
    return;
  }
  if (hit(x, y, 162, 222, 316, 250)) {
    clearWifi();
    strlcpy(wifiMsg, "wifi cleared", sizeof(wifiMsg));
    drawWifi();
    return;
  }
  if (hit(x, y, 320, 222, 476, 250)) {
    factoryReset();
    delay(200);
    ESP.restart();
    return;
  }
  if (hit(x, y, 4, 196, 76, 218)) {
    wifiShift = !wifiShift;
    wifiSym = false;
    drawWifi();
    return;
  }
  if (hit(x, y, 80, 196, 320, 218)) {
    wifiAppend(' ');
    drawWifi();
    return;
  }
  if (hit(x, y, 324, 196, 396, 218)) {
    wifiSym = !wifiSym;
    drawWifi();
    return;
  }
  if (hit(x, y, 432, 150, 478, 170)) {
    wifiDel();
    drawWifi();
    return;
  }
  const char *r0 = "1234567890";
  const char *r1 = wifiSym ? "!@#$%^&*()" : (wifiShift ? "QWERTYUIOP" : "qwertyuiop");
  const char *r2 = wifiSym ? "-_=+[]{};'" : (wifiShift ? "ASDFGHJKL" : "asdfghjkl");
  const char *r3 = wifiSym ? ",.<>/?\\|~`" : (wifiShift ? "ZXCVBNM.@-" : "zxcvbnm.@-");
  if (hitRow(x, y, r0, 106) || hitRow(x, y, r1, 128) || hitRow(x, y, r2, 150) || hitRow(x, y, r3, 172))
    drawWifi();
}

void settleTwice() {
  if (!rgbBus) return;
  rgbBus->restartPanel();
  rgbBus->restartPanel();
}

void connectWifi() {
  if (!wifiSsid[0]) {
    openWifi();
    return;
  }
  gfx->fillScreen(COL_BG);
  gfx->setTextColor(COL_HOT, COL_BG);
  gfx->setTextSize(1);
  centre("linking", PW / 2, 120);
  centre(wifiSsid, PW / 2, 142);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(wifiSsid, wifiPass);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(50);
  if (WiFi.status() == WL_CONNECTED)
    configTzTime("PST8PDT,M3.2.0,M11.1.0", "pool.ntp.org", "time.nist.gov");
  settleTwice();
  drawFace();
}

void setup() {
  cols();
  setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
  tzset();
  Serial.begin(115200);
  applyBl();
  SPI.begin(TOUCH_SCK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
  ts.begin();
  ts.setRotation(0);
  rgbBus = new Arduino_ESP32RGBPanel(
      PIN_DE, PIN_VSYNC, PIN_HSYNC, PIN_PCLK,
      45, 48, 47, 21, 14,
      5, 6, 7, 15, 16, 4,
      8, 3, 46, 9, 1,
      0, 8, 4, 43,
      0, 8, 4, 12,
      1, 9000000, false, 0, 0, 272 * 20);
  panel = new Arduino_RGB_Display(PW, PH, rgbBus, 2, true);
  if (!panel->begin()) {
    Serial.println("gfx begin failed");
    return;
  }
  gfx = panel;
  gfx->setTextWrap(false);
  gfx->fillScreen(COL_BG);
  applyBl();
  loadPrefs();
  applyBl();
  lastTouch = millis();
  xTaskCreatePinnedToCore(netTask, "coins", 40960, nullptr, 1, nullptr, 0);
  connectWifi();
  applyBl();
}

void loop() {
  if (!gfx) return;
  pollWifiScan();
  takeAddCheck();
  if (page == PG_ABOUT && aboutDirty) {
    static uint32_t aboutAt = 0;
    if ((uint32_t)(millis() - aboutAt) > 400UL) {
      aboutAt = millis();
      aboutDirty = false;
      paintAboutMsg();
    }
  }
  int xs[1], ys[1];
  int nTouch = readTouch(xs, ys, 1);
  if (nTouch == 1) {
    if (!fingerDown && millis() - lastTouch > 180UL) {
      fingerDown = true;
      lastTouch = millis();
      onTap(xs[0], ys[0]);
    }
  } else
    fingerDown = false;
  if (page == PG_FACE && faceDirty) {
    faceDirty = false;
    paintWeather();
    paintGraph();
    paintFear();
    paintAlert();
  }
  if (page == PG_FACE) {
    static int shownMin = -1;
    time_t now = time(nullptr);
    struct tm ti;
    if (now > 1700000000L && localtime_r(&now, &ti) && ti.tm_min != shownMin) {
      shownMin = ti.tm_min;
      paintClock();
    }
  }
  delay(8);
}
