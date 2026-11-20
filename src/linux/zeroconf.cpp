/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "platform.h"
#include "settings.h"
#include "zeroconf.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

#ifdef LINUX_MDNS_AVAHI
#include <avahi-client/client.h>
#include <avahi-client/lookup.h>
#include <avahi-common/thread-watch.h>
#include <avahi-common/error.h>
#include <avahi-common/malloc.h>

static AvahiThreadedPoll *loop;
static AvahiClient *client;
static AvahiServiceBrowser *browsers[2];
static bool failed;
static bool loop_started;
static int64_t last_attempt = -10000000;
// Only touched under Avahi's event-loop lock (callbacks hold it already).
static std::map<std::string, MdnsDiscovery> found;
static std::map<std::string, AvahiServiceResolver *> resolvers;

static std::string key(AvahiIfIndex interface, const char *name, const char *type, const char *domain)
{
    return std::to_string(interface) + ":" + name + ":" + type + ":" + domain;
}

static void resolved(AvahiServiceResolver *, AvahiIfIndex interface, AvahiProtocol,
                     AvahiResolverEvent event, const char *name, const char *type,
                     const char *domain, const char *, const AvahiAddress *address,
                     uint16_t port, AvahiStringList *txt, AvahiLookupResultFlags, void *)
{
    auto id = key(interface, name, type, domain);
    if(event != AVAHI_RESOLVER_FOUND || !address || address->proto != AVAHI_PROTO_INET) {
        found.erase(id);
        return;
    }
    bool pypilot = !strcmp(type, "_pypilot._tcp");
    if(!pypilot) {
        auto *item = avahi_string_list_find(txt, "swname");
        char *value = nullptr;
        if(item) avahi_string_list_get_pair(item, nullptr, &value, nullptr);
        bool match = value && !strcmp(value, "signalk-server");
        avahi_free(value);
        if(!match) return;
    }
    MdnsDiscovery result{};
    result.service = pypilot ? MdnsService::pypilot : MdnsService::signalk;
    result.port = port;
    avahi_address_snprint(result.address, sizeof result.address, address);
    found[id] = result;
}

static void browse(AvahiServiceBrowser *, AvahiIfIndex interface, AvahiProtocol protocol,
                   AvahiBrowserEvent event, const char *name, const char *type,
                   const char *domain, AvahiLookupResultFlags, void *userdata)
{
    if(event == AVAHI_BROWSER_FAILURE) { failed = true; return; }
    if(event != AVAHI_BROWSER_NEW && event != AVAHI_BROWSER_REMOVE) return;
    auto id = key(interface, name, type, domain);
    if(event == AVAHI_BROWSER_REMOVE) {
        found.erase(id);
        auto it = resolvers.find(id);
        if(it != resolvers.end()) {
            avahi_service_resolver_free(it->second);
            resolvers.erase(it);
        }
    } else if(!resolvers.count(id) && resolvers.size() < 64) {
        auto *resolver = avahi_service_resolver_new(static_cast<AvahiClient *>(userdata),
            interface, protocol, name, type, domain, AVAHI_PROTO_INET,
            AvahiLookupFlags(0), resolved, nullptr);
        if(resolver) resolvers[id] = resolver;
    }
}

static void client_state(AvahiClient *c, AvahiClientState state, void *)
{
    if(state == AVAHI_CLIENT_FAILURE) { failed = true; return; }
    if(state != AVAHI_CLIENT_S_RUNNING) return;
    const char *types[] = {"_pypilot._tcp", "_http._tcp"};
    for(int i = 0; i < 2; i++) {
        if(i == 0 && linux_pypilot_host_is_fixed()) continue;
        if(i == 1 && (pypilot_service_mode || (!host_options.signalk_host.empty() && host_options.signalk_host != "auto"))) continue;
        if(!browsers[i])
            browsers[i] = avahi_service_browser_new(c, AVAHI_IF_UNSPEC, AVAHI_PROTO_INET,
                types[i], nullptr, AvahiLookupFlags(0), browse, c);
        if(!browsers[i]) failed = true;
    }
}

void mdns_shutdown()
{
    if(loop_started) avahi_threaded_poll_stop(loop);
    if(client) avahi_client_free(client);
    if(loop) avahi_threaded_poll_free(loop);
    client = nullptr; loop = nullptr;
    browsers[0] = browsers[1] = nullptr;
    resolvers.clear(); found.clear();
    failed = false;
    loop_started = false;
}

void mdns_setup()
{
    if(!host_options.network || !host_options.mdns || loop) return;
    if(pypilot_service_mode && linux_pypilot_host_is_fixed()) return;
    last_attempt = esp_timer_get_time();
    loop = avahi_threaded_poll_new();
    if(!loop) return;
    int error = 0;
    client = avahi_client_new(avahi_threaded_poll_get(loop), AVAHI_CLIENT_NO_FAIL,
                              client_state, nullptr, &error);
    if(!client || avahi_threaded_poll_start(loop) < 0) {
        fprintf(stderr, "mDNS unavailable: %s; explicit IP connections still work\n", avahi_strerror(error));
        mdns_shutdown();
    } else loop_started = true;
}

void mdns_poll()
{
    if(!host_options.network || !host_options.mdns) return;
    if(pypilot_service_mode && linux_pypilot_host_is_fixed()) return;
    if(!loop) {
        if(esp_timer_get_time() - last_attempt >= 10000000) mdns_setup();
        return;
    }
    std::vector<MdnsDiscovery> results;
    avahi_threaded_poll_lock(loop);
    bool restart = failed;
    for(auto &entry : found) results.push_back(entry.second);
    avahi_threaded_poll_unlock(loop);
    if(restart) {
        fprintf(stderr, "mDNS connection lost; retrying discovery\n");
        mdns_shutdown();
        last_attempt = esp_timer_get_time();
        return;
    }
    // A service may move to a new address. Keep the selected server while it
    // is still advertised; otherwise allow a newly resolved endpoint to win.
    bool have_pypilot = false, have_signalk = false;
    for(auto &result : results) {
        if(result.service == MdnsService::pypilot && settings.pypilot_addr == result.address)
            have_pypilot = true;
        if(result.service == MdnsService::signalk && settings.signalk_addr == result.address &&
           settings.signalk_port == result.port)
            have_signalk = true;
    }
    if(!have_pypilot) pypilot_discovered = 0;
    if(!have_signalk) signalk_discovered = 0;
    for(auto &result : results) {
        if(result.service == MdnsService::pypilot && linux_pypilot_host_is_fixed()) continue;
        if(result.service == MdnsService::signalk && (pypilot_service_mode || (!host_options.signalk_host.empty() && host_options.signalk_host != "auto"))) continue;
        mdns_apply_result(result);
    }
}
#else
void mdns_setup()
{
    if(pypilot_service_mode && linux_pypilot_host_is_fixed()) return;
    if(host_options.network && host_options.mdns)
        fprintf(stderr, "Built without Avahi: use --pypilot HOST or explicit NMEA addresses\n");
}
void mdns_poll() {}
void mdns_shutdown() {}
#endif
