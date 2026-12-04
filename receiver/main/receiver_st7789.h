#pragma once

#include <LovyanGFX.hpp>
#include <driver/gpio.h>

// J3 on the ESP32-C6 receiver board. The NiceRF module shares the SPI bus.
class ReceiverST7789 : public lgfx::LGFX_Device {
    lgfx::Bus_SPI bus;
    lgfx::Panel_ST7789 lcd;

public:
    static constexpr gpio_num_t backlight = GPIO_NUM_3;
    static constexpr gpio_num_t radio_cs = GPIO_NUM_18;

    ReceiverST7789() {
        auto spi = bus.config();
        spi.spi_host = SPI2_HOST;
        spi.freq_write = 20000000;
        spi.pin_sclk = GPIO_NUM_21;
        spi.pin_mosi = GPIO_NUM_19;
        spi.pin_miso = GPIO_NUM_20;
        spi.pin_dc = GPIO_NUM_22;
        bus.config(spi);
        lcd.setBus(&bus);

        auto panel = lcd.config();
        panel.pin_cs = GPIO_NUM_15;
        panel.pin_rst = GPIO_NUM_23;
        panel.panel_width = 240;
        panel.panel_height = 320;
        panel.readable = false;
        panel.rgb_order = true;
        panel.invert = true;
        lcd.config(panel);
        setPanel(&lcd);
    }
};
