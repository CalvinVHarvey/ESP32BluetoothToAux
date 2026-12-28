#include <EspBleClassic.h>
#include <PCMFlow.h>
#include <PCMFlowBluetooth.h>
#include "driver/i2s.h"
#include <Preferences.h>

EspBleClassic classic;
EspBleA2dpSinkAdapter a2dp;
PCMFlow audio;

static constexpr uint32_t kOutputRate = 44100;
static constexpr uint8_t kOutputChannels = 2;

static uint32_t lastReport = 0;
static uint64_t totalFrames = 0;
static long peak = 0;
static bool pipelineStarted = false;
static PCMFormat pipelineInputFormat;
static bool connected = false;

static bool sameFormat(const PCMFormat &a, const PCMFormat &b)
{
    return a.sampleRate == b.sampleRate &&
           a.channels == b.channels &&
           a.bitsPerSample == b.bitsPerSample;
}

//I2S Driver Setup
i2s_chan_handle_t tx_handle;
Preferences prefs;

void setupI2S() {
  // 1. Configure I2S driver parameters
  i2s_config_t i2s_config = {
      .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
      .sample_rate = 44100,
      .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
      .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
      .communication_format = I2S_COMM_FORMAT_STAND_I2S,
      .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
      .dma_buf_count = 8,
      .dma_buf_len = 64,
      .use_apll = false,
      .tx_desc_auto_clear = true 
  };

  // 2. Configure GPIO pins
  i2s_pin_config_t pin_config = {
      .bck_io_num = 26,                  // Bit Clock (BCK / BCLK)
      .ws_io_num = 25,                   // Word Select (WS / LRCK / WSEL)
      .data_out_num = 27,                // Data Out (connects to DAC DIN)
      .data_in_num = I2S_PIN_NO_CHANGE   // Unused for playback
  };

  // 3. Install driver and apply pin mapping
  i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pin_config);
}

void setup()
{
    prefs.begin("devices", false);
    Serial.begin(115200);
    delay(5000);
    Serial.println("A2dpSinkWithPCMFlow");

    EspBleClassicConfig config;
    config.deviceName = "ESP32_Audio_To_Aux"; // Set Classic BT name here
    config.visibility = EspBleClassicVisibility::ConnectableDiscoverable;

    //Begin Bluetooth and a2dp sink for bluetooth audio handling
    if (!classic.begin(config) || !classic.a2dpSink().begin()) {
        Serial.println("Bluetooth start failed");
        return;
    }
    if (!a2dp.begin(classic.a2dpSink())) {
        Serial.println("a2dp adapter begin() failed");
        return;
    }

    // PCMFlow has no default output format and latches the failure if the
    // first pump() finds one missing, so set it before anything runs.
    PCMFormat out;
    out.sampleRate = kOutputRate;
    out.channels = kOutputChannels;
    out.bitsPerSample = 16;
    audio.setOutputFormat(out);
    setupI2S();

    classic.setPageTimeout(1500);
    Serial.println("Ready — pair with this device and play audio.");
    if (prefs.isKey("topDevice")) {
      String savedMac = prefs.getString("topDevice", "");
      Serial.printf("Found saved MAC: %s\n", savedMac.c_str());
      delay(100);
      classic.a2dpSink().connect(savedMac.c_str());
    } else {
      Serial.println("No MAC address saved yet.");
    }
    pinMode(15, INPUT);
    prefs.end();
}

void loop()
{
    classic.update();   
    a2dp.update();      

    if (a2dp.isReady() &&
        (!pipelineStarted || !sameFormat(pipelineInputFormat, a2dp.format()))) {
        pipelineInputFormat = a2dp.format();
        audio.setInputSource(a2dp);
        pipelineStarted = true;
    }

    // Bluetooth Handling
    classic.a2dpSink().onConnected([](const EspBleClassicA2dpConnection &conn) {
      Serial.printf("Connected to: %s (MTU: %u)\n", conn.peerAddress.c_str(), conn.mediaMtu);
      prefs.begin("devices", false);
      prefs.putString("topDevice", conn.peerAddress.c_str());
      classic.setVisibility(EspBleClassicVisibility::ConnectableDiscoverable);
      connected = true;
      prefs.end();
    });
    classic.a2dpSink().onDisconnected([](const EspBleClassicA2dpConnection &conn) { 
      Serial.println("Device Disconnection Registered. ");
      connected = false;
    });

    // Disconnect Button Handling
    if (digitalRead(15) && connected) {
      classic.a2dpSink().disconnect();
      Serial.println("Bluetooth Disconnected. Through button.");
      connected = false;
    }

    // Audio Handling
    if (pipelineStarted) 
    { 
      audio.pump();
      int16_t pcm[256 * 2];
      size_t got = 0;

      while ((got = audio.readFrames(pcm, 256)) > 0) {
        size_t i2s_bytes_write = 0;
        i2s_write(I2S_NUM_0, pcm, audio.bytesForFrames(got), &i2s_bytes_write, 100);
      }  
    }
}
