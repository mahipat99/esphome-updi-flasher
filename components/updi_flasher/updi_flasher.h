#pragma once
#include "esphome/core/component.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include <string>
#include <vector>

namespace esphome {
namespace updi_flasher {

// tinyAVR 0/1/2-series: flash mapped at 0x8000, signature row at 0x1100.
// The connected chip is identified by its signature; see CHIPS in updi_flasher.cpp.
static const size_t MAX_FLASH_SIZE = 32768;  // largest tinyAVR (ATtiny32xx)
static const size_t MAX_PAGE_SIZE = 128;
static const uint16_t FLASH_BASE = 0x8000;
static const uint16_t SIGROW_BASE = 0x1100;

struct ChipInfo {
  uint16_t signature;  // signature bytes 1..2 (byte 0 is always 0x1E, Atmel/Microchip)
  const char *name;
  uint8_t series;      // tinyAVR 0, 1 or 2
  uint16_t flash_size;
  uint8_t page_size;
};

class UpdiFlasher : public Component {
 public:
  explicit UpdiFlasher(web_server_base::WebServerBase *base) : base_(base) {}
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void set_pin(int pin) { pin_ = pin; }
  void set_uart_num(int n) { uart_num_ = n; }
  void set_baud_rate(uint32_t b) { baud_ = b; }

  // called by the web handler (async server task)
  void begin_upload();
  void feed_hex(const uint8_t *d, size_t n);
  void end_upload();
  const std::string &status() const { return status_; }
  bool busy() const { return busy_ || pending_; }
  void clear_result() {
    if (!this->busy()) this->status_ = "Idle";
  }

 protected:
  // --- Intel HEX ---
  bool parse_line_();
  // --- UPDI link layer ---
  void flush_rx_();
  bool rx_(uint8_t *buf, size_t n, uint32_t timeout_ms = 100);
  bool tx_(const uint8_t *d, size_t n);
  void send_break_();
  bool stcs_(uint8_t reg, uint8_t val);
  bool ldcs_(uint8_t reg, uint8_t *val);
  bool sts8_(uint16_t addr, uint8_t val);
  bool lds8_(uint16_t addr, uint8_t *val);
  bool st_ptr_(uint16_t addr);
  bool key_(const char *key8);
  // --- Programming sequence ---
  bool connect_();
  bool reset_();
  bool wait_sys_(uint8_t mask, bool set, uint32_t timeout_ms);
  bool nvm_cmd_(uint8_t cmd);
  bool wait_nvm_();
  bool read_signature_(uint8_t sig[3]);
  bool identify_(bool before_erase);
  bool write_page_(size_t off);
  bool verify_page_(size_t off);
  bool flash_();
  bool fail_(const char *msg);

  web_server_base::WebServerBase *base_;
  std::vector<uint8_t> image_;
  std::string line_, status_{"Idle"}, parse_error_;
  uint32_t ext_base_{0}, max_addr_{0}, baud_{115200};
  int pin_{-1}, uart_num_{1};
  volatile bool busy_{false}, pending_{false};
  bool upload_ok_{false};
  const ChipInfo *chip_{nullptr};  // chip being flashed, set by identify_()
};

}  // namespace updi_flasher
}  // namespace esphome
