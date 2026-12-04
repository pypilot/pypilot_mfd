/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@proton.me>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <errno.h>
#include <math.h>
#include <string.h>

#include <string>
#include "whitespace_tokenizer.h"
#include <unordered_set>

#include <esp_timer.h>
#ifdef __linux__
#include "platform.h"
#else
#include <driver/uart.h>
#endif

#include "linenoise.h"

#include "settings.h"
#include "sensors.h"
#include "display.h"
#include "wireless.h"
#include "serial.h"
#ifdef CONFIG_IDF_TARGET_ESP32S3
#include "usb_host_serial.h"
#include "rs422_serial.h"
#include "usb_serial_protocol.h"
#include "dashboard_layout.h"
#endif
#include "nmea.h"
#include "web.h"

#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include <rapidjson/document.h>
#include <rapidjson/writer.h>
#include <rapidjson/stringbuffer.h>

#include "esp_log.h"
#ifndef __linux__
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_heap_caps.h"

// This macro is what FreeRTOS uses for runtime stats
#ifndef portGET_RUN_TIME_COUNTER_VALUE
#warning "portGET_RUN_TIME_COUNTER_VALUE not defined"
#endif
#endif

#define TAG "serial"

using arg_list = const std::vector<std::string>;

#ifndef __linux__

static void cpu_usage()
{
    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t st[n];

    uint32_t dt_total;
    UBaseType_t got = uxTaskGetSystemState(st, n, &dt_total);
    if (dt_total == 0) dt_total = 1; // avoid divide-by-zero if timer resolution is coarse

    printf("%-16s %10s %8s %8s\n", "Task", "Ticks", "Percent","CPU Core");
    // percent = task_delta / total_delta * 100
    for (UBaseType_t i = 0; i < got; i++) {
        uint32_t dt = st[i].ulRunTimeCounter;
        uint32_t pct_x10 = (uint32_t)((uint64_t)dt * 1000ULL / (uint64_t)dt_total); // 0.1% units
        printf("%-16s %10" PRIu32 " %6" PRIu32 ".%01" PRIu32 "%% ",
               st[i].pcTaskName, dt, pct_x10 / 10, pct_x10 % 10);
        if(st[i].xCoreID > 1)
            printf("0/1\n");
        else
            printf("%d\n", st[i].xCoreID);
    }
}

typedef struct {
    const char *name;
    uint32_t caps;   // heap capability flags
} mem_region_t;

static void print_region(const char *name, uint32_t caps)
{
    multi_heap_info_t info;
    heap_caps_get_info(&info, caps);

    // info.total_free_bytes is free; info.total_allocated_bytes is allocated
    size_t total = info.total_free_bytes + info.total_allocated_bytes;
    size_t freeb = info.total_free_bytes;
    size_t used  = info.total_allocated_bytes;

    double used_pct = (total > 0) ? (100.0 * (double)used / (double)total) : 0.0;

    printf("%-14s total=%7u  used=%7u  free=%7u  used=%5.1f%%  largest_free=%7u\n",
           name,
           (unsigned)total,
           (unsigned)used,
           (unsigned)freeb,
           used_pct,
           (unsigned)info.largest_free_block);
}

void meminfo_print_heap(void)
{
    // Common regions/capabilities. Depending on chip/config, some may be 0.
    const mem_region_t regions[] = {
        { "INTERNAL",  MALLOC_CAP_INTERNAL },
        { "8BIT",      MALLOC_CAP_8BIT     },
        { "DMA",       MALLOC_CAP_DMA      },
        { "SPIRAM",    MALLOC_CAP_SPIRAM   },
        // You can add others like MALLOC_CAP_EXEC, MALLOC_CAP_DEFAULT, etc.
    };

    printf("---- Heap by region ----\n");
    for (size_t i = 0; i < sizeof(regions)/sizeof(regions[0]); i++)
        print_region(regions[i].name, regions[i].caps);

    // Overall (all heaps combined)
    size_t free_heap = esp_get_free_heap_size();
    size_t min_free  = esp_get_minimum_free_heap_size(); // "minimum ever" free heap
    printf("---- Overall ----\n");
    printf("free_heap=%u  min_ever_free_heap=%u\n",
             (unsigned)free_heap, (unsigned)min_free);
}

/*
 * Optional: print stack HWM for all tasks.
 * Note: uxTaskGetSystemState allocates; use with care on very low memory systems.
 */
void meminfo_print_all_task_stack_hwm(void)
{
    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t st[n];

    uint32_t total_run_time = 0;
    UBaseType_t got = uxTaskGetSystemState(st, n, &total_run_time);

    printf("---- Stack HWM (all tasks) ---- runtime: %lu\n", total_run_time);
    for (UBaseType_t i = 0; i < got; i++) {
        size_t free_bytes = (size_t)st[i].usStackHighWaterMark * sizeof(StackType_t);
        printf("%-16s min_ever_free=%6u bytes  prio=%u\n",
               st[i].pcTaskName,
               (unsigned)free_bytes,
               (unsigned)st[i].uxCurrentPriority);
    }
}

static void mem()
{
    meminfo_print_heap();
    meminfo_print_all_task_stack_hwm(); // all tasks (optional)
}

static void print_netif_info(esp_netif_t *netif)
{
    if (!netif) {
        printf("netif is null\n");
        return;
    }

    esp_netif_ip_info_t ip;
    esp_err_t err = esp_netif_get_ip_info(netif, &ip);
    if (err != ESP_OK) {
        printf("esp_netif_get_ip_info failed: %s\n", esp_err_to_name(err));
        return;
    }

    printf("wifi mode : %s\n", ((std::string)settings.wifi_mode).c_str());
    printf("  ip      : " IPSTR "\n", IP2STR(&ip.ip));
    printf("  netmask : " IPSTR "\n", IP2STR(&ip.netmask));
    printf("  gateway : " IPSTR "\n", IP2STR(&ip.gw));
    printf("  up      : %s\n", esp_netif_is_netif_up(netif) ? "yes" : "no");
    printf("  rx bytes: %" PRIu64 "\n", wireless_rx_bytes);
    printf("  tx bytes: %" PRIu64 "\n", wireless_tx_bytes);
    printf("  espnow packets: %" PRIu64 " bytes: %" PRIu64 "\n",
           espnow_message_count, espnow_message_bytes);
}

static void net()
{
    if(settings.wifi_mode == "ap") {
        esp_netif_t *ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
        print_netif_info(ap_netif);
    } else {
        esp_netif_t *sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        print_netif_info(sta_netif);
    }
}

#endif

static void uptime()
{
    uint64_t t = esp_timer_get_time();

    float seconds = t / 1e6;
    int minutes = seconds / 60;
    if(minutes > 0) {
        seconds -= minutes*60;
        int hours = minutes / 60;
        if(hours > 0) {
            minutes -= hours*60;
            int days = hours / 24;
            if(days > 0) {
                hours -= days*24;
                printf("%dd ", days);
            }
            printf("%dh ", hours);
        }   
        printf("%dm ", minutes);
    }
    printf("%.3fs\n", seconds);
}

static bool is_hex_digit(char c)
{
    return (c >= '0' && c <= '9') ||
           (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static bool is_valid_mac(const std::string& mac)
{
    if (mac.size() != 17)
        return false;

    for (int i = 0; i < 17; i++) {
        if ((i % 3) == 2) {
            if (mac[i] != ':')
                return false;
        } else {
            if (!is_hex_digit(mac[i]))
                return false;
        }
    }
    return true;
}

static std::vector<std::string> split_ws(const std::string& s)
{
    std::vector<std::string> out;
    whitespace_tokenizer words(s);
    std::string tok;
    while (words.next(tok))
        out.push_back(tok);
    return out;
}

static bool get_exec(arg_list &args) {
    if (args.size() != 2) { printf("usage: get NAME\n"); return false; }
    std::string value;
    if(!settings_get_string(args[1], value)) {
        printf("failed to get %s\n", args[1].c_str());
        return false;
    }
    printf("%s\n", value.c_str());
    return true;
}

static void get_completion(const arg_list& args, linenoiseCompletions* lc)
{
    if(args.size() > 2)
        return;

    std::unordered_set<std::string> keys = settings_keys();
    for(auto &key : keys)
        if(args.size() == 1 || key.starts_with(args[1]))
            linenoiseAddCompletion(lc, (args[0] + " " + key).c_str());
}

static bool set_exec(arg_list &args) {
    if(args.size() == 2) {
        const auto names = settings_source_options(args[1]);
        if(!names.empty()) {
            printf("usage: set %s SOURCE [SOURCE ...] (or none)\nAllowed sources:", args[1].c_str());
            for(const auto &name : names) printf(" %s", name.c_str());
            printf("\nJSON arrays and comma-separated names also work.\n");
            return true;
        }
    }
    if (args.size() < 3) { printf("usage: set NAME VALUE\n"); return false; }
    std::string name  = args[1];
    if(name == "transmitters") {
        printf("do not use set on transmitters, use transmitter command\n");
        return false;
    }
    
    std::string value = args[2];
    for(size_t i = 3; i < args.size(); ++i) value += " " + args[i];

    printf("set '%s' = '%s'\n", name.c_str(), value.c_str());
    std::unordered_set<std::string> keys = settings_keys();
    if(keys.find(name) == keys.end()) {
        ESP_LOGE(TAG, "invalid key: %s\n", name.c_str());
        printf("try 'list'\n");
        return false;
    }

    if(!settings_set_value(name, value)) {
        printf("failed to set '%s'='%s'\n", name.c_str(), value.c_str());
        return false;
    }

    return true;
}

static void set_completion(const arg_list &args, linenoiseCompletions *lc)
{
    if(args.size() < 3) { get_completion(args, lc); return; }
    auto names = settings_source_options(args[1]);
    if(args.size() == 3) names.emplace_back("none");
    std::string prefix;
    for(size_t i = 0; i + 1 < args.size(); ++i) prefix += args[i] + " ";
    for(const auto &name : names)
        if(name.starts_with(args.back()) &&
           std::find(args.begin() + 2, args.end() - 1, name) == args.end() - 1)
            linenoiseAddCompletion(lc, (prefix + name).c_str());
}

static bool transmitters_exec(arg_list &args) {
    switch(args.size()) {
    case 1: {
        std::string value;
        if(!settings_get_transmitter("", "", value))
            return false;
        printf("%s\n", value.c_str());
    } return true;
    case 2:
        if (args[1] == "help") {
            printf("\nUsage: transmitters <mac> [ap, key, key=value]\n");
            printf("list all transmitters (alias for get transmitters)\n");
            printf(">> transmitters\n");
            printf("list specific transmitter by mac address\n");
            printf(">> transmitters d0:ef:76:68:b1:b8\n");
            printf("enable access point (connect directly via browser)\n");
            printf(">> transmitters d0:ef:76:68:b1:b8 ap\n");
            printf("get a setting\n");
            printf(">> transmitters d0:ef:76:68:b1:b8 position\n");
            printf("modify settings\n");
            printf(">> transmitters d0:ef:76:68:b1:b8 position primary\n\n");
        } else {
            if (!is_valid_mac(args[1])) {
                printf("Invalid MAC address: %s\n", args[1].c_str());
                printf("Try: transmitters help\n");
            } else {
                // transmitters <mac>
                std::string out;
                settings_get_transmitter(args[1], "", out);
                printf("%s\n", out.c_str());
                return true;
            }
        } break;
    case 3:
        // transmitters <mac> <action>
        if (args[2] == "ap")
            return wireless_unlock_channel(args[1]);
        {
            std::string out;
            bool ret = settings_get_transmitter(args[1], args[2], out);
            printf("%s\n", out.c_str());
            return ret;
        }
    case 4: {
        std::string mac = args[1], key = args[2], value = args[3], out, type;
        if(settings_get_transmitter(mac, key, out, &type)) {
            char buf[256];
            snprintf(buf, sizeof buf, "{\"%s\":{\"%s\":{\"%s\":\"%s\"}}}",
                     type.c_str(), mac.c_str(), key.c_str(), value.c_str());
            
            rapidjson::Document doc;
            if(doc.Parse(buf).HasParseError()) {
                ESP_LOGE(TAG, "settings_keys fail to parse doc");
            } else {
                void sensors_read_transmitters(const rapidjson::Value &t);
                sensors_read_transmitters(doc);
                settings_store();
                return true;
            }
        } else
            printf("invalid key, try 'transmitters %s'\n", args[1].c_str());
    } break;
    default:
        printf("Too many arguments\n");
        printf("Try: transmitters help\n");
    }
    return false;
}

static void transmitters_completion(const arg_list& args, linenoiseCompletions* lc)
{
    std::unordered_set<std::string> macs = sensors_macs();

    for(auto &mac : macs) {
        if(args.size() >= 2 && mac == args[1]) {
            std::string beg = args[0] + " " + mac + " ";
            linenoiseAddCompletion(lc, (beg + "ap").c_str());
            linenoiseAddCompletion(lc, (beg + "position").c_str());
        }
                
        if(args.size() == 1 ||
           (args.size() == 2 && mac.starts_with(args[1])))
            linenoiseAddCompletion(lc, (args[0] + " " + mac).c_str());
    }
}

#ifdef CONFIG_IDF_TARGET_ESP32S3
static void dashboard_usage()
{
    printf("Usage: dashboard [LETTER [disable|restore|delete]]\n"
           "  dashboard             list pages\n"
           "  dashboard A           enable and show A\n"
           "  dashboard A disable   disable A\n"
           "  dashboard A restore   restore built-in A to its defaults\n"
           "  dashboard AA delete   delete custom AA\n"
           "Actions accept unambiguous prefixes: r, del, di (d is ambiguous).\n");
}

static bool dashboard_exec(arg_list &args)
{
    display_refresh_dashboard_pages();
    if (args.size() == 1) {
        auto pages = display_get_pages();
        std::sort(pages.begin(), pages.end(), [](const auto &a, const auto &b) {
            return a.letter.size() != b.letter.size() ? a.letter.size() < b.letter.size() : a.letter < b.letter;
        });
        for (const auto &p : pages)
            if (!p.dashboard_id.empty())
                printf("%s %s%s\n", p.letter.c_str(), p.description.c_str(),
                       p.enabled ? "" : " (disabled)");
        return true;
    }
    if (args.size()==2 && args[1]=="help") { dashboard_usage(); return true; }
    const char *action = "";
    if (args.size()==3 && !args[2].empty()) {
        int matches=0;
        for (const char *candidate : {"disable", "restore", "delete"})
            if (std::string(candidate).starts_with(args[2])) { action=candidate; ++matches; }
        if (matches!=1) { dashboard_usage(); return false; }
    }
    if (args.size()==3 && (strcmp(action,"restore")==0 || strcmp(action,"delete")==0)) {
        std::string result, error;
        if (dashboard_edit_page(args[1],strcmp(action,"delete")==0,result,error)) {
            display_refresh_dashboard_pages();
            printf("%s\n",result.c_str());
            return true;
        }
        printf("%s\n",error.c_str());
    } else if ((args.size()==2 && display_select_dashboard(args[1],true)) ||
               (args.size()==3 && strcmp(action,"disable")==0 && display_disable_dashboard(args[1]))) {
        auto pages=display_get_pages();
        std::string letter=args[1];
        for (auto &c:letter) if(c>='a' && c<='z') c-='a'-'A';
        auto it=std::find_if(pages.begin(),pages.end(),[&](const auto &p){return p.letter==letter;});
        if (it==pages.end()) it=std::find_if(pages.begin(),pages.end(),[&](const auto &p){return p.dashboard_id==args[1];});
        if (it!=pages.end()) printf("%s %s %s\n", args.size()==2?"Selected":"Disabled",it->letter.c_str(),it->description.c_str());
        return true;
    }
    dashboard_usage();
    return false;
}

static void dashboard_completion(const arg_list &args, linenoiseCompletions *lc)
{
    for (const auto &p : display_get_pages()) {
        if (args.size()==1 || (args.size()==2 && p.letter.starts_with(args[1])))
            linenoiseAddCompletion(lc, ("dashboard "+p.letter).c_str());
        if (args.size()>=2 && p.letter==args[1])
            for (const std::string action : {"disable", "restore", "delete"})
                if (args.size()==2 || (args.size()==3 && action.starts_with(args[2])))
                    linenoiseAddCompletion(lc, ("dashboard "+p.letter+" "+action).c_str());
    }
}
#endif

struct command {
    const char* cmd;
    const char* help;
    void (*exec_simple)();
    bool (*exec)(const arg_list& args);
    void (*completion)(const arg_list& args, linenoiseCompletions* lc);
};

static void help();
static bool help_exec(arg_list &args);
static const command commands[] = {
#ifndef __linux__
    {"cpu",    "print cpu info",               cpu_usage,         NULL, NULL},
#endif
#ifdef CONFIG_IDF_TARGET_ESP32S3
    {"display_auto", "automatically enable relevant display pages", display_auto, NULL, NULL},
    {"dashboard", "list/select, disable, restore or delete dashboard pages", NULL, dashboard_exec, dashboard_completion},
#endif
    {"get", "show value of setting",           NULL, get_exec, get_completion},
    {"help",   "print help (help COMMAND for details)", NULL, help_exec, NULL},
    {"list", "list settings",                  settings_list,     NULL, NULL},
#ifndef __linux__
    {"mem",    "print memory info",            mem,               NULL, NULL},
    {"net",    "print network info",           net,               NULL, NULL},
#endif
#ifdef __linux__
    {"quit", "exit the Linux client",         linux_request_quit, NULL, NULL},
#else
    {"reboot", "reboot device",                abort,             NULL, NULL},
    {"scan_wifi", "scan wireless networks",    wireless_scan,     NULL, NULL},
#endif
    {"set", "set a setting",                   NULL, set_exec, set_completion},
    {"settings_reset", "reset settings",       settings_reset,    NULL, NULL},
    {"transmitters", "configure transmitters", NULL, transmitters_exec,
         transmitters_completion},
    {"uptime",    "how long since booted",     uptime,            NULL, NULL},
#if defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(__linux__)
    {"rs422", "RS422 UART status", []() { printf("RS422 1: %s\nRS422 2: %s\n", rs422_serial_status(0).c_str(), rs422_serial_status(1).c_str()); }, NULL, NULL},
    {"usb_host", "USB host serial status", []() { printf("%s\n", usb_host_serial_status().c_str()); }, NULL, NULL},
#endif
};

static void help() {
    printf("Commands:\n");
    for (const auto& command : commands)
        printf("%s -- %s\n", command.cmd, command.help);
}

static bool help_exec(arg_list &args)
{
    if (args.size()==1) { help(); return true; }
    if (args.size()==2) {
#ifdef CONFIG_IDF_TARGET_ESP32S3
        if (args[1]=="dashboard") { dashboard_usage(); return true; }
#endif
        for (const auto &command : commands) if (args[1]==command.cmd) {
            printf("%s -- %s\n",command.cmd,command.help); return true;
        }
    }
    printf("Usage: help [COMMAND]\n");
    return false;
}

bool serial_process_line(const std::string buf) {
    auto args = split_ws(buf);
    if(args.size() == 0)
        return false;

    for (const auto& command : commands)
        if(command.cmd == args[0]) {
            if(command.exec_simple) {
                command.exec_simple();
                return true;
            } else
                return command.exec(args);
        }
    printf("command not found, try 'help'\n");
    return false;
}

static void linenoise_completion(const char *buf, linenoiseCompletions *lc)
{
    auto args = split_ws(buf);
    if(args.size() >= 2 && args[0] == "set" && *buf && isspace(buf[strlen(buf)-1]))
        args.emplace_back();
    if(args.size() == 0) {
        for (const auto& command : commands)
            linenoiseAddCompletion(lc, command.cmd);
        return;
    }

    for (const auto& command : commands) {
        if(command.cmd == args[0] &&
           command.completion)
            command.completion(args, lc);

        if(args.size() == 1 &&
           std::string(command.cmd).starts_with(args[0]))
            linenoiseAddCompletion(lc, command.cmd);
    }
}

#ifdef __linux__
void serial_setup() { linux_console_setup(linenoise_completion); }
void serial_poll() { linux_console_poll(); }
bool serial_port_write(const char *buf, SerialNmeaPort destination) {
    if(destination != SerialNmeaPort::usb_device) return false;
    linux_console_write(buf);
    return true;
}
#else
static linenoiseState *active_console;
static ssize_t linenoise_read(int fd, void* inb, size_t len) {
#ifdef CONFIG_IDF_TARGET_ESP32S3
    static UsbNmeaFramer framer;
#endif
    static bool receiving_nmea;
    static bool previous_cr;
    size_t received = 0;
    // Consume NMEA before the line editor: its character echo would send an
    // incoming sentence straight back to a chained MFD. CLI editing is unchanged.
    for (unsigned work = 0; work < 256 && received < len; ++work) {
        uint8_t byte;
        if (uart_read_bytes(UART_NUM_0, &byte, 1, 0) != 1) break;
        bool crlf = previous_cr && byte == '\n';
        previous_cr = byte == '\r';
        if (crlf) continue;
        if (byte == '\n') byte = '\r'; // linenoise uses CR for Enter
        if (receiving_nmea || (active_console && !active_console->len &&
                              (byte == '$' || byte == '!'))) {
            receiving_nmea = true;
#ifdef CONFIG_IDF_TARGET_ESP32S3
            if (framer.feed(byte) == UsbNmeaFramer::valid)
                serial_receive_nmea(framer.line(), SerialNmeaPort::usb_device);
#endif
            // Receiver input sentences are discarded before console echo.
            if (byte == '\r') receiving_nmea = false;
        } else
            static_cast<uint8_t *>(inb)[received++] = byte;
    }
    if (!received) {
        errno = EAGAIN; // UART is idle, the editing session is still open.
        return -1;
    }
    return received;
}

struct SerialLinebuffer {
    SerialLinebuffer(uart_port_t u, data_source_e so)
        : uart(u), source(so), lastcli_t0(0), linenoiseinit(false), linenoiserestart(true) {}

    std::string readline() {
        char inb[256];
        for (;;) {
            int len = uart_read_bytes(UART_NUM_0, inb, sizeof(inb)-1, 0); // 0 = non-blocking
            if (len <= 0)
                return "";
            int start = buf.length();
            inb[len] = 0;
            buf += inb;
            if((buf.length() == 0 && inb[0] != '$') || buf[0] != '$')
                uart_write_bytes(UART_NUM_0, inb, len); // echo if not nmea

            for(int i=start; i<buf.length(); i++) {
                char c = buf[i];
                if (c == '\n' || c == '\r') {
                    std::string data = buf.substr(0, i+1);
                    buf = buf.substr(i+1);
                    if (data.empty())
                        continue;
                    return data;
                }
                if (c == '\b' || c == 127) {
                    if(i > 0)
                        buf.erase(i-1, 2);
                    else
                        buf.erase(i, 1);
                    i--;
                    continue;
                }
            }
            if(buf.length() > 256)
                buf = "";
        }
    }

    std::string linenoiseread() {
        active_console = &LineNoiseState;
        char *line;
        do {
            errno = 0;
            line = linenoiseEditFeed(&LineNoiseState);
            if (line == linenoiseEditMore && (errno == EAGAIN || errno == EWOULDBLOCK))
                return "";
        } while (line == linenoiseEditMore);

        // Both a submitted line and a cancellation finish this editor session.
        linenoiseEditStop(&LineNoiseState);
        linenoiserestart = true;
        if (!line) {
            lastcli_t0 = esp_timer_get_time();
            return "";
        }

        std::string ret = line;
        linenoiseFree(line);

        if(ret.empty())
            lastcli_t0 = esp_timer_get_time();

        return ret;
    }

    void read(bool enabled = true, bool usecli = false) {
        for (;;) {
            if(!linenoiseinit) {
                linenoiseSetCompletionCallback(linenoise_completion);
                linenoiseSetReadFunction(linenoise_read);
                linenoiseHistorySetMaxLen(20);
                linenoiseinit = true;
            }

            if(linenoiserestart) {
                if (linenoiseEditStart(&LineNoiseState, -1, -1, LineNoiseBuffer, sizeof(LineNoiseBuffer), "> ") < 0)
                    return;
                linenoiserestart = false;
            }        
            
            std::string line = linenoiseread();

            if (line.empty())
                break;

            if(line[0] != '$' && line[0] != '!') {
                if(usecli) {
                    lastcli_t0 = esp_timer_get_time();
                    if(serial_process_line(line))
                        linenoiseHistoryAdd(line.c_str());
                }
                continue;
            }

#ifdef CONFIG_IDF_TARGET_ESP32S3
            if (enabled)
                serial_receive_nmea(line.c_str(), SerialNmeaPort::usb_device);
#endif
        }
    }

    void write(const char *buf) {
        if(lastcli_t0 != 0) {
            // prevent serial output within 20 seconds of commandline interface command
            uint64_t t0 = esp_timer_get_time();
            if(t0 - lastcli_t0 < 20000000ULL)
                return;
        }
        uart_write_bytes(uart, buf, strlen(buf));
    }

    std::string buf;
    uart_port_t uart;
    data_source_e source;
    uint64_t lastcli_t0;

    struct linenoiseState LineNoiseState;
    char LineNoiseBuffer[256];
    bool linenoiseinit, linenoiserestart;
};

SerialLinebuffer Serial0Buffer(UART_NUM_0, USB_NMEA_DATA);

void serial_setup()
{
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 2048, 0, 0, NULL, 0));

    const uart_port_t uart_num = UART_NUM_0;
    int baud = settings.usb_baud_rate;
    if(baud != 38400)
        baud = 115200;

    uart_config_t uart_config = {};
    uart_config.baud_rate = baud;
    uart_config.data_bits = UART_DATA_8_BITS;
    uart_config.parity = UART_PARITY_DISABLE;
    uart_config.stop_bits = UART_STOP_BITS_1;
    uart_config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;

    // Configure UART parameters
    ESP_ERROR_CHECK(uart_param_config(uart_num, &uart_config));

    
#ifdef CONFIG_IDF_TARGET_ESP32S3
    usb_host_serial_setup();
    rs422_serial_setup();
#endif
}

void serial_poll() {

#ifdef CONFIG_IDF_TARGET_ESP32S3
    usb_host_serial_poll();
    rs422_serial_poll();
    Serial0Buffer.read(settings.input_usb, true);
#else
    Serial0Buffer.read(false, true); // Commands remain available; NMEA input does not.
#endif
}

bool serial_port_write(const char *buf, SerialNmeaPort destination) {
    switch(destination) {
    case SerialNmeaPort::usb_device: Serial0Buffer.write(buf); return true;
#ifdef CONFIG_IDF_TARGET_ESP32S3
    case SerialNmeaPort::usb_host: return usb_host_serial_write(buf);
    case SerialNmeaPort::rs422_1: return rs422_serial_write(0, buf);
    case SerialNmeaPort::rs422_2: return rs422_serial_write(1, buf);
#endif
    default: return false;
    }
}
#ifndef CONFIG_IDF_TARGET_ESP32S3
void serial_write_nmea(const char *buf, OutputSource origin) {
    if(settings.output_usb && origin == OutputSource::wireless)
        serial_port_write(buf, SerialNmeaPort::usb_device);
}
#endif
#endif
