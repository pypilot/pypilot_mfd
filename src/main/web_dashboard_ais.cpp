/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */
#include "web_dashboard_ais.h"
#include "settings.h"
#include "ais.h"
#include <algorithm>
#include <vector>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

namespace {
using Writer = rapidjson::Writer<rapidjson::StringBuffer>;
void number(Writer &w, double value) { if (std::isfinite(value)) w.Double(value); else w.Null(); }
uint64_t fingerprint(const std::string &s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    return h;
}
}

dashboard_ais_snapshot dashboard_ais_collect(uint64_t now)
{
    dashboard_ais_snapshot result;
    auto own = ais_get_own_ship();
    rapidjson::StringBuffer b;
    Writer w(b); w.SetMaxDecimalPlaces(6);
    w.StartObject();
    w.Key("lat"); number(w, own.lat); w.Key("lon"); number(w, own.lon);
    w.Key("sog"); number(w, own.sog); w.Key("cog"); number(w, own.cog);
    w.EndObject(); result.own = b.GetString();
    if (!own.valid()) return result;

    // Keep the nearest targets within the supported 10 nmi plot, with a bounded
    // workspace even in a busy harbor. The client is told if the list is capped.
    std::vector<ship *> targets;
    targets.reserve(64);
    ship *approaching = nullptr;
    for (auto &[id, target] : ships) {
        if (!target.fresh(now)) continue;
        target.compute(own.lat, own.lon, own.sog, own.cog, now);
        if (!std::isfinite(target.dist) || target.dist > 10) continue;
        if (target.approaching(10) && (!approaching || target.dist < approaching->dist))
            approaching = &target;
        ++result.total;
        auto pos = std::lower_bound(targets.begin(), targets.end(), &target,
            [](const ship *a, const ship *b) {
                return a->dist < b->dist || (a->dist == b->dist && a->mmsi < b->mmsi);
            });
        if (targets.size() == 64 && pos == targets.end()) continue;
        const auto index = pos - targets.begin();
        if (targets.size() == 64) targets.pop_back();
        targets.insert(targets.begin() + index, &target);
    }
    // A crowd of nearer moored/receding ships must not hide the contact that
    // the native display would select for its future-CPA details.
    if (approaching && std::find(targets.begin(), targets.end(), approaching) == targets.end()) {
        if (targets.size() == 64) targets.pop_back();
        targets.push_back(approaching);
    }
    for (const auto *s : targets) {
        b.Clear(); Writer target(b); target.SetMaxDecimalPlaces(5);
        target.StartObject();
        target.Key("mmsi"); target.Int(s->mmsi);
        target.Key("name"); target.String(s->name.c_str());
        target.Key("lat"); number(target, s->lat); target.Key("lon"); number(target, s->lon);
        target.Key("x"); number(target, s->east); target.Key("y"); number(target, s->north);
        target.Key("sog"); number(target, s->sog); target.Key("cog"); number(target, s->cog);
        target.Key("distance"); number(target, s->dist); target.Key("cpa"); number(target, s->cpa);
        target.Key("tcpa"); number(target, s->tcpa);
        target.EndObject();
        result.targets.emplace(s->mmsi, b.GetString());
    }
    return result;
}

std::string dashboard_ais_update(dashboard_ais_client &client, const dashboard_ais_snapshot &snapshot)
{
    rapidjson::StringBuffer b;
    Writer w(b);
    bool changed = client.reset || client.total != snapshot.total;
    w.StartObject();
    if (client.reset) { w.Key("reset"); w.Bool(true); }
    if (client.reset || client.own != snapshot.own) {
        w.Key("own"); w.RawValue(snapshot.own.c_str(), snapshot.own.size(), rapidjson::kObjectType);
        client.own = snapshot.own; changed = true;
    }
    w.Key("targets"); w.StartArray();
    for (const auto &[id, value] : snapshot.targets) {
        auto hash = fingerprint(value);
        auto previous = client.seen.find(id);
        if (!client.reset && previous != client.seen.end() && previous->second == hash) continue;
        w.RawValue(value.c_str(), value.size(), rapidjson::kObjectType);
        client.seen[id] = hash; changed = true;
    }
    w.EndArray(); w.Key("removed"); w.StartArray();
    for (auto it = client.seen.begin(); it != client.seen.end();) {
        if (snapshot.targets.count(it->first)) { ++it; continue; }
        w.Int(it->first); it = client.seen.erase(it); changed = true;
    }
    w.EndArray();
    w.Key("total"); w.Uint64(snapshot.total);
    w.Key("truncated"); w.Bool(snapshot.total > snapshot.targets.size());
    w.EndObject();
    client.total = snapshot.total; client.reset = false;
    return changed ? b.GetString() : "";
}
