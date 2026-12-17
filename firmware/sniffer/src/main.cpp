// CAN BLE Module (EE-A-0010-A, board rev A): listen-only CAN sniffer.
// Finds the bus bitrate by itself and shows every frame three ways:
//   USB-C serial  candump -L lines: (seconds.micros) can0 123#DEADBEEF   (8 hex digits = extended ID, #R = remote)
//   Wi-Fi         open access point CAN-BLE-xxxx, page at http://192.168.4.1: one row per ID, changed bytes lit
//   Bluetooth LE  CAN-BLE-xxxx, Nordic UART service: the same candump lines (nRF Connect, Serial Bluetooth Terminal)
// Lines starting with '#' are status; '# dropped N (total T)' each second frames were lost by the controller,
// '# usb skipped N' / '# ble skipped N' when that link could not keep up (the others still have those frames).
// Never transmits: the TWAI controller is listen-only (no ACK, no error frames) and the SN65HVD230 is held
// in standby (receive only) by STBY high. The network is open on purpose: anyone in range can read the bus.
// LED: slow blink = searching bitrate, on = locked, flicker = frames. One beep when it locks.
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <NimBLEDevice.h>
#include <freertos/stream_buffer.h>
#include "driver/twai.h"
#include "esp_mac.h"

static const gpio_num_t PIN_CAN_TX = GPIO_NUM_4;   // U302 D (R303 pull-up = recessive)
static const gpio_num_t PIN_CAN_RX = GPIO_NUM_5;   // U302 R
static const int PIN_CAN_STBY = 6;                 // U302 Rs: high = standby, receive only
static const int PIN_BUZZER = 7;
static const int PIN_LED = 10;

static const uint32_t RATES[] = {500000, 250000, 125000, 1000000, 100000, 50000};
static const int N_RATES = sizeof RATES / sizeof RATES[0];
static const uint32_t DWELL_MS = 600;   // longer than the slowest message period on a quiet bus

static volatile int rate_i = 0;
static volatile bool locked = false;

// ------------------------------------------------------------------ per-ID table for the page
struct Row { uint32_t id; bool ext, rtr; uint8_t dlc, d[8]; uint32_t n, period_us; uint64_t last; };
static const int MAX_ROWS = 512;              // ponytail: linear search, fine for a car's ~300 IDs
static Row rows[MAX_ROWS];
static int n_rows;
static portMUX_TYPE rows_mux = portMUX_INITIALIZER_UNLOCKED;

static void table_add(const twai_message_t &m, uint64_t us) {
    portENTER_CRITICAL(&rows_mux);
    int i = 0;
    while (i < n_rows && !(rows[i].id == m.identifier && rows[i].ext == m.extd)) i++;
    if (i == n_rows && n_rows < MAX_ROWS) rows[n_rows++] = Row{m.identifier, (bool)m.extd};
    if (i < n_rows) {
        Row &r = rows[i];
        if (r.n) r.period_us = us - r.last;
        r.last = us; r.n++; r.rtr = m.rtr; r.dlc = m.data_length_code;
        memcpy(r.d, m.data, 8);
    }
    portEXIT_CRITICAL(&rows_mux);
}

// ------------------------------------------------------------------ Bluetooth LE (Nordic UART)
static NimBLECharacteristic *ble_tx;
static StreamBufferHandle_t ble_buf;          // CAN task -> loop(); full = line skipped, counted
static volatile bool ble_up;
static volatile uint16_t ble_conn;
static volatile uint32_t ble_skipped, usb_skipped;

struct BleCb : NimBLEServerCallbacks {
    void onConnect(NimBLEServer *, NimBLEConnInfo &ci) override { ble_conn = ci.getConnHandle(); }
    void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int) override { ble_up = false; NimBLEDevice::startAdvertising(); }
};
struct SubCb : NimBLECharacteristicCallbacks {   // stream only once the phone has subscribed
    void onSubscribe(NimBLECharacteristic *, NimBLEConnInfo &, uint16_t val) override {
        if (val && !ble_up) xStreamBufferReset(ble_buf);
        ble_up = val != 0;
    }
};

static void ble_begin(const char *name) {
    ble_buf = xStreamBufferCreate(8192, 1);
    NimBLEDevice::init(name);
    NimBLEDevice::setMTU(247);
    auto *srv = NimBLEDevice::createServer();
    srv->setCallbacks(new BleCb());
    auto *svc = srv->createService("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    ble_tx = svc->createCharacteristic("6E400003-B5A3-F393-E0A9-E50E24DCCA9E", NIMBLE_PROPERTY::NOTIFY);
    ble_tx->setCallbacks(new SubCb());
    svc->createCharacteristic("6E400002-B5A3-F393-E0A9-E50E24DCCA9E", NIMBLE_PROPERTY::WRITE_NR);   // NUS RX, unused
    svc->start();
    auto *adv = NimBLEDevice::getAdvertising();
    adv->addServiceUUID("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    NimBLEAdvertisementData sr;
    sr.setName(name);
    adv->setScanResponseData(sr);
    adv->start();
}

static void ble_tick() {   // drain lines into notifications as large as the link allows; true = sent some
    if (!ble_up) return;
    static uint8_t pkt[244];
    size_t room = NimBLEDevice::getServer()->getPeerMTU(ble_conn) - 3;
    if (room > sizeof pkt || room < 20) room = 20;
    for (int burst = 0; burst < 8; burst++) {
        size_t n = xStreamBufferReceive(ble_buf, pkt, room, 0);
        if (!n) break;
        if (!ble_tx->notify(pkt, n)) { ble_skipped++; vTaskDelay(1); break; }   // host buffers full: lose this packet, count it
    }
}

// ------------------------------------------------------------------ output
static void out(const char *line) {            // one line to USB and, if a phone is connected, Bluetooth
    size_t len = strlen(line);
    if (Serial.availableForWrite() >= (int)len + 2) Serial.println(line);   // whole lines only, never wait
    else if (Serial.isPlugged()) usb_skipped++;                               // host too slow (unplugged = nobody to tell)
    if (!ble_up) return;
    if (xStreamBufferSpacesAvailable(ble_buf) < len + 1) { ble_skipped++; return; }
    xStreamBufferSend(ble_buf, line, len, 0);
    xStreamBufferSend(ble_buf, "\n", 1, 0);
}

static void status(const char *fmt, ...) {
    char line[96];
    va_list a; va_start(a, fmt); vsnprintf(line, sizeof line, fmt, a); va_end(a);
    out(line);
}

static void print(const twai_message_t &m, uint64_t us) {
    char line[64];
    int n = snprintf(line, sizeof line, "(%llu.%06llu) can0 ", us / 1000000, us % 1000000);
    n += snprintf(line + n, sizeof line - n, m.extd ? "%08lX#" : "%03lX#", (unsigned long)m.identifier);
    if (m.rtr) n += snprintf(line + n, sizeof line - n, "R");
    else for (int i = 0; i < m.data_length_code && i < 8; i++) n += snprintf(line + n, sizeof line - n, "%02X", m.data[i]);
    out(line);
}

// ------------------------------------------------------------------ CAN (own task: the page and radio never stall it)
static twai_timing_config_t timing(uint32_t r) {
    switch (r) {
    case 50000:   return TWAI_TIMING_CONFIG_50KBITS();
    case 100000:  return TWAI_TIMING_CONFIG_100KBITS();
    case 125000:  return TWAI_TIMING_CONFIG_125KBITS();
    case 250000:  return TWAI_TIMING_CONFIG_250KBITS();
    case 1000000: return TWAI_TIMING_CONFIG_1MBITS();
    default:      return TWAI_TIMING_CONFIG_500KBITS();
    }
}

static void listen(uint32_t rate) {
    static bool installed = false;
    if (installed) { twai_stop(); twai_driver_uninstall(); }
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(PIN_CAN_TX, PIN_CAN_RX, TWAI_MODE_LISTEN_ONLY);
    g.rx_queue_len = 256;
    g.tx_queue_len = 0;
    twai_timing_config_t t = timing(rate);
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    installed = twai_driver_install(&g, &t, &f) == ESP_OK && twai_start() == ESP_OK;
    gpio_set_direction(PIN_CAN_TX, GPIO_MODE_INPUT);   // no TX path at all; R303 holds D recessive
    if (!installed) status("# error: CAN driver did not start at %lu", (unsigned long)rate);
}

static void can_task(void *) {
    uint32_t since = millis(), check_at = 0, lost = 0, ble_reported = 0, usb_reported = 0;
    listen(RATES[rate_i]);
    for (;;) {
        twai_message_t m;
        if (twai_receive(&m, pdMS_TO_TICKS(5)) == ESP_OK) {
            if (!locked) {
                locked = true;
                status("# locked at %lu bit/s", (unsigned long)RATES[rate_i]);
                ledcWriteTone(PIN_BUZZER, 4000); vTaskDelay(pdMS_TO_TICKS(80)); ledcWriteTone(PIN_BUZZER, 0);
            }
            digitalWrite(PIN_LED, LOW);   // flicker off per frame
            do { uint64_t us = esp_timer_get_time(); print(m, us); table_add(m, us); } while (twai_receive(&m, 0) == ESP_OK);
        }
        if (!locked && millis() - since > DWELL_MS) {
            rate_i = (rate_i + 1) % N_RATES;
            listen(RATES[rate_i]);
            since = millis();
        }
        if (locked && millis() - check_at >= 1000) {
            check_at = millis();
            twai_status_info_t si;
            if (twai_get_status_info(&si) == ESP_OK && si.rx_missed_count + si.rx_overrun_count != lost) {
                uint32_t now = si.rx_missed_count + si.rx_overrun_count;
                status("# dropped %lu (total %lu)", (unsigned long)(now - lost), (unsigned long)now);
                lost = now;
            }
            if (usb_skipped != usb_reported) {
                uint32_t n = usb_skipped;
                status("# usb skipped %lu", (unsigned long)(n - usb_reported));
                usb_reported = n;
            }
            if (ble_skipped != ble_reported) {
                Serial.printf("# ble skipped %lu\n", (unsigned long)(ble_skipped - ble_reported));
                ble_reported = ble_skipped;
            }
        }
        digitalWrite(PIN_LED, locked ? HIGH : (millis() / 500) & 1);
    }
}

// ------------------------------------------------------------------ Wi-Fi page
static WebServer web(80);
static const char PAGE[] PROGMEM = R"HTML(<!doctype html><meta name=viewport content="width=device-width">
<title>CAN BLE Module</title><style>body{font:14px monospace;background:#0b0d10;color:#e6e9ee;margin:8px}
td,th{padding:2px 8px;text-align:right}th{color:#9aa3ad}b{color:#c8813f}#s{color:#9aa3ad}</style>
<div id=s>connecting...</div><table><thead><tr><th>ID<th>count<th>period ms<th style=text-align:left>data</thead><tbody id=t></tbody></table>
<script>let old={};async function go(){try{const j=await(await fetch('/t')).json();
document.getElementById('s').textContent=j.rate?`listen-only, ${j.rate/1000} kbit/s, ${j.rows.length} IDs`:'searching bitrate...';
let h='';for(const[id,n,p,d]of j.rows.sort((a,b)=>a[0]<b[0]?-1:1)){const o=old[id]||'';let x='';
for(let i=0;i<d.length;i+=2){const b=d.substr(i,2);x+=(o&&o.substr(i,2)!=b?'<b>'+b+'</b>':b)+' '}
old[id]=d;h+=`<tr><td>${id}<td>${n}<td>${(p/1000).toFixed(1)}<td style=text-align:left>${x}`}
document.getElementById('t').innerHTML=h}catch(e){}setTimeout(go,500)}go()</script>)HTML";

static void send_table() {
    web.setContentLength(CONTENT_LENGTH_UNKNOWN);
    web.send(200, "application/json", "");
    char buf[2048];
    int len = snprintf(buf, sizeof buf, "{\"rate\":%lu,\"rows\":[", locked ? (unsigned long)RATES[rate_i] : 0UL);
    for (int i = 0; i < n_rows; i++) {
        portENTER_CRITICAL(&rows_mux);
        Row r = rows[i];
        portEXIT_CRITICAL(&rows_mux);
        char d[17] = "";
        if (!r.rtr) for (int k = 0; k < r.dlc && k < 8; k++) sprintf(d + 2 * k, "%02X", r.d[k]);
        len += snprintf(buf + len, sizeof buf - len, r.ext ? "%s[\"%08lX\",%lu,%lu,\"%s\"]" : "%s[\"%03lX\",%lu,%lu,\"%s\"]",
                        i ? "," : "", (unsigned long)r.id, (unsigned long)r.n, (unsigned long)r.period_us, r.rtr ? "R" : d);
        if (len > (int)sizeof buf - 64) { web.sendContent(buf, len); len = 0; }
    }
    len += snprintf(buf + len, sizeof buf - len, "]}");
    web.sendContent(buf, len);
    web.sendContent("");
}

void setup() {
    pinMode(PIN_CAN_STBY, OUTPUT);
    digitalWrite(PIN_CAN_STBY, HIGH);   // transceiver to standby before the controller starts
    pinMode(PIN_LED, OUTPUT);
    ledcAttach(PIN_BUZZER, 4000, 8);
    Serial.setTxBufferSize(16384);      // ~0.2 s of a busy 500k bus
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);           // never block the CAN task on a host that is not reading

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char name[16];
    snprintf(name, sizeof name, "CAN-BLE-%02X%02X", mac[4], mac[5]);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(name);                  // open network, no password
    web.on("/", [] { web.send_P(200, "text/html", PAGE); });
    web.on("/t", send_table);
    web.begin();
    ble_begin(name);

    status("# CAN BLE Module sniffer %s (%s), listen-only, searching bitrate", FW_VERSION, FW_GIT);
    status("# Wi-Fi %s (open) http://%s  Bluetooth %s", name, WiFi.softAPIP().toString().c_str(), name);
    xTaskCreate(can_task, "can", 6144, nullptr, 5, nullptr);
}

void loop() {
    web.handleClient();
    ble_tick();
    delay(1);   // always yield: the Bluetooth host and Wi-Fi need the CPU; 8 x 244 B per ms is far above BLE's rate
}
