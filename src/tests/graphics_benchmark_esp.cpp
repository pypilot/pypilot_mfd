/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "graphics_benchmark.h"
#include "text_benchmark.h"
#include "settings.h"
#include "hardware.h"
#include "Arduino.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern uint8_t *framebuffer;

// Called only in the opt-in benchmark firmware, after Arduino/extio setup.
// Never loads/stores settings or starts networking. Uses the normal display
// driver and allocation so RGB scanout/PSRAM contention remains representative.
void graphics_benchmark_firmware()
{
    settings.color_scheme="dark";
    draw_setup(0);
    if (hardware.backlight>=0) {
        if (ledcAttachChannel(hardware.backlight,200,10,3)) ledcWriteChannel(3,160);
    }
    draw_clear(true); draw_color(TEXT_COLOR);
    // Park scanout on a different buffer before timing the drawing buffer.
    // The production driver's triple-buffer handling is used without changes.
    draw_send_buffer(); vTaskDelay(pdMS_TO_TICKS(100));
    printf("\nMFD graphics benchmark: %s %dx%d, %s\n",
           hardware_is_rgb()?"RGB332":"mono 2bpp",hardware.width,hardware.height,
           graphics_benchmark_clock_name());
    printf("CPU %u MHz, framebuffer %s, free internal RAM %u, free PSRAM %u\n",
           unsigned(getCpuFrequencyMhz()),esp_ptr_external_ram(framebuffer)?"PSRAM":"internal RAM",
           unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    printf("Median of 5 batches; clears, geometry preparation, and display submission excluded.\n");
    printf("Thick lines: scene,width,pixels_us,triangles_us,scanlines_us\n");
    for (int scene=0; scene<6; ++scene) for (int width=1; width<=10; ++width) {
        thick_benchmark_case cases[3]; graphics_benchmark_job jobs[3];double us[3];
        const auto line=graphics_benchmark_line(hardware.width,hardware.height,scene);
        for (int method=0; method<3; ++method) {
            cases[method]={draw_thick_line_implementation(thick_line_method(method)),line,width};
            jobs[method]={graphics_benchmark_thick_draw,&cases[method]};
        }
        graphics_benchmark_measure(jobs,3,us);
        printf("%s,%d,%.3f,%.3f,%.3f\n",benchmark_line_names[scene],width,us[0],us[1],us[2]);
    }
    printf("Subpixel comparison:\n");
    graphics_subpixel_benchmark(stdout);
    printf("Moving text (12.3, warm glyph caches/workspace):\n");
    for(int rotation=0;rotation<2;++rotation) {
        graphics_text_benchmark(stdout,{},rotation);
        graphics_text_cache_benchmark(stdout,{},rotation);
    }
    printf("Benchmarks complete. Alternating shape/text previews every 30 seconds.\n");
    const int64_t start=esp_timer_get_time();
    for (;;) {
        const float angle=float((esp_timer_get_time()-start)%72000000)*(.0872664626f/1000000);
        if(((esp_timer_get_time()-start)/30000000)%2)
            graphics_text_preview(angle,true,hardware_is_rgb()?42:18,"Wind 12.3");
        else graphics_subpixel_preview(angle);
        draw_send_buffer();
        vTaskDelay(pdMS_TO_TICKS(33));
    }
}
