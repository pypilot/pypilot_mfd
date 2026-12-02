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
#include <fstream>
#include <stdexcept>
#include <string>
#include "platform.h"
#include "display.h"

extern "C" void app_main(void);

static void usage()
{
    puts("Usage: pypilot_mfd [options]\n"
         "  --rgb                Render RGB332 800x480 in a window\n"
         "  --mono               Render JLX 256x160 in a window\n"
         "  --headless           With --rgb or --mono, render without a window\n"
         "  --pypilot-service    Dashboard-first web service; no LCD, pypilot inputs only\n"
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
         "  --no-mdns            Disable automatic service discovery\n"
         "  --no-network         Disable all network connections and discovery\n"
         "  --no-sound           Disable the sound-card buzzer\n"
         "  --trace-data         Log accepted instrument values and their sources\n"
         "  --trace-io           Log simulated output changes and buzzer requests\n"
         "  --data-dir PATH      Override shared ~/.pypilot_mfd settings/history\n"
         "  --run-for SECONDS    Exit after this duration\n"
         "  --frames NUMBER      Exit after this many rendered UI frames\n"
         "  --screenshot FILE    Save the final native-resolution image as PPM\n"
         "  --dashboard-page LETTER  Start on an enabled dashboard page (e.g. A or Z)\n"
         "  --dump-dashboard FILE  Save LCD dashboard cell rectangles as JSON\n"
         "  --export-native-pages FILE  Export original page definitions for this orientation\n"
         "  --square-layout     Use a 1.1:1 page area for layout testing/export\n"
         "  --help               Show this help\n\n"
         "Without --rgb or --mono, no LCD framebuffer is allocated or rendered.\n"
         "The console, networking, history, alarms and web server still run.\n\n"
         "Window keys: 1/Space power, 2/Down down, 3/Enter menu, 4/Up up.\n"
         "Hold Menu to enter/leave the menu; short press selects/scales.\n"
         "Escape or Q closes the window. The terminal remains the UART0 console.\n"
         "Stdin accepts commands and NMEA ($ or !); EOF leaves the application running.");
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
#ifdef LINUX_STATIC_SERVICE
        pypilot_service_mode = true;
#endif
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() {
                if (++i == argc) throw std::runtime_error("Missing value for " + arg);
                return argv[i];
            };
            if (arg == "--help" || arg == "-h") { usage(); return 0; }
            else if (arg == "--rgb") { host_options.render_display = true; host_options.rgb = true; }
            else if (arg == "--mono") { host_options.render_display = true; host_options.rgb = false; }
            else if (arg == "--headless") host_options.headless = true;
            else if (arg == "--pypilot-service") pypilot_service_mode = true;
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
            } else if (arg == "--frames") {
                double frames = number(next());
                if (frames < 1 || frames > 1000000 || frames != int(frames))
                    throw std::runtime_error("--frames must be an integer in 1..1000000");
                host_options.frames = int(frames);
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
            else if (arg == "--dashboard-page") host_options.dashboard_page = next();
            else if (arg == "--export-native-pages") host_options.native_export = std::filesystem::absolute(next());
            else if (arg == "--square-layout") host_options.square_layout = true;
            else if (arg == "--dump-dashboard") host_options.dashboard_dump = std::filesystem::absolute(next());
            else if (arg == "--no-sound") host_options.sound = false;
            else if (arg == "--trace-data") host_options.trace_data = true;
            else if (arg == "--trace-io") host_options.trace_io = true;
            else if (arg == "--demo") host_options.demo = true;
            else if (arg == "--menu") host_options.start_menu = true;
            else throw std::runtime_error("Unknown option: " + arg);
        }
        if (pypilot_service_mode) {
            if (host_options.render_display)
                throw std::runtime_error("--pypilot-service cannot be combined with --rgb or --mono");
            if (!host_options.signalk_host.empty() || !host_options.nmea_host.empty())
                throw std::runtime_error("--pypilot-service supports pypilot inputs only; use --pypilot HOST|auto");
            host_options.sound = false;
#ifdef LINUX_STATIC_SERVICE
            if (host_options.pypilot_host == "auto")
                throw std::runtime_error("The static service uses a fixed pypilot address. Omit --pypilot for localhost, or specify the address.");
            host_options.mdns = false;
#endif
        }
        if (!host_options.render_display &&
            (host_options.frames || !host_options.screenshot.empty() ||
             !host_options.dashboard_dump.empty() || !host_options.native_export.empty() ||
             host_options.square_layout ||
             !host_options.dashboard_page.empty() || host_options.start_menu ||
             host_options.scale || host_options.rotation >= 0))
            throw std::runtime_error("LCD options require --rgb or --mono (add --headless to render without a window)");
        linux_initialize(argc, argv);
        app_main();
        if (!host_options.screenshot.empty())
            linux_write_screenshot(host_options.screenshot);
        if (!host_options.dashboard_dump.empty()) {
            std::ofstream file(host_options.dashboard_dump);
            file << display_dashboard_geometry() << '\n';
            if (!file) throw std::runtime_error("Could not write dashboard geometry");
        }
        if (!host_options.native_export.empty()) {
            std::ofstream file(host_options.native_export);
            file << display_builtin_layouts() << '\n';
            if (!file) throw std::runtime_error("Could not export native page layouts");
        }
        linux_shutdown();
        return 0;
    } catch (const std::exception &error) {
        linux_shutdown();
        std::fprintf(stderr, "pypilot_mfd: %s\n", error.what());
        return 1;
    }
}
