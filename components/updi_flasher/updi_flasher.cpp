#include "updi_flasher.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_rom_gpio.h"
#if __has_include("hal/uart_periph.h")  // ESP-IDF >= 6.0 (ESPHome 2026.12): soc/uart_periph.h moved to hal/
#include "hal/uart_periph.h"
#else
#include "soc/uart_periph.h"
#define SOC_UART_PERIPH_SIGNAL_TX SOC_UART_TX_PIN_IDX
#define SOC_UART_PERIPH_SIGNAL_RX SOC_UART_RX_PIN_IDX
#endif

namespace esphome {
namespace updi_flasher {

static const char *const TAG = "updi_flasher";

// ---- UPDI constants ----
static const uint8_t SYNC = 0x55, ACK = 0x40;
static const uint8_t CS_STATUSA = 0x00, CS_CTRLA = 0x02, CS_CTRLB = 0x03;
static const uint8_t CS_KEY_STATUS = 0x07, CS_RESET_REQ = 0x08, CS_SYS_STATUS = 0x0B;
static const uint8_t KEY_STAT_CHIPERASE = 0x08, KEY_STAT_NVMPROG = 0x10;
static const uint8_t SYS_LOCKSTATUS = 0x01, SYS_NVMPROG = 0x08;
static const uint16_t NVM_CTRLA = 0x1000, NVM_STATUS = 0x1002;
static const uint8_t NVM_CMD_WP = 0x01, NVM_CMD_PBC = 0x04;

// Supported chips: every tinyAVR 0/1/2-series part. Signatures and memory sizes are taken from
// Microchip's pymcuprog device files (pymcuprog/deviceinfo/devices/attiny*.py).
static const ChipInfo CHIPS[] = {
    {0x9123, "ATtiny202", 0, 2048, 64},
    {0x9122, "ATtiny204", 0, 2048, 64},
    {0x9121, "ATtiny212", 1, 2048, 64},
    {0x9120, "ATtiny214", 1, 2048, 64},
    {0x9227, "ATtiny402", 0, 4096, 64},
    {0x9226, "ATtiny404", 0, 4096, 64},
    {0x9225, "ATtiny406", 0, 4096, 64},
    {0x9223, "ATtiny412", 1, 4096, 64},
    {0x9222, "ATtiny414", 1, 4096, 64},
    {0x9221, "ATtiny416", 1, 4096, 64},
    {0x9220, "ATtiny417", 1, 4096, 64},
    {0x922C, "ATtiny424", 2, 4096, 64},
    {0x922B, "ATtiny426", 2, 4096, 64},
    {0x922A, "ATtiny427", 2, 4096, 64},
    {0x9325, "ATtiny804", 0, 8192, 64},
    {0x9324, "ATtiny806", 0, 8192, 64},
    {0x9323, "ATtiny807", 0, 8192, 64},
    {0x9322, "ATtiny814", 1, 8192, 64},
    {0x9321, "ATtiny816", 1, 8192, 64},
    {0x9320, "ATtiny817", 1, 8192, 64},
    {0x9329, "ATtiny824", 2, 8192, 64},
    {0x9328, "ATtiny826", 2, 8192, 64},
    {0x9327, "ATtiny827", 2, 8192, 64},
    {0x9425, "ATtiny1604", 0, 16384, 64},
    {0x9424, "ATtiny1606", 0, 16384, 64},
    {0x9423, "ATtiny1607", 0, 16384, 64},
    {0x9422, "ATtiny1614", 1, 16384, 64},
    {0x9421, "ATtiny1616", 1, 16384, 64},
    {0x9420, "ATtiny1617", 1, 16384, 64},
    {0x942A, "ATtiny1624", 2, 16384, 64},
    {0x9429, "ATtiny1626", 2, 16384, 64},
    {0x9428, "ATtiny1627", 2, 16384, 64},
    {0x9521, "ATtiny3216", 1, 32768, 128},
    {0x9522, "ATtiny3217", 1, 32768, 128},
    {0x9528, "ATtiny3224", 2, 32768, 128},
    {0x9527, "ATtiny3226", 2, 32768, 128},
    {0x9526, "ATtiny3227", 2, 32768, 128},
};

// ======================= Web page =======================
static const char UPDI_PAGE[] = R"HTML(<!DOCTYPE html><html><head><meta charset=UTF-8>
<meta name=viewport content="width=device-width,initial-scale=1"><link rel=icon href=data:>
<title>UPDI Flasher</title><style>html{color-scheme:light dark}</style></head><body>
<updi-flasher></updi-flasher>
<script>
(() => {
  const BASE = location.pathname.replace(/\/updi\/?$/, "/");
  const STATUS_URL = BASE + "updi/status", UPLOAD_URL = BASE + "updi";

  // Loading the ESPHome bundle outside its own page: it opens /events at import time, which this
  // page doesn't need, so hand it an inert EventSource.
  window.EventSource = class extends EventTarget { close() {} };

  const loadEsphomeUi = async () => {
    const doc = new DOMParser().parseFromString(await (await fetch(BASE)).text(), "text/html");
    doc.querySelectorAll("link[rel=stylesheet]").forEach((l) => {
      const n = document.createElement("link");
      n.rel = "stylesheet";
      n.href = new URL(l.getAttribute("href"), location.href).href;
      document.head.append(n);
    });
    let failed;
    const loadError = new Promise((_, reject) => (failed = reject));
    doc.querySelectorAll("script").forEach((s) => {
      const n = document.createElement("script");
      for (const a of s.attributes) n.setAttribute(a.name, a.value);
      if (s.hasAttribute("src")) n.src = new URL(s.getAttribute("src"), location.href).href;
      else n.textContent = s.textContent;
      n.onerror = () => setTimeout(() => customElements.get("esp-app") || failed(new Error("can't load " + n.src)));
      document.head.append(n);
    });
    await Promise.race([customElements.whenDefined("esp-app"), loadError]);
    return customElements.get("esp-app").elementStyles || [];
  };

  class UpdiFlasher extends HTMLElement {
    async connectedCallback() {
      const root = this.attachShadow({ mode: "open" });
      let styles = [];
      try {
        styles = await Promise.race([loadEsphomeUi(), new Promise((r) => setTimeout(() => r([]), 8000))]);
      } catch (e) {
        console.warn("updi_flasher: ESPHome web UI not available, using plain page", e);
      }
      for (const s of styles) {
        const sheet = s instanceof CSSStyleSheet ? s : s.styleSheet;
        if (sheet) root.adoptedStyleSheets = [...root.adoptedStyleSheets, sheet];
        else root.append(Object.assign(document.createElement("style"), { textContent: s.cssText }));
      }
      // v3 draws sections as tabs; v2 uses plain <h2> headings.
      const tabs = styles.some((s) => String(s.cssText || "").includes(".tab-header"));
      const head = (t) => (tabs ? `<div class=tab-header>${t}</div>` : `<h2>${t}</h2>`);
      const box = tabs ? "tab-container" : "";
      const tpl = document.createElement("template");
      tpl.innerHTML = `
        <header>
          <a href="${BASE}" id=logo title="Back to device page">${
            customElements.get("esp-logo") ? '<esp-logo style="width:52px;height:40px;display:block"></esp-logo>' : "&larr;"
          }</a>
          <h1>UPDI Flasher</h1>
        </header>
        <main class=flex-grid-half><section class=col>
          ${head("Flash ATtiny")}
          <form id=form class="${box}">
            <input class=btn type=file name=fw accept=".hex" required>
            <input class=btn type=submit value=Flash>
          </form>
          ${head("Status")}
          <div class="${box}" style="padding:1em">
            <div id=status>Loading&hellip;</div>
            <progress id=bar max=100 value=0 style="width:100%;margin-top:.5em" hidden></progress>
          </div>
        </section></main>`;
      root.append(tpl.content);
      this.statusEl = root.getElementById("status");
      this.bar = root.getElementById("bar");
      this.submit = root.querySelector("input[type=submit]");
      root.getElementById("form").addEventListener("submit", (e) => this.upload(e));
      this.poll();
    }

    show(st) {
      const s = st.status;
      this.statusEl.textContent = s;
      this.statusEl.className = s.startsWith("Done") ? "connected" : "";
      this.statusEl.style.color = /^(Failed|Hex error|Upload rejected)/.test(s) ? "#d32f2f" : "";
      const m = s.match(/^(Writing|Verifying) (\d+)\/(\d+)/);
      this.bar.hidden = !st.busy;
      if (m) this.bar.value = (m[1] === "Writing" ? 0 : 50) + (50 * m[2]) / m[3];
      else if (!st.busy) this.bar.value = 0;
      else this.bar.removeAttribute("value");  // indeterminate while connecting/erasing
      this.submit.disabled = st.busy;
    }

    async poll() {
      clearTimeout(this.timer);
      let st = null;
      try {
        st = await (await fetch(STATUS_URL, { cache: "no-store" })).json();
        this.show(st);
      } catch (e) {
        this.statusEl.textContent = "Device not reachable, retrying...";
      }
      this.timer = setTimeout(() => this.poll(), !st || st.busy ? 500 : 3000);
    }

    async upload(e) {
      e.preventDefault();
      this.show({ status: "Uploading hex...", busy: true });
      try {
        const r = await fetch(UPLOAD_URL, { method: "POST", body: new FormData(e.target) });
        this.show(await r.json());
      } catch (err) {
        this.show({ status: "Failed: upload error (" + err.message + ")", busy: false });
      }
      this.poll();
    }
  }
  customElements.define("updi-flasher", UpdiFlasher);
})();
</script></body></html>)HTML";

static std::string json_escape(const std::string &s) {
  std::string out;
  out.reserve(s.size() + 2);
  for (char c : s) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if ((unsigned char) c < 0x20) {
      out += ' ';
    } else {
      out += c;
    }
  }
  return out;
}

// ======================= Web handler =======================
class UpdiWebHandler : public AsyncWebHandler {
 public:
  explicit UpdiWebHandler(UpdiFlasher *p) : p_(p) {}
  bool canHandle(AsyncWebServerRequest *request) const override {
    char buf[AsyncWebServerRequest::URL_BUF_SIZE];
    std::string url(request->url_to(buf));
    return url == "/updi" || url == "/updi/" || url == "/updi/status";
  }
  bool isRequestHandlerTrivial() const override { return false; }

  void handleRequest(AsyncWebServerRequest *request) override {
    char buf[AsyncWebServerRequest::URL_BUF_SIZE];
    std::string url(request->url_to(buf));
    if (request->method() == HTTP_POST || url == "/updi/status") {
      std::string json = "{\"status\":\"" + json_escape(p_->status()) + "\",\"busy\":" +
                         (p_->busy() ? "true" : "false") + "}";
      request->send(200, "application/json", json.c_str());
      return;
    }
    p_->clear_result();
    request->send(200, "text/html", UPDI_PAGE);
  }

  void handleUpload(AsyncWebServerRequest *request, const std::string &filename, size_t index, uint8_t *data,
                    size_t len, bool final) override {
    if (index == 0) p_->begin_upload();
    if (len) p_->feed_hex(data, len);
    if (final) p_->end_upload();
  }

 protected:
  UpdiFlasher *p_;
};

// ======================= Component =======================
void UpdiFlasher::setup() {
  const uart_port_t port = (uart_port_t) this->uart_num_;
  const gpio_num_t pin = (gpio_num_t) this->pin_;

  // UPDI pin: open-drain output with input enabled, internal pull-up on.
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << this->pin_;
  io.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  io.pull_up_en = GPIO_PULLUP_ENABLE;
  io.pull_down_en = GPIO_PULLDOWN_DISABLE;
  io.intr_type = GPIO_INTR_DISABLE;
  if (gpio_config(&io) != ESP_OK) {
    ESP_LOGE(TAG, "GPIO config failed");
    this->mark_failed();
    return;
  }

  uart_config_t cfg = {};
  cfg.baud_rate = this->baud_;
  cfg.data_bits = UART_DATA_8_BITS;
  cfg.parity = UART_PARITY_EVEN;
  cfg.stop_bits = UART_STOP_BITS_2;
  cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  cfg.source_clk = UART_SCLK_DEFAULT;
  if (uart_param_config(port, &cfg) != ESP_OK ||
      uart_driver_install(port, 512, 0, 0, nullptr, 0) != ESP_OK) {
    ESP_LOGE(TAG, "UART %d setup failed (is it used by logger or another component?)", this->uart_num_);
    this->mark_failed();
    return;
  }

  // Route UART TX and RX to the same pin through the GPIO matrix.
  esp_rom_gpio_connect_out_signal(pin, UART_PERIPH_SIGNAL(port, SOC_UART_PERIPH_SIGNAL_TX), false, false);
  esp_rom_gpio_connect_in_signal(pin, UART_PERIPH_SIGNAL(port, SOC_UART_PERIPH_SIGNAL_RX), false);

  this->base_->add_handler(new UpdiWebHandler(this));
}

void UpdiFlasher::dump_config() {
  ESP_LOGCONFIG(TAG, "UPDI flasher: open http://<device>/updi to upload a .hex");
  ESP_LOGCONFIG(TAG, "  Pin: GPIO%d (open-drain), UART%d, %u baud", this->pin_, this->uart_num_,
                (unsigned) this->baud_);
  ESP_LOGCONFIG(TAG, "  Targets: tinyAVR 0/1/2-series (%u chips, detected by signature)",
                (unsigned) (sizeof(CHIPS) / sizeof(CHIPS[0])));
}

void UpdiFlasher::loop() {
  if (!this->pending_ || this->busy_) return;
  this->busy_ = true;
  this->pending_ = false;
  bool ok = this->flash_();
  if (ok)
    this->status_ = std::string("Done: ") + this->chip_->name + " flashed and verified " +
                    to_string(this->max_addr_) + " bytes";
  ESP_LOGI(TAG, "%s", this->status_.c_str());
  this->busy_ = false;
}

// ======================= Intel HEX =======================
void UpdiFlasher::begin_upload() {
  if (this->busy()) {
    this->upload_ok_ = false;
    return;
  }
  this->image_.assign(MAX_FLASH_SIZE, 0xFF);
  this->line_.clear();
  this->parse_error_.clear();
  this->ext_base_ = 0;
  this->max_addr_ = 0;
  this->upload_ok_ = true;
  this->status_ = "Receiving hex...";
}

void UpdiFlasher::feed_hex(const uint8_t *d, size_t n) {
  if (!this->upload_ok_) return;
  for (size_t i = 0; i < n; i++) {
    char c = (char) d[i];
    if (c == '\n') {
      if (!this->parse_line_()) {
        this->upload_ok_ = false;
        return;
      }
      this->line_.clear();
    } else if (c != '\r') {
      if (this->line_.size() < 600) this->line_ += c;
    }
  }
}

void UpdiFlasher::end_upload() {
  if (!this->upload_ok_) {
    if (!this->parse_error_.empty()) this->status_ = "Hex error: " + this->parse_error_;
    else if (!this->busy_ && !this->pending_) this->status_ = "Upload rejected";
    return;
  }
  if (!this->parse_line_()) {
    this->status_ = "Hex error: " + this->parse_error_;
    return;
  }
  if (this->max_addr_ == 0) {
    this->status_ = "Hex error: no data records";
    return;
  }
  this->status_ = "Queued, flashing...";
  this->pending_ = true;
}

static int hexbyte(const std::string &s, size_t pos) {
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  if (pos + 1 >= s.size()) return -1;
  int a = nib(s[pos]), b = nib(s[pos + 1]);
  return (a < 0 || b < 0) ? -1 : (a << 4) | b;
}

bool UpdiFlasher::parse_line_() {
  const std::string &s = this->line_;
  if (s.empty()) return true;
  if (s[0] != ':') {
    this->parse_error_ = "line does not start with ':'";
    return false;
  }
  int len = hexbyte(s, 1), ah = hexbyte(s, 3), al = hexbyte(s, 5), type = hexbyte(s, 7);
  if (len < 0 || ah < 0 || al < 0 || type < 0 || s.size() < (size_t) (11 + 2 * len)) {
    this->parse_error_ = "malformed record";
    return false;
  }
  uint8_t sum = len + ah + al + type;
  std::vector<uint8_t> data(len);
  for (int i = 0; i < len; i++) {
    int b = hexbyte(s, 9 + 2 * i);
    if (b < 0) {
      this->parse_error_ = "bad data byte";
      return false;
    }
    data[i] = b;
    sum += b;
  }
  int cs = hexbyte(s, 9 + 2 * len);
  if (cs < 0 || (uint8_t) (sum + cs) != 0) {
    this->parse_error_ = "checksum mismatch";
    return false;
  }
  uint32_t addr = (ah << 8) | al;
  if (type == 0x00) {
    for (int i = 0; i < len; i++) {
      uint32_t a = this->ext_base_ + addr + i;
      if (a >= MAX_FLASH_SIZE) {
        this->parse_error_ = "address beyond 32 KB (largest tinyAVR flash)";
        return false;
      }
      this->image_[a] = data[i];
      this->max_addr_ = std::max(this->max_addr_, a + 1);
    }
  } else if (type == 0x02 && len == 2) {
    this->ext_base_ = ((data[0] << 8) | data[1]) << 4;
  } else if (type == 0x04 && len == 2) {
    this->ext_base_ = ((uint32_t) ((data[0] << 8) | data[1])) << 16;
  }
  return true;
}

// ======================= UPDI link layer =======================
void UpdiFlasher::flush_rx_() { uart_flush_input((uart_port_t) this->uart_num_); }

bool UpdiFlasher::rx_(uint8_t *buf, size_t n, uint32_t timeout_ms) {
  int got = uart_read_bytes((uart_port_t) this->uart_num_, buf, n, pdMS_TO_TICKS(timeout_ms));
  return got == (int) n;
}

// Send bytes, wait until shifted out, then swallow the echo (RX sees our own TX).
bool UpdiFlasher::tx_(const uint8_t *d, size_t n) {
  const uart_port_t port = (uart_port_t) this->uart_num_;
  if (uart_write_bytes(port, d, n) < 0) return false;
  uart_wait_tx_done(port, pdMS_TO_TICKS(100));
  uint8_t e;
  for (size_t i = 0; i < n; i++)
    if (!this->rx_(&e, 1, 50)) return false;
  return true;
}

// Break = 0x00 at 300 baud (8E2) -> ~33 ms of low.
void UpdiFlasher::send_break_() {
  const uart_port_t port = (uart_port_t) this->uart_num_;
  uart_set_baudrate(port, 300);
  uart_flush_input(port);
  uint8_t z = 0;
  uart_write_bytes(port, &z, 1);
  uart_wait_tx_done(port, pdMS_TO_TICKS(300));
  uart_set_baudrate(port, this->baud_);
  delay(2);
  uart_flush_input(port);
}

bool UpdiFlasher::stcs_(uint8_t reg, uint8_t val) {
  uint8_t b[] = {SYNC, (uint8_t) (0xC0 | reg), val};
  return this->tx_(b, 3);
}

bool UpdiFlasher::ldcs_(uint8_t reg, uint8_t *val) {
  uint8_t b[] = {SYNC, (uint8_t) (0x80 | reg)};
  return this->tx_(b, 2) && this->rx_(val, 1);
}

bool UpdiFlasher::sts8_(uint16_t a, uint8_t v) {
  uint8_t h[] = {SYNC, 0x44, (uint8_t) a, (uint8_t) (a >> 8)};
  uint8_t r;
  if (!this->tx_(h, 4) || !this->rx_(&r, 1) || r != ACK) return false;
  if (!this->tx_(&v, 1) || !this->rx_(&r, 1) || r != ACK) return false;
  return true;
}

bool UpdiFlasher::lds8_(uint16_t a, uint8_t *v) {
  uint8_t h[] = {SYNC, 0x04, (uint8_t) a, (uint8_t) (a >> 8)};
  return this->tx_(h, 4) && this->rx_(v, 1);
}

bool UpdiFlasher::st_ptr_(uint16_t a) {
  uint8_t h[] = {SYNC, 0x69, (uint8_t) a, (uint8_t) (a >> 8)};
  uint8_t r;
  return this->tx_(h, 4) && this->rx_(&r, 1) && r == ACK;
}

bool UpdiFlasher::key_(const char *k) {
  uint8_t h[] = {SYNC, 0xE0};
  if (!this->tx_(h, 2)) return false;
  uint8_t rev[8];
  for (int i = 0; i < 8; i++) rev[i] = (uint8_t) k[7 - i];
  return this->tx_(rev, 8);
}

// ======================= Programming sequence =======================
bool UpdiFlasher::fail_(const char *msg) {
  this->status_ = std::string("Failed: ") + msg;
  return false;
}

bool UpdiFlasher::connect_() {
  for (int attempt = 0; attempt < 3; attempt++) {
    this->send_break_();
    uint8_t s = 0;
    if (this->stcs_(CS_CTRLB, 0x08) &&   // CCDETDIS
        this->stcs_(CS_CTRLA, 0x80) &&   // IBDLY
        this->ldcs_(CS_STATUSA, &s) && s != 0)
      return true;
    App.feed_wdt();
  }
  return false;
}

bool UpdiFlasher::reset_() {
  if (!this->stcs_(CS_RESET_REQ, 0x59)) return false;
  if (!this->stcs_(CS_RESET_REQ, 0x00)) return false;
  delay(5);
  return true;
}

bool UpdiFlasher::wait_sys_(uint8_t mask, bool set, uint32_t timeout_ms) {
  uint32_t start = millis();
  while (millis() - start < timeout_ms) {
    uint8_t v;
    if (this->ldcs_(CS_SYS_STATUS, &v) && (((v & mask) != 0) == set)) return true;
    App.feed_wdt();
    delay(2);
  }
  return false;
}

bool UpdiFlasher::wait_nvm_() {
  uint32_t start = millis();
  while (millis() - start < 200) {
    uint8_t v;
    if (!this->lds8_(NVM_STATUS, &v)) return false;
    if (v & 0x04) return false;          // WRERROR
    if ((v & 0x03) == 0) return true;    // FBUSY | EEBUSY clear
    delay(1);
  }
  return false;
}

bool UpdiFlasher::nvm_cmd_(uint8_t cmd) { return this->sts8_(NVM_CTRLA, cmd); }

bool UpdiFlasher::write_page_(size_t off) {
  if (!this->wait_nvm_() || !this->nvm_cmd_(NVM_CMD_PBC) || !this->wait_nvm_()) return false;
  if (!this->st_ptr_(FLASH_BASE + off)) return false;
  const size_t page = this->chip_->page_size;
  uint8_t rep[] = {SYNC, 0xA0, (uint8_t) (page / 2 - 1)};
  if (!this->tx_(rep, 3)) return false;
  const uint8_t *p = &this->image_[off];
  uint8_t h[] = {SYNC, 0x65, p[0], p[1]};  // ST *ptr++ (word)
  uint8_t r;
  if (!this->tx_(h, 4) || !this->rx_(&r, 1) || r != ACK) return false;
  for (size_t i = 2; i < page; i += 2) {
    if (!this->tx_(p + i, 2) || !this->rx_(&r, 1) || r != ACK) return false;
  }
  return this->nvm_cmd_(NVM_CMD_WP) && this->wait_nvm_();
}

bool UpdiFlasher::verify_page_(size_t off) {
  if (!this->st_ptr_(FLASH_BASE + off)) return false;
  const size_t page = this->chip_->page_size;
  uint8_t rep[] = {SYNC, 0xA0, (uint8_t) (page - 1)};
  if (!this->tx_(rep, 3)) return false;
  uint8_t ld[] = {SYNC, 0x24};  // LD *ptr++ (byte)
  if (!this->tx_(ld, 2)) return false;
  uint8_t buf[MAX_PAGE_SIZE];
  if (!this->rx_(buf, page, 200)) return false;
  return memcmp(buf, &this->image_[off], page) == 0;
}

bool UpdiFlasher::read_signature_(uint8_t sig[3]) {
  for (int i = 0; i < 3; i++)
    if (!this->lds8_(SIGROW_BASE + i, &sig[i])) return false;
  return true;
}

bool UpdiFlasher::identify_(bool before_erase) {
  uint8_t sig[3] = {0, 0, 0};
  if (!this->read_signature_(sig) || sig[0] != 0x1E) {
    if (before_erase) {
      ESP_LOGD(TAG, "Signature not readable yet (chip may be locked), checking again after erase");
      return true;
    }
    return this->fail_("could not read the chip signature");
  }
  const uint16_t id = (sig[1] << 8) | sig[2];
  for (const auto &chip : CHIPS) {
    if (chip.signature == id) {
      this->chip_ = &chip;
      break;
    }
  }
  if (this->chip_ == nullptr) {
    char buf[96];
    snprintf(buf, sizeof(buf), "unknown chip, signature %02X %02X %02X (only tinyAVR 0/1/2-series is supported)",
             sig[0], sig[1], sig[2]);
    return this->fail_(buf);
  }
  ESP_LOGI(TAG, "Found %s (tinyAVR %u-series, %u B flash, %u B pages)", this->chip_->name,
           (unsigned) this->chip_->series, (unsigned) this->chip_->flash_size, (unsigned) this->chip_->page_size);
  if (this->max_addr_ > this->chip_->flash_size) {
    std::string msg = "hex needs " + to_string(this->max_addr_) + " B but " + this->chip_->name + " has " +
                      to_string(this->chip_->flash_size) + " B of flash";
    if (before_erase) msg += " (chip not erased)";
    return this->fail_(msg.c_str());
  }
  this->status_ = std::string("Found ") + this->chip_->name + " (" + to_string(this->chip_->flash_size / 1024) +
                  " KB flash)";
  return true;
}

bool UpdiFlasher::flash_() {
  this->chip_ = nullptr;
  this->status_ = "Connecting...";
  if (!this->connect_()) return this->fail_("no UPDI response (check wiring, resistor, power)");

  // 1) Identify the chip and check the hex fits, before touching flash (if it can be read yet)
  if (!this->identify_(true)) return false;

  // 2) Chip erase via key
  this->status_ = "Erasing...";
  uint8_t v;
  if (!this->key_("NVMErase") || !this->ldcs_(CS_KEY_STATUS, &v) || !(v & KEY_STAT_CHIPERASE))
    return this->fail_("chip-erase key rejected");
  if (!this->reset_() || !this->wait_sys_(SYS_LOCKSTATUS, false, 1500))
    return this->fail_("chip erase timed out");

  // 3) Enter programming mode
  if (!this->key_("NVMProg ") || !this->ldcs_(CS_KEY_STATUS, &v) || !(v & KEY_STAT_NVMPROG))
    return this->fail_("NVMProg key rejected");
  if (!this->reset_() || !this->wait_sys_(SYS_NVMPROG, true, 1500))
    return this->fail_("could not enter programming mode");

  // Chip was locked before the erase: identify it now, before writing anything
  if (this->chip_ == nullptr && !this->identify_(false)) return false;

  // 4) Write pages
  const size_t page = this->chip_->page_size;
  size_t end = ((this->max_addr_ + page - 1) / page) * page;
  for (size_t off = 0; off < end; off += page) {
    this->status_ = "Writing " + to_string(off) + "/" + to_string(end);
    bool blank = true;
    for (size_t i = 0; i < page && blank; i++) blank = this->image_[off + i] == 0xFF;
    if (!blank && !this->write_page_(off)) return this->fail_("page write error");
    App.feed_wdt();
  }

  // 5) Verify
  for (size_t off = 0; off < end; off += page) {
    this->status_ = "Verifying " + to_string(off) + "/" + to_string(end);
    if (!this->verify_page_(off)) return this->fail_("verify mismatch");
    App.feed_wdt();
  }

  // 6) Leave prog mode, reset target, disable UPDI until next power-up
  this->reset_();
  this->stcs_(CS_CTRLB, 0x04 | 0x08);
  return true;
}

}  // namespace updi_flasher
}  // namespace esphome
