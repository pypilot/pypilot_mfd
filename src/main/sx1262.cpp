// Receive-only NiceRF LoRa1262-915TCXO on the LCD SPI bus.
#include "sx1262.h"
#include "ism_wind.h"
#include "sensors.h"

#include <initializer_list>
#include <cstring>
#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#ifdef CONFIG_IDF_TARGET_ESP32C6
#include <driver/spi_master.h>
#else
#include <SPI.h>
#include "hardware.h"
#endif

namespace {
constexpr char tag[] = "sx1262";
#ifdef CONFIG_IDF_TARGET_ESP32C6
constexpr gpio_num_t cs = GPIO_NUM_18, reset = GPIO_NUM_10, busy = GPIO_NUM_1, dio1 = GPIO_NUM_11;
spi_device_handle_t radio;
#else
constexpr gpio_num_t cs = GPIO_NUM_8, reset = GPIO_NUM_18, busy = GPIO_NUM_46, dio1 = GPIO_NUM_47;
#endif
constexpr unsigned payload_size = ism_wind::packet_size - 2; // UID bytes matched by sync detector
bool receiving;
uint8_t next_offset;
int64_t last_read;

bool transfer(const uint8_t *tx, uint8_t *rx, size_t len)
{
    const int64_t deadline = esp_timer_get_time() + 20000;
    while (gpio_get_level(busy)) {
        if (esp_timer_get_time() >= deadline) return false;
        esp_rom_delay_us(20);
    }
#ifdef CONFIG_IDF_TARGET_ESP32C6
    spi_transaction_t t{};
    t.length = len * 8;
    t.tx_buffer = tx;
    t.rx_buffer = rx;
    return spi_device_polling_transmit(radio, &t) == ESP_OK;
#else
    SPI.beginTransaction(SPISettings(1000000, SPI_MSBFIRST, SPI_MODE0));
    gpio_set_level(cs, 0);
    SPI.transferBytes(tx, rx, len);
    gpio_set_level(cs, 1);
    SPI.endTransaction();
    return true;
#endif
}

bool command(std::initializer_list<uint8_t> bytes)
{
    return transfer(bytes.begin(), nullptr, bytes.size());
}

bool start_rx()
{
    // Configure the module's internal RF switch and TCXO before calibration.
    if (!command({0x80, 0x00}) ||                        // standby RC
        !command({0x9d, 0x01}) ||                        // DIO2 RF switch
        !command({0x97, 0x04, 0x00, 0x01, 0x40}) ||      // DIO3 TCXO, 2.7 V, 5 ms
        !command({0x89, 0x7f}) ||                        // calibrate
        !command({0x98, 0xe1, 0xe9}) ||                  // image calibration, 900 MHz band
        !command({0x8a, 0x00}) ||                        // GFSK packet engine
        !command({0x86, 0x38, 0x50, 0x00, 0x00}) ||      // 901 MHz
        !command({0x8b, 0x00, 0x10, 0x00, 0x00, 0x09, 0x02, 0x00, 0x00}) ||
        // 250 kbit/s, no shaping, 467 kHz bandwidth, 125 kHz deviation.
        !command({0x8c, 0x00, 0x20, 0x04, 0x10, 0x00, 0x00, payload_size, 0x01, 0x00}) ||
        !command({0x0d, 0x06, 0xc0, uint8_t(ism_wind::sensor_uid), uint8_t(ism_wind::sensor_uid >> 8)}) ||
        !command({0x0d, 0x08, 0xac, 0x96}) ||            // boosted RX gain
        !command({0x8f, 0x00, 0x00}) ||                  // entire 256-byte buffer for RX
        !command({0x08, 0, 2, 0, 2, 0, 0, 0, 0}) ||    // RxDone on DIO1
        !command({0x02, 0xff, 0xff})) return false;

    uint8_t read_sync[] = {0x1d, 0x06, 0xc0, 0, 0, 0};
    uint8_t sync[sizeof read_sync]{};
    if (!transfer(read_sync, sync, sizeof sync) ||
        (sync[4] | (sync[5] << 8)) != ism_wind::sensor_uid) {
        ESP_LOGW(tag, "Sync register readback %02x %02x", sync[4], sync[5]);
        return false;
    }
    return command({0x82, 0xff, 0xff, 0xff});            // continuous receive
}
}

void sx1262_setup()
{
#ifdef CONFIG_IDF_TARGET_ESP32S3
    if (hardware.display != display_driver::jlx256160) return;
#endif
    gpio_set_level(cs, 1);
    gpio_set_direction(cs, GPIO_MODE_OUTPUT);
    gpio_set_direction(busy, GPIO_MODE_INPUT);
    gpio_set_direction(dio1, GPIO_MODE_INPUT);
    gpio_set_level(reset, 0);
    gpio_set_direction(reset, GPIO_MODE_OUTPUT);
    esp_rom_delay_us(200);
    gpio_set_level(reset, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
#ifdef CONFIG_IDF_TARGET_ESP32C6
    // The ST7789 has already initialized SPI2 with SCK21/MOSI19/MISO20.
    spi_device_interface_config_t dev{};
    dev.clock_speed_hz = 1000000;
    dev.spics_io_num = cs;
    dev.queue_size = 1;
    if (spi_bus_add_device(SPI2_HOST, &dev, &radio) != ESP_OK) {
        ESP_LOGW(tag, "Could not attach to LCD SPI bus");
        return;
    }
#endif
    receiving = start_rx();
    last_read = esp_timer_get_time();
    if (receiving) ESP_LOGI(tag, "Listening at 901 MHz for %04x", ism_wind::sensor_uid);
    else ESP_LOGW(tag, "Radio initialization failed");
}

void sx1262_poll()
{
    if (!receiving || !gpio_get_level(dio1)) return;
    // Clear before taking the snapshot so a later packet can assert DIO1 again.
    if (!command({0x02, 0x00, 0x02})) return;
    const uint8_t get_status[] = {0x13, 0, 0, 0};
    uint8_t status[4]{};
    if (!transfer(get_status, status, sizeof status) || status[2] != payload_size) return;

    uint8_t latest = status[3];
    uint8_t end = latest + payload_size;
    unsigned available = uint8_t(end - next_offset);
    int64_t now = esp_timer_get_time();
    if (available % payload_size || now - last_read >= 2500000) {
        // Lost position (e.g. a long stall or new reception after an idle interval).
        next_offset = latest;
        available = payload_size;
    }
    last_read = now;
    for (; available; available -= payload_size) {
        uint8_t read_fifo[3 + payload_size] = {0x1e, next_offset, 0};
        uint8_t fifo[sizeof read_fifo];
        if (!transfer(read_fifo, fifo, sizeof fifo)) return;
        next_offset += payload_size;
        ism_wind::Packet packet{uint8_t(ism_wind::sensor_uid), uint8_t(ism_wind::sensor_uid >> 8)};
        std::memcpy(packet.data() + 2, fifo + 3, payload_size);
        ism_wind::Sample wind;
        if (!ism_wind::decode(packet, wind)) continue;

        float rssi_dbm = NAN;
        if (available == payload_size) {
            // GetPacketStatus holds RssiAvg for the latest completed FSK payload.
            // A new RxDone since our snapshot means the reading may belong to its successor.
            const uint8_t get_packet_status[] = {0x14, 0, 0, 0, 0};
            uint8_t packet_status[sizeof get_packet_status];
            if (transfer(get_packet_status, packet_status, sizeof packet_status) &&
                (packet_status[2] & 0x02) && !gpio_get_level(dio1))
                rssi_dbm = -0.5f * packet_status[4];
        }
        sensors_ism_wind_update(ism_wind::sensor_uid, wind.direction, wind.knots, wind.ax, wind.ay, rssi_dbm);
    }
}
