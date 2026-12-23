#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"

namespace esphome {
namespace bk_http_ota {

class BkHttpOta : public Component {
 public:
  float get_setup_priority() const override { return setup_priority::LATE; }
  void setup() override { this->disable_loop(); }
  void loop() override;
  void dump_config() override;

  void set_http_timeout(uint32_t ms) { this->http_timeout_ms_ = ms; }
  void set_stall_timeout(uint32_t ms) { this->stall_timeout_ms_ = ms; }

  /// Queue an update. Returns false if busy or arguments are invalid.
  bool request(std::string_view url, std::string_view md5);

 protected:
  bool download_and_flash_();

  char url_[256]{};
  char md5_[33]{};
  uint32_t http_timeout_ms_{10000};
  uint32_t stall_timeout_ms_{15000};
  std::atomic<bool> busy_{false};
};

template<typename... Ts> class FlashAction : public Action<Ts...> {
 public:
  explicit FlashAction(BkHttpOta *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(std::string, url)
  TEMPLATABLE_VALUE(std::string, md5)

  void play(const Ts &...x) override {
    auto url = this->url_.value(x...);
    auto md5 = this->md5_.value(x...);
    this->parent_->request(url, md5);
  }

 protected:
  BkHttpOta *parent_;
};

}  // namespace bk_http_ota
}  // namespace esphome
