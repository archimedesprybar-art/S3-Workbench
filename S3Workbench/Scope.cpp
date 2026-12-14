#include "Scope.h"
#include <esp_adc/adc_continuous.h>
#include <esp32-hal-periman.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <new>

namespace {
constexpr int samples = 1024;
struct Capture {
  uint16_t a[samples], b[samples];
  uint8_t pin, ref;
  uint32_t rate;
};
std::unique_ptr<Capture> latest;
String summary;
uint32_t revision = 0;
esp_err_t acquire(Capture& c, const char*& stage) {
  const int channels = c.ref ? 2 : 1;
  stage = "mapping input";
  adc_digi_pattern_config_t pattern[2]{};
  for (int i = 0; i < channels; ++i) {
    adc_unit_t unit;
    adc_channel_t channel;
    if (adc_continuous_io_to_channel(i ? c.ref : c.pin, &unit, &channel) != ESP_OK || unit != ADC_UNIT_1)
      return ESP_ERR_INVALID_ARG;
    pattern[i].unit = unit;
    pattern[i].channel = channel;
    pattern[i].atten = ADC_ATTEN_DB_12;
    pattern[i].bit_width = 12;
  }
  // Release Arduino's one-shot ADC1 owner. Its next ordinary reading reacquires
  // the configured channel. No HTTP snapshot can run mid-capture.
  stage = "releasing single-read ADC";
  for (int pin = 1; pin <= 10; ++pin)
    if (perimanGetPinBusType(pin) == ESP32_BUS_TYPE_ADC_ONESHOT && !perimanClearPinBus(pin))
      return ESP_ERR_INVALID_STATE;

  adc_continuous_handle_cfg_t pool{};
  pool.conv_frame_size = 256;
  // Keep the oldest frames. Even if Wi-Fi delays the reader until the pool
  // fills, the whole requested burst plus startup and alignment fit in it.
  pool.max_store_buf_size = samples * channels * sizeof(adc_digi_output_data_t) + 2 * pool.conv_frame_size;
  pool.flags.flush_pool = false;
  adc_continuous_handle_t adc = nullptr;
  stage = "allocating DMA";
  esp_err_t err = adc_continuous_new_handle(&pool, &adc);
  if (err != ESP_OK) return err;
  adc_continuous_config_t config{};
  config.adc_pattern = pattern;
  config.pattern_num = channels;
  config.sample_freq_hz = c.rate;
  config.conv_mode = ADC_CONV_SINGLE_UNIT_1;
  config.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
  stage = "configuring sample rate";
  err = adc_continuous_config(adc, &config);
  if (err == ESP_OK) {
    stage = "starting DMA";
    err = adc_continuous_start(adc);
  }
  if (err == ESP_OK) {
    adc_digi_output_data_t frame[64];
    int n = 0;
    unsigned warmup = pool.conv_frame_size / sizeof(frame[0]);
    bool aligned = false;
    const uint32_t start = millis();
    while (n < samples * channels && err == ESP_OK) {
      uint32_t bytes = 0;
      stage = "reading DMA";
      err = adc_continuous_read(adc, reinterpret_cast<uint8_t*>(frame), sizeof(frame), &bytes, 100);
      if (millis() - start > 600) err = ESP_ERR_TIMEOUT;
      if (err != ESP_OK) break;
      for (unsigned j = 0; j < bytes / sizeof(frame[0]) && n < samples * channels; ++j) {
        if (warmup) { --warmup; continue; }
        const auto& r = frame[j].type2;
        const int p = n % channels;
        if (r.unit != ADC_UNIT_1 || r.channel != pattern[p].channel) {
          if (!aligned && channels == 2 && r.unit == ADC_UNIT_1 && r.channel == pattern[1].channel) {
            aligned = true;  // A frame may start on B. Only one leading B is valid.
            continue;
          }
          stage = "checking channel order";
          err = ESP_ERR_INVALID_RESPONSE;
          break;
        }
        aligned = true;
        (p ? c.b : c.a)[n / channels] = r.data;
        ++n;
      }
    }
    const esp_err_t stopped = adc_continuous_stop(adc);
    if (err == ESP_OK) { stage = "stopping DMA"; err = stopped; }
  }
  const esp_err_t freed = adc_continuous_deinit(adc);
  if (err == ESP_OK) stage = "releasing DMA";
  return err == ESP_OK ? freed : err;
}

// Hann-windowed radix-2 FFT. Retain the unique real-signal magnitudes in re.
void spectrum(const uint16_t* x, double mean, float* re, float* im) {
  constexpr float tau = 6.28318530718f;
  for (int i = 0; i < samples; ++i) {
    re[i] = (x[i] - mean) * (0.5f - 0.5f * cosf(tau * i / (samples - 1)));
    im[i] = 0;
  }
  for (int i = 1, j = 0; i < samples; ++i) {
    int bit = samples / 2;
    while (j & bit) { j ^= bit; bit >>= 1; }
    j ^= bit;
    if (i < j) std::swap(re[i], re[j]);
  }
  for (int width = 2; width <= samples; width *= 2) {
    const int half = width / 2;
    const float sr = cosf(-tau / width), si = sinf(-tau / width);
    for (int start = 0; start < samples; start += width) {
      float wr = 1, wi = 0;
      for (int k = start; k < start + half; ++k) {
        const float r = wr * re[k + half] - wi * im[k + half];
        const float v = wr * im[k + half] + wi * re[k + half];
        re[k + half] = re[k] - r; im[k + half] = im[k] - v;
        re[k] += r; im[k] += v;
        const float next = wr * sr - wi * si;
        wi = wr * si + wi * sr; wr = next;
      }
    }
  }
  for (int k = 0; k <= samples / 2; ++k) re[k] = hypotf(re[k], im[k]);
}

String metric(double x, int decimals) { return std::isfinite(x) ? String(x, decimals) : String("null"); }

// Hann-windowed FFT peak, 10-90% AC energy span and normalized channel correlation.
bool analyze(const Capture& c, String& out, ScopeReading* reading) {
  std::unique_ptr<float[]> work(new (std::nothrow) float[2 * samples]);
  if (!work || !out.reserve(1600)) return false;
  const double fs = double(c.rate) / (c.ref ? 2 : 1);
  double mean = 0, meanB = 0;
  uint16_t low = 4095, high = 0;
  int clippedLow = 0, clippedHigh = 0;
  for (int i = 0; i < samples; ++i) {
    mean += c.a[i];
    clippedLow += c.a[i] == 0;
    clippedHigh += c.a[i] == 4095;
    if (c.ref) meanB += c.b[i];
    low = std::min(low, c.a[i]); high = std::max(high, c.a[i]);
  }
  mean /= samples; meanB /= samples;
  double energy = 0, energyB = 0, cross = 0;
  for (int i = 0; i < samples; ++i) {
    const double a = c.a[i] - mean, b = c.ref ? c.b[i] - meanB : 0;
    energy += a*a; energyB += b*b; cross += a*b;
  }
  double tone = NAN, share = NAN, spanMs = NAN;
  // Ignore ripple as a carrier when almost the entire record is pinned to
  // one ADC rail. A rail-to-rail square wave still gets normal FFT analysis.
  const bool pinnedHigh = low > 3583 && clippedHigh >= samples * 0.90;
  const bool pinnedLow = high < 512 && clippedLow >= samples * 0.90;
  if (energy > 0) {
    double sum = 0;
    int lo = -1;
    for (int i = 0; i < samples; ++i) {
      const double a = c.a[i] - mean;
      sum += a*a;
      if (lo < 0 && sum >= energy * 0.1) lo = i;
      if (sum >= energy * 0.9) { spanMs = (i - lo) * 1000.0 / fs; break; }
    }
    float* mag = work.get();
    spectrum(c.a, mean, mag, mag + samples);
    int k = 1;
    double total = mag[0];
    for (int i = 1; i <= samples / 2; ++i) {
      total += mag[i];
      if (mag[i] > mag[k]) k = i;
    }
    if (mag[k] > 0) {
      double delta = 0;
      if (k < samples / 2) {
        const double a = log(std::max(mag[k-1], 1e-30f)), b = log(mag[k]), d = log(std::max(mag[k+1], 1e-30f));
        const double curvature = a - 2*b + d;
        if (fabs(curvature) > 1e-30) delta = std::clamp(0.5 * (a-d) / curvature, -0.5, 0.5);
      }
      if (!pinnedHigh && !pinnedLow) tone = (k + delta) * fs / samples;
      share = mag[k] / total;
    }
  }
  if (reading) *reading = {float(tone), std::isfinite(tone) && high-low >= 256 && share >= 0.05};
  out = "{\"revision\":" + String(revision + 1) + ",\"pin\":" + String(c.pin) + ",\"ref\":" + String(c.ref);
  out += ",\"count\":" + String(samples) + ",\"rate\":" + String(fs, 2) + ",\"low\":" + String(low) + ",\"high\":" + String(high);
  out += ",\"tone\":" + metric(tone, 3) + ",\"share\":" + metric(share, 6) + ",\"spanMs\":" + metric(spanMs, 5);
  out += ",\"signal\":\"";
  out += pinnedHigh ? "upperRail" : pinnedLow ? "lowerRail" : !energy ? "constant" : "varying";
  out += "\"";
  out += ",\"correlation\":" + metric(energy && energyB ? std::clamp(cross / sqrt(energy * energyB), -1.0, 1.0) : NAN, 5);
  out += ",\"trace\":[";
  for (int i = 0; i < 128; ++i) { if (i) out += ','; out += c.a[i]; }
  out += "]}";
  return true;
}
}

int captureScope(uint8_t signal, uint8_t ref, uint32_t rate, const char*& why, ScopeReading* reading) {
  if (!(rate == 10000 || rate == 50000 || rate == 83333)) { why = "Unsupported ADC rate."; return 400; }
  std::unique_ptr<Capture> next(new (std::nothrow) Capture);
  if (!next) { why = "Insufficient capture memory."; return 503; }
  next->pin = signal; next->ref = ref; next->rate = rate;
  const char* stage;
  const esp_err_t err = acquire(*next, stage);
  if (err != ESP_OK) {
    static char message[128];  // Scope commands run on the same server task.
    snprintf(message, sizeof(message), "GPIO%u ADC failed while %s at %lu samples/s (%s).",
             signal, stage, (unsigned long)rate, esp_err_to_name(err));
    Serial.println(message);
    why = message; return 503;
  }
  String result;
  if (!analyze(*next, result, reading)) { why = "Insufficient analysis memory."; return 503; }
  latest = std::move(next);
  summary = std::move(result);
  ++revision;
  return 200;
}
uint32_t scopeRevision() { return revision; }
const String& scopeSummary() { return summary; }

void serveScopeCsv(WebServer& server) {
  server.sendHeader("Cache-Control", "no-store");
  if (!latest || server.arg("revision") != String(revision)) {
    server.send(404, "text/plain", "Capture unavailable."); return;
  }
  const Capture& c = *latest;
  String chunk;
  if (!chunk.reserve(2300)) { server.send(503, "text/plain", "Insufficient memory."); return; }
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/plain; charset=utf-8", "");
  chunk = "Time A (us),GPIO" + String(c.pin) + " (counts)";
  if (c.ref) chunk += ",Time B (us),GPIO" + String(c.ref) + " (counts)";
  chunk += "\r\n";
  for (int i = 0; i < samples; ++i) {
    const double t = 1e6 * i * (c.ref ? 2 : 1) / c.rate;
    chunk += String(t, 3) + ',' + String(c.a[i]);
    if (c.ref) chunk += ',' + String(t + 1e6 / c.rate, 3) + ',' + String(c.b[i]);
    chunk += "\r\n";
    if (chunk.length() >= 2000) { server.sendContent(chunk); chunk = ""; }
  }
  if (chunk.length()) server.sendContent(chunk);
  server.sendContent("");
}
