/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include "platform.h"

extern "C" void app_main(void);

static void usage()
{
    puts("Usage: pypilot_mfd [options]\n"
         "  --display rgb|mono   RGB332 800x480 (default) or JLX 256x160\n"
         "  --scale NUMBER       Window pixel scale (default: RGB 1, mono 3)\n"
         "  --rotation 0..3      Initial UI rotation\n"
         "  --menu               Start in the actual menu\n"
         "  --demo               Generate changing instrument readings\n"
         "  --pypilot HOST|auto  Use this pypilot (or discover it), including NMEA\n"
         "  --signalk HOST[:PORT]|auto  Receive Signal K (default port 3000)\n"
         "  --nmea HOST[:PORT]   Receive NMEA over TCP (default port 10110)\n"
         "  --web-port PORT      HTTP/WebSocket port (default 9000; 0 chooses a free port)\n"
         "  --web-bind ADDRESS   Listen address (default 0.0.0.0; use 127.0.0.1 for localhost)\n"
         "  --no-web             Disable the HTTP/WebSocket server\n"
         "  --no-mdns           Disable automatic service discovery\n"
         "  --no-network        Disable all network connections and discovery\n"
         "  --no-sound           Disable the sound-card buzzer\n"
         "  --trace-data         Log accepted instrument values and their sources\n"
         "  --trace-io           Log simulated output changes and buzzer requests\n"
         "  --data-dir PATH      Separate settings/history directory\n"
         "  --headless           Render without a window (for automated checks)\n"
         "  --run-for SECONDS    Exit after this duration\n"
         "  --screenshot FILE    Save the final native-resolution image as PPM\n"
         "  --help               Show this help\n\n"
         "Window keys: 1/Space power, 2/Down down, 3/Enter menu, 4/Up up.\n"
         "Hold Menu to enter/leave the menu; short press selects/scales.\n"
         "Escape or Q closes the window. The terminal remains the UART0 console.\n"
         "Stdin accepts commands and NMEA ($ or !); EOF leaves the UI running.");
}

static double number(const char *text)
{
    char *end;
    double value = std::strtod(text, &end);
    if (end == text || *end || !std::isfinite(value))
        throw std::runtime_error(std::string("Invalid number: ") + text);
    return value;
}

int main(int argc, char **argv)
{
    try {
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() {
                if (++i == argc) throw std::runtime_error("Missing value for " + arg);
                return argv[i];
            };
            if (arg == "--help" || arg == "-h") { usage(); return 0; }
            else if (arg == "--display") {
                std::string display = next();
                if (display != "rgb" && display != "mono")
                    throw std::runtime_error("--display must be rgb or mono");
                host_options.rgb = display == "rgb";
            } else if (arg == "--rgb") host_options.rgb = true;
            else if (arg == "--mono") host_options.rgb = false;
            else if (arg == "--scale") {
                host_options.scale = number(next());
                if (host_options.scale < .25 || host_options.scale > 8)
                    throw std::runtime_error("--scale must be between 0.25 and 8");
            } else if (arg == "--rotation") {
                double rotation = number(next());
                if (rotation < 0 || rotation > 3 || rotation != int(rotation))
                    throw std::runtime_error("--rotation must be 0, 1, 2 or 3");
                host_options.rotation = int(rotation);
            } else if (arg == "--run-for") {
                host_options.run_for = number(next());
                if (host_options.run_for <= 0)
                    throw std::runtime_error("--run-for must be positive");
            } else if (arg == "--data-dir") host_options.data_dir = std::filesystem::absolute(next());
            else if (arg == "--pypilot") host_options.pypilot_host = next();
            else if (arg == "--signalk") {
                host_options.signalk_host = next();
                auto colon = host_options.signalk_host.find(':');
                if (colon != std::string::npos) {
                    double port = number(host_options.signalk_host.substr(colon + 1).c_str());
                    if (port < 1 || port > 65535 || port != int(port)) throw std::runtime_error("Invalid Signal K port");
                    host_options.signalk_port = int(port);
                    host_options.signalk_host.resize(colon);
                }
                if (host_options.signalk_host.empty()) throw std::runtime_error("Missing Signal K host");
            }
            else if (arg == "--nmea") {
                host_options.nmea_host = next();
                auto colon = host_options.nmea_host.find(':');
                if (colon != std::string::npos) {
                    double port = number(host_options.nmea_host.substr(colon + 1).c_str());
                    if (port < 1 || port > 65535 || port != int(port))
                        throw std::runtime_error("NMEA port must be 1..65535");
                    host_options.nmea_port = int(port);
                    host_options.nmea_host.resize(colon);
                }
                if (host_options.nmea_host.empty()) throw std::runtime_error("Missing NMEA host");
            }
            else if (arg == "--web-port") {
                double port = number(next());
                if (port < 0 || port > 65535 || port != int(port)) throw std::runtime_error("Web port must be 0..65535");
                host_options.web_port = int(port);
            }
            else if (arg == "--web-bind") host_options.web_bind = next();
            else if (arg == "--no-web") host_options.web = false;
            else if (arg == "--no-mdns") host_options.mdns = false;
            else if (arg == "--no-network") host_options.network = false;
            else if (arg == "--screenshot") host_options.screenshot = std::filesystem::absolute(next());
            else if (arg == "--no-sound") host_options.sound = false;
            else if (arg == "--trace-data") host_options.trace_data = true;
            else if (arg == "--trace-io") host_options.trace_io = true;
            else if (arg == "--demo") host_options.demo = true;
            else if (arg == "--menu") host_options.start_menu = true;
            else if (arg == "--headless") host_options.headless = true;
            else throw std::runtime_error("Unknown option: " + arg);
        }
        linux_initialize(argc, argv);
        app_main();
        if (!host_options.screenshot.empty())
            linux_write_screenshot(host_options.screenshot);
        linux_shutdown();
        return 0;
    } catch (const std::exception &error) {
        linux_shutdown();
        std::fprintf(stderr, "pypilot_mfd: %s\n", error.what());
        return 1;
    }
}
