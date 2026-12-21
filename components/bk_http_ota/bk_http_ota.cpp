#include "bk_http_ota.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#include "esphome/components/md5/md5.h"
#include "esphome/components/ota/ota_backend_factory.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace bk_http_ota {

ESPHOME_LOG_TAG(TAG, "bk_http_ota");

static constexpr size_t BUF_SIZE = 4096;

void BkHttpOta::dump_config() {
  ESP_LOGCONFIG(TAG,
                "HTTP OTA (BK72xx):\n"
                "  HTTP timeout: %" PRIu32 " ms\n"
                "  Stall timeout: %" PRIu32 " ms",
                this->http_timeout_ms_, this->stall_timeout_ms_);
}

bool BkHttpOta::request(std::string_view url, std::string_view md5) {
  if (this->busy_)
    return false;
  this->busy_ = true;

  if (!url.starts_with("http://") || url.size() >= sizeof(this->url_)) {
    ESP_LOGE(TAG, "Invalid URL (plain http:// only, max %u chars)", (unsigned) (sizeof(this->url_) - 1));
    this->busy_ = false;
    return false;
  }
  if (md5.size() != 32) {
    ESP_LOGE(TAG, "MD5 must be 32 hex characters");
    this->busy_ = false;
    return false;
  }
  for (size_t i = 0; i < 32; i++) {
    char c = (char) tolower((unsigned char) md5[i]);
    if (!isxdigit((unsigned char) c)) {
      ESP_LOGE(TAG, "MD5 contains non-hex characters");
      this->busy_ = false;
      return false;
    }
    this->md5_[i] = c;
  }
  this->md5_[32] = '\0';

  memcpy(this->url_, url.data(), url.size());
  this->url_[url.size()] = '\0';
  this->enable_loop_soon_any_context();
  return true;
}

void BkHttpOta::loop() {
  this->status_set_warning();
  if (this->download_and_flash_()) {
    ESP_LOGI(TAG, "Update complete, rebooting");
    this->status_clear_warning();
    this->set_timeout(500, [] { App.safe_reboot(); });  // busy_ stays true until reboot
  } else {
    this->status_clear_warning();
    this->status_momentary_error(5000);
    this->busy_ = false;
  }
  this->disable_loop();
}

static bool stream_to_flash(HTTPClient &http, size_t total, const char *expected_md5, uint32_t stall_ms) {
  auto backend = ota::make_ota_backend();
  if (!backend) {
    ESP_LOGE(TAG, "Failed to create OTA backend");
    return false;
  }

  auto err = backend->begin(total);
  if (err != ota::OTA_RESPONSE_OK) {
    ESP_LOGE(TAG, "Backend begin error: 0x%02X", err);
    return false;
  }
  backend->set_update_md5(expected_md5);

  WiFiClient *stream = http.getStreamPtr();
  if (stream == nullptr) {
    ESP_LOGE(TAG, "Null HTTP stream");
    backend->abort();
    return false;
  }

  static uint8_t buf[BUF_SIZE];

  md5::MD5Digest digest;
  digest.init();

  uint32_t last_progress = millis();
  bool progress_logged = false;
  size_t got = 0;
  uint32_t last_data = millis();

  while (got < total) {
    App.feed_wdt();
    int avail = stream->available();
    if (avail <= 0) {
      bool connected = http.connected();
      if (!connected || millis() - last_data > stall_ms) {
        ESP_LOGE(TAG, "Download %s at %u/%u", connected ? "stalled" : "closed", (unsigned) got, (unsigned) total);
        backend->abort();
        return false;
      }
      delay(5);
      continue;
    }

    int r = stream->read(buf, std::min<size_t>({(size_t) avail, BUF_SIZE, total - got}));
    if (r <= 0) {
      delay(5);
      continue;
    }
    last_data = millis();

    digest.add(buf, r);
    err = backend->write(buf, r);
    if (err != ota::OTA_RESPONSE_OK) {
      ESP_LOGE(TAG, "Flash write error: 0x%02X at %u/%u", err, (unsigned) got, (unsigned) total);
      backend->abort();
      return false;
    }
    got += r;
    uint32_t now = millis();
    if (!progress_logged || now - last_progress >= 1000) {
      progress_logged = true;
      last_progress = now;
      ESP_LOGD(TAG, "Progress: %u%%", (unsigned) ((uint64_t) got * 100 / total));
    }
  }

  http.end();  // free the socket before finalising

  char computed[33];
  digest.calculate();
  digest.get_hex(computed);
  if (strncmp(computed, expected_md5, 32) != 0) {
    ESP_LOGE(TAG, "MD5 mismatch: computed %s, expected %s", computed, expected_md5);
    backend->abort();
    return false;
  }

  App.feed_wdt();
  yield();
  delay(100);

  err = backend->end();
  if (err != ota::OTA_RESPONSE_OK) {
    ESP_LOGE(TAG, "Backend end error: 0x%02X", err);
    backend->abort();
    return false;
  }
  return true;
}

bool BkHttpOta::download_and_flash_() {
  ESP_LOGI(TAG, "Downloading %s", this->url_);

  WiFiClient client;
  HTTPClient http;
  http.setTimeout((uint16_t) std::min<uint32_t>(this->http_timeout_ms_, 65535));
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setRedirectLimit(3);
  if (!http.begin(client, this->url_)) {
    ESP_LOGE(TAG, "http.begin failed");
    return false;
  }

  int code = http.GET();
  int total = http.getSize();
  bool ok = false;
  if (code != 200) {
    ESP_LOGE(TAG, "HTTP status %d", code);
  } else if (total <= 0) {
    ESP_LOGE(TAG, "Missing Content-Length");
  } else {
    ok = stream_to_flash(http, (size_t) total, this->md5_, this->stall_timeout_ms_);
  }

  http.end();  // safe to call twice
  return ok;
}

}  // namespace bk_http_ota
}  // namespace esphome
