/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#ifdef CONFIG_IDF_TARGET_ESP32S3
#error This test must use the receiver feature set.
#endif
#include <cassert>
#include <filesystem>
#include <fstream>
#include <set>
#include <zlib.h>
#include "../main/nmea.cpp"
#include "web_app.h"
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

int pypilot_discovered;
float lpwind_dir=45,wind_knots=12,accel_x=0,accel_y=0,accel_z=1;
static bool network=true;
static std::vector<std::string> serial_sent;
extern "C" int64_t esp_timer_get_time(){return 10000000;}
void linux_log(int,const char *,const char *,...){}
void esp_log_level_set(const char *,int){}
bool wireless_network_available(){return network;}
void serial_write_nmea(const char *line,OutputSource origin){assert(origin==OutputSource::wireless);serial_sent.emplace_back(line);}
bool serial_process_line(std::string){return false;}
std::string display_get_item_label(display_item_e){return "";}
bool display_data_get(display_item_e,float &,std::string &,uint64_t &){return false;}
void sensors_read_transmitters(const rapidjson::Value &){}
void sensors_write_transmitters(rapidjson::PrettyWriter<rapidjson::StringBuffer> &w,bool){w.StartObject();w.Key("wind");w.StartObject();w.EndObject();w.EndObject();}

static std::string drain(int fd)
{
    std::string result;char data[1024];
    for(;;) {
        int n=recv(fd,data,sizeof(data),0);
        if(n<0){assert(net_would_block());return result;}
        assert(n>0);result.append(data,n);
    }
}
static std::string unpack(WebAsset asset)
{
    assert(asset.data);z_stream stream{};
    stream.next_in=reinterpret_cast<Bytef *>(const_cast<char *>(asset.data));stream.avail_in=asset.size;
    assert(inflateInit2(&stream,16+MAX_WBITS)==Z_OK);
    std::string result;int status;
    do {
        char buffer[4096];stream.next_out=reinterpret_cast<Bytef *>(buffer);stream.avail_out=sizeof(buffer);
        status=inflate(&stream,Z_NO_FLUSH);assert(status==Z_OK||status==Z_STREAM_END);
        result.append(buffer,sizeof(buffer)-stream.avail_out);
    } while(status!=Z_STREAM_END);
    inflateEnd(&stream);return result;
}
int main()
{
    char directory[]="/tmp/mfd-receiver-test.XXXXXX";assert(mkdtemp(directory)&&!chdir(directory));
    // Stale, unsupported fields must not revive any receiver inputs or services.
    {std::ofstream f("settings.json");f<<R"({"magic":"3A61CF00","input_usb":true,"input_pypilot":true,
        "input_nmea_pypilot":true,"input_nmea_tcp_client":true,"input_nmea_tcp_server":true,
        "input_signalk":true,"output_signalk":true,"output_nmea_signalk":true,
        "output_usb_sources":0,"output_usb":true,"output_nmea_pypilot":true})";}
    settings_load();settings_store();
    const std::set<std::string> expected={"magic","transmitters","wifi_mode","ap_ssid","ap_psk","client_ssid",
        "client_psk","wifi_channel","output_usb","usb_baud_rate","output_nmea_pypilot","output_nmea_tcp_client",
        "output_nmea_tcp_server","nmea_tcp_client_addr","nmea_tcp_client_port","nmea_tcp_server_port",
        "compensate_wind_with_accelerometer","loglevel","pypilot_addr"};
    auto keys=settings_keys();assert(std::set<std::string>(keys.begin(),keys.end())==expected);
    assert(settings.output_usb && settings.output_nmea_pypilot);
    std::string error;
    assert(web_apply_message(R"({"output_usb":false,"usb_baud_rate":"38400"})",error));
    assert(!settings.output_usb && settings.usb_baud_rate==38400);
    assert(web_apply_message(R"({"output_usb":true,"usb_baud_rate":"115200",
        "output_nmea_pypilot":true,"output_nmea_tcp_client":true,"nmea_tcp_client_addr":"127.0.0.1",
        "nmea_tcp_client_port":"20220","output_nmea_tcp_server":true,"nmea_tcp_server_port":"7114",
        "compensate_wind_with_accelerometer":true})",error));
    settings_load();
    assert(settings.output_usb && settings.usb_baud_rate==115200 && settings.output_nmea_tcp_client &&
           settings.nmea_tcp_client_addr=="127.0.0.1" && settings.nmea_tcp_client_port==20220 &&
           settings.output_nmea_tcp_server && settings.nmea_tcp_server_port==7114 &&
           settings.compensate_wind_with_accelerometer);
    for(const char *key:{"input_usb","input_pypilot","input_nmea_pypilot","input_nmea_tcp_client",
        "input_nmea_tcp_server","input_signalk","output_signalk","input_nmea_signalk","output_nmea_signalk",
        "output_usb_sources","output_nmea_pypilot_sources","color_scheme","depth_alarm_min"})
        assert(!settings_set_value(key,"1"));
    rapidjson::Document info;info.Parse(web_info_json("127.0.0.1").c_str());
    assert(!info.HasMember("signalk_addr")&&info.HasMember("pypilot_addr"));
    info.Parse(web_sensors_json().c_str());assert(!info.HasMember("signalk_output_status"));
    const auto page=unpack(web_asset("/"));assert(page==unpack(web_asset("/index.html")));
    for(const char *text:{"id=\"output_usb\"","id=\"output_nmea_pypilot\"","id=\"output_nmea_tcp_client\"",
        "id=\"output_nmea_tcp_server\"","id=\"compensate_wind_with_accelerometer\""})assert(page.find(text)!=std::string::npos);
    for(const char *text:{"input_usb","input_nmea","signalk","dashboard.html","data-theme-control","compute_true_wind"})
        assert(page.find(text)==std::string::npos);
    for(const char *path:{"/display.html","/alarms.html","/data.html","/dashboard.html","/history.html",
        "/update.html","/theme.js","/api/color_schemes"})assert(!web_asset(path).data);
    for(const char *path:{"/index.js","/styles.css","/theme.css","/color-schemes.css","/favicon.ico"})assert(web_asset(path).data);
    puts("PASS receiver settings/console schema: output-only; single-page assets; no MFD/Signal K features");

    struct Route {ClientSock *client;bool *enabled;OutputSource port;int peer;};
    Route routes[]={{&nmea_pypilot_client,&settings.output_nmea_pypilot,OutputSource::nmea_pypilot,-1},
        {&nmea_tcp_client,&settings.output_nmea_tcp_client,OutputSource::nmea_tcp_client,-1},
        {&clients[0],&settings.output_nmea_tcp_server,OutputSource::nmea_tcp_server,-1}};
    for(auto &r:routes) {
        int pair[2];assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
        assert(net_nonblocking(pair[0])&&net_nonblocking(pair[1]));
        r.client->sock=pair[0];r.peer=pair[1];*r.enabled=false;
        assert(!nmea_input_enabled(r.port)&&nmea_output_sources(r.port)==unsigned(OutputSource::wireless));
    }
    const char *sample="$QYMWV,45,R,12,N,A*37\r\n";
    nmea_write_wifi(sample,OutputSource::wireless);
    for(auto &r:routes){assert(drain(r.peer).empty());*r.enabled=true;}
    nmea_send("MWV,45,R,12,N,A");assert(serial_sent.size()==1);
    assert(serial_sent.back()==sample);
    for(auto &r:routes)assert(drain(r.peer)==serial_sent.back());
    serial_sent.clear();
    for(OutputSource source:{OutputSource::usb,OutputSource::nmea_pypilot,OutputSource::nmea_tcp_client})
        nmea_write_wifi(sample,source);
    for(auto &r:routes)assert(drain(r.peer).empty());
    for(auto &r:routes) {
        assert(send(r.peer,sample,strlen(sample),0)==ssize_t(strlen(sample)));
        assert(poll_client(*r.client,nmea_input_enabled(r.port),*r.enabled,nmea_output_sources(r.port),r.port));
        assert(r.client->data.empty());
    }
    assert(serial_sent.empty());
    for(auto &r:routes)assert(drain(r.peer).empty());
    *routes[1].enabled=false;nmea_write_wifi(sample,OutputSource::wireless);
    assert(drain(routes[0].peer)==sample && drain(routes[1].peer).empty() && drain(routes[2].peer)==sample);
    network=false;nmea_poll();
    for(auto &r:routes){assert(r.client->sock==-1);close(r.peer);}
    puts("PASS receiver shared TCP: three optional outputs, wireless-only data, no input relay/echo, toggle and disconnect");
    assert(!chdir("/"));std::filesystem::remove_all(directory);
}
