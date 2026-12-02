/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License,
 * version 3 or later.
 *
 * Storage format v1 (incompatible with the old partitioned format):
 *   byte 0: relative generation (0..127), or 0x80 | absolute seconds[30:24]
 *   bytes 1..3: seconds[23:0], or relative ticks[23:0]
 *   bytes 4..5: quantized value; 65535 denotes a gap
 *   byte 6: (measurement * 4 + persisted bin) * 3 + value/low/high
 *   byte 7: CRC-8 of bytes 0..6, initialized with the format byte (0xa7)
 * The different CRC seed rejects intact legacy records (which used 0xff),
 * without depending on one global format header or erasing the old medium.
 *
 * Relative ticks are seconds except for the year bin (minutes). Generations
 * identify a clock session and a full tick-wrap base. Only the current and
 * preceding wrap of an unanchored session are readable. An anchored generation
 * remains dated history until its last physical sample is overwritten.
 *
 * Metadata uses eight independently located eight-byte fragments:
 *   transaction id (2), payload (4), 240 + fragment index (1), CRC-8 (1).
 * The assembled 32-byte body has a format version, kind, bin, generation,
 * sequence, session, clock base, UTC mapping, and CRC-32. Fragment 7 commits it.
 * New metadata is completed/read back before superseded metadata is retired.
 * No fixed EEPROM address is used for a header, cursor, or generation counter.
 *
 * A segment tree over physical slots finds the next expired/free slot in
 * O(log slots), without sweeping expired records. Indexed per-bin heaps
 * supply fallback victims. RAM series are separate ordered maps: evicting an
 * EEPROM record never evicts a useful RAM point. Only boot/time remapping and
 * explicit generation recycling do bulk work.
 */

// debug later with   codex resume 01a1d82a-e159-73b2-86e9-1028bf8a0fea


#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include "settings.h"
#include "display.h"
#include "history.h"
#include "rapidjson/writer.h"
#include "rapidjson/stringbuffer.h"

#ifndef __linux__
#include <Wire.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

int history_display_range;

namespace {
constexpr int64_t NEVER = std::numeric_limits<int64_t>::max();
constexpr int64_t UNKNOWN = std::numeric_limits<int64_t>::min();
constexpr uint32_t NO_SLOT = UINT32_MAX;
constexpr uint32_t ABS_LIMIT = 0x80000000U;
constexpr int64_t TICK_WRAP = INT64_C(1) << 24;
constexpr unsigned META_PARTS = 8;
constexpr uint8_t FORMAT = 0xa7;
constexpr uint8_t SESSION = 1, GENERATION = 2;
constexpr int VALUE = 0, SAMPLE_LOW = 1, SAMPLE_HIGH = 2;
constexpr int64_t durations[] = {300, 3600, 86400, 2592000, 31536000};

// The first five identifiers preserve the existing supported measurements.
// Format v1 reserves twenty identifiers; latitude/longitude and structured
// display fields cannot be meaningfully represented by these 16-bit codecs.
constexpr display_item_e items[] = {
    WIND_SPEED, BAROMETRIC_PRESSURE, DEPTH, GPS_SPEED, WATER_SPEED,
    WIND_ANGLE, TRUE_WIND_SPEED, TRUE_WIND_ANGLE, GPS_HEADING,
    AIR_TEMPERATURE, RELATIVE_HUMIDITY, AIR_QUALITY, BATTERY_VOLTAGE,
    WATER_TEMPERATURE, COMPASS_HEADING, PITCH, HEEL, RATE_OF_TURN, RUDDER_ANGLE
};
constexpr unsigned ITEM_COUNT = sizeof(items) / sizeof(*items);
static_assert(ITEM_COUNT <= 20, "eight-byte history record identifier exhausted");

using Raw = std::array<uint8_t, 8>;
using Key = std::pair<int64_t, uint64_t>;

uint8_t crc8(const uint8_t *p, size_t n)
{
    uint8_t crc = FORMAT;
    while (n--) {
        crc ^= *p++;
        for (unsigned b = 0; b < 8; ++b)
            crc = static_cast<uint8_t>((crc << 1) ^ ((crc & 0x80) ? 0x31 : 0));
    }
    return crc;
}

uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = UINT32_MAX;
    while (n--) {
        crc ^= *p++;
        for (unsigned b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
    }
    return ~crc;
}

uint64_t unpack(const uint8_t *p, unsigned n)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i)
        v |= uint64_t(p[i]) << (8 * i);
    return v;
}

void pack(uint8_t *p, uint64_t v, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        p[i] = static_cast<uint8_t>(v >> (8 * i));
}

int item_index(display_item_e item)
{
    for (unsigned i = 0; i < ITEM_COUNT; ++i)
        if (items[i] == item)
            return static_cast<int>(i);
    return -1;
}

int64_t tick_unit(int bin) { return bin == YEAR ? 60 : 1; }
int64_t wrap_period(int bin) { return TICK_WRAP * tick_unit(bin); }

void codec(unsigned item, double &scale, double &origin)
{
    scale = 100;
    origin = 0;
    switch (items[item]) {
    case BAROMETRIC_PRESSURE: scale = 100000; origin = 0.5; break; // bars
    case AIR_QUALITY: scale = 1; break;
    case AIR_TEMPERATURE: case WATER_TEMPERATURE: origin = -100; break;
    case WIND_ANGLE: case TRUE_WIND_ANGLE: case GPS_HEADING:
    case COMPASS_HEADING: case PITCH: case HEEL:
    case RATE_OF_TURN: case RUDDER_ANGLE: origin = -180; break;
    default: break;
    }
}

float decode_value(unsigned item, uint16_t v)
{
    if (v == UINT16_MAX)
        return NAN;
    double scale, origin;
    codec(item, scale, origin);
    return static_cast<float>(v / scale + origin);
}

history_storage_config configuration;
history_backend backend;
std::mutex history_mutex;

#ifndef __linux__
// This is clock identity, not a history cache. In particular, a failed first
// checkpoint after a cold boot must not let a later deep-sleep wake adopt the
// EEPROM's previous (unrelated) relative clock session.
RTC_DATA_ATTR uint32_t retained_session = 0;

uint8_t device_address(uint32_t address)
{
    return static_cast<uint8_t>((configuration.address & ~configuration.bank_address_mask) |
                               ((address >> 16) & configuration.bank_address_mask));
}

bool platform_read(void *, uint32_t address, uint8_t *data, size_t length)
{
    while (length) {
        size_t count = std::min<size_t>(length, 32);
        count = std::min<size_t>(count, 65536U - (address & 65535U));
        uint8_t device = device_address(address);
        Wire.beginTransmission(device);
        Wire.write(static_cast<uint8_t>(address >> 8));
        Wire.write(static_cast<uint8_t>(address));
        if (Wire.endTransmission(false) ||
            Wire.requestFrom(device, static_cast<uint8_t>(count)) != count)
            return false;
        for (size_t i = 0; i < count; ++i) {
            if (!Wire.available())
                return false;
            *data++ = static_cast<uint8_t>(Wire.read());
        }
        address += static_cast<uint32_t>(count);
        length -= count;
    }
    return true;
}

bool platform_write(void *, uint32_t address, const uint8_t *data, size_t length)
{
    // The core writes exactly one aligned eight-byte record at a time.
    if (length != 8 || address % 8 ||
        address / configuration.page_size != (address + length - 1) / configuration.page_size)
        return false;
    uint8_t device = device_address(address);
    Wire.beginTransmission(device);
    Wire.write(static_cast<uint8_t>(address >> 8));
    Wire.write(static_cast<uint8_t>(address));
    if (Wire.write(data, length) != length || Wire.endTransmission())
        return false;
    const int64_t deadline = esp_timer_get_time() + 20000;
    do {
        Wire.beginTransmission(device);
        if (!Wire.endTransmission())
            return true;
        vTaskDelay(1);
    } while (esp_timer_get_time() < deadline);
    return false;
}

bool platform_retained(void *) {
    return esp_reset_reason() == ESP_RST_DEEPSLEEP && retained_session != 0;
}
#else
bool platform_read(void *, uint32_t, uint8_t *, size_t) { return false; }
bool platform_write(void *, uint32_t, const uint8_t *, size_t) { return false; }
bool platform_retained(void *) { return false; }
#endif

int64_t platform_seconds(void *) { return static_cast<int64_t>(std::time(nullptr)); }

history_backend default_backend()
{
    history_backend b;
    b.read = platform_read;
    b.write = platform_write;
    b.seconds = platform_seconds;
    b.clock_retained = platform_retained;
    return b;
}

// A small interval map supplies unused transaction identifiers. IDs are not
// reused while even one old fragment remains on the medium.
class FreeIds {
    std::map<unsigned, unsigned> ranges;
public:
    FreeIds() { ranges.emplace(1, 65535); }
    void occupy(unsigned id) {
        auto it = ranges.upper_bound(id);
        if (it == ranges.begin()) return;
        --it;
        unsigned lo = it->first, hi = it->second;
        if (id > hi) return;
        ranges.erase(it);
        if (lo < id) ranges.emplace(lo, id - 1);
        if (id < hi) ranges.emplace(id + 1, hi);
    }
    unsigned take() {
        if (ranges.empty()) return 0;
        unsigned id = ranges.begin()->first;
        occupy(id);
        return id;
    }
    void release(unsigned id) {
        auto next = ranges.lower_bound(id);
        unsigned lo = id, hi = id;
        if (next != ranges.begin()) {
            auto prev = std::prev(next);
            if (prev->second >= id) return;
            if (prev->second + 1 == id) {
                lo = prev->first;
                ranges.erase(prev);
            }
        }
        if (next != ranges.end() && next->first == id + 1) {
            hi = next->second;
            ranges.erase(next);
        }
        ranges.emplace(lo, hi);
    }
};

// Stored deadlines are compared during search, so sleep does not require a
// linear "expire everything" pass before allocating the next physical slot.
class SlotTree {
    struct Node {
        int64_t relative = NEVER, absolute = NEVER;
    };
    std::vector<Node> nodes;
    uint32_t size = 1, count = 0;
    uint64_t visited = 0;

    bool eligible(uint32_t p, int64_t now, int64_t utc) const {
        const Node &n = nodes[p];
        return n.relative <= now || (utc != UNKNOWN && n.absolute <= utc);
    }
    int find(uint32_t p, uint32_t lo, uint32_t hi, uint32_t begin,
             uint32_t end, int64_t now, int64_t utc) {
        ++visited;
        if (hi <= begin || lo >= end || !eligible(p, now, utc)) return -1;
        if (hi - lo == 1) return lo < count ? static_cast<int>(lo) : -1;
        uint32_t middle = lo + (hi - lo) / 2;
        int result = find(p * 2, lo, middle, begin, end, now, utc);
        return result >= 0 ? result : find(p * 2 + 1, middle, hi, begin, end, now, utc);
    }
public:
    void reset(uint32_t n) {
        count = n;
        size = 1;
        while (size < n) size *= 2;
        nodes.assign(size * 2, Node{});
    }
    void set(uint32_t slot, bool free, int64_t relative, int64_t absolute) {
        uint32_t p = size + slot;
        nodes[p] = Node{free ? UNKNOWN : relative, absolute};
        while ((p /= 2)) {
            nodes[p].relative = std::min(nodes[p*2].relative, nodes[p*2+1].relative);
            nodes[p].absolute = std::min(nodes[p*2].absolute, nodes[p*2+1].absolute);
        }
    }
    int next(uint32_t cursor, int64_t now, int64_t utc, uint64_t &work) {
        visited = 0;
        int result = find(1, 0, size, cursor, count, now, utc);
        if (result < 0 && cursor)
            result = find(1, 0, size, 0, cursor, now, utc);
        work = visited;
        return result;
    }
};

struct RamPoint {
    float value = NAN;
    uint32_t slot = NO_SLOT;
    int64_t absolute = UNKNOWN;
};
using Points = std::map<Key, RamPoint>;

struct Accumulator {
    double sum = 0, sin_sum = 0, cos_sum = 0;
    uint64_t count = 0;
    float low = NAN, high = NAN;
    float previous_low = NAN, previous_high = NAN;
    float older_low = NAN, older_high = NAN;
    int64_t previous_time = UNKNOWN, last_mean = UNKNOWN, last_gap = UNKNOWN;
    int64_t last_input = UNKNOWN;
    bool missing = false, resume_gap = false;
    void clear_bucket() { sum = sin_sum = cos_sum = 0; count = 0; low = high = NAN; }
    void clear_turns() { previous_low = previous_high = older_low = older_high = NAN; }
};

struct Series {
    Points points[3];
    Accumulator input;
    std::list<history_element> view;
};

enum class SlotUse : uint8_t { Free, Relative, Absolute, Metadata, Reserved };
struct Slot {
    Raw raw{};
    Key ram_key{};
    int64_t time = 0;
    uint32_t previous_member = NO_SLOT, next_member = NO_SLOT, age_position = NO_SLOT;
    int8_t item = -1, bin = -1, kind = -1, tag = -1;
    SlotUse use = SlotUse::Free;
    bool valid = false;
    bool in_ram = false;
};

struct TagMembers {
    uint32_t head = NO_SLOT, count = 0;
    bool empty() const { return !count; }
    uint32_t size() const { return count; }
};

// Indexed heaps support removal of an arbitrary overwritten slot in O(log n).
// They have no stale entries to drain and use four bytes per entry instead of
// allocating a tree node for every physical record.
class AgeHeap {
    std::vector<uint32_t> heap;
    std::vector<Slot> *slots = nullptr;
    bool before(uint32_t a, uint32_t b) const {
        return (*slots)[a].time < (*slots)[b].time ||
               ((*slots)[a].time == (*slots)[b].time && a < b);
    }
    void exchange(uint32_t a, uint32_t b) {
        std::swap(heap[a], heap[b]);
        (*slots)[heap[a]].age_position = a;
        (*slots)[heap[b]].age_position = b;
    }
    void up(uint32_t p) {
        while (p && before(heap[p], heap[(p - 1) / 2])) {
            uint32_t parent = (p - 1) / 2;
            exchange(p, parent);
            p = parent;
        }
    }
    void down(uint32_t p) {
        while (2 * p + 1 < heap.size()) {
            uint32_t child = 2 * p + 1;
            if (child + 1 < heap.size() && before(heap[child + 1], heap[child])) ++child;
            if (!before(heap[child], heap[p])) break;
            exchange(p, child);
            p = child;
        }
    }
public:
    void bind(std::vector<Slot> &s) { slots = &s; }
    bool empty() const { return heap.empty(); }
    uint32_t top() const { return heap.front(); }
    void insert(uint32_t slot) {
        (*slots)[slot].age_position = static_cast<uint32_t>(heap.size());
        heap.push_back(slot);
        up(static_cast<uint32_t>(heap.size() - 1));
    }
    void erase(uint32_t slot) {
        uint32_t p = (*slots)[slot].age_position;
        if (p == NO_SLOT) return;
        exchange(p, static_cast<uint32_t>(heap.size() - 1));
        heap.pop_back();
        (*slots)[slot].age_position = NO_SLOT;
        if (p < heap.size()) {
            if (p && before(heap[p], heap[(p - 1) / 2])) up(p);
            else down(p);
        }
    }
};

struct Fragments {
    std::array<uint32_t, META_PARTS> slots;
    unsigned count = 0;
    bool duplicate = false;
    Fragments() { slots.fill(NO_SLOT); }
};

struct Metadata {
    uint8_t kind = 0, bin = 0, tag = 0;
    uint32_t seq = 0, session = 0;
    int64_t base = 0, utc = UNKNOWN;
    uint16_t transaction = 0;
    std::array<uint32_t, META_PARTS> slots{};
};

class History {
public:
    history_statistics statistics;
    bool available = false, dated = false;
    int64_t offset = 0, now = 0, last_expiry = UNKNOWN;
    uint32_t session = 0, state_seq = 0, next_sequence = 1, protected_seq = 0;
    uint32_t cursor = 0;
    uint64_t serial = 0;
    std::vector<Slot> slots;
    SlotTree tree;
    Series series[ITEM_COUNT][HISTORY_RANGE_COUNT];
    std::map<uint16_t, Fragments> fragments;
    FreeIds free_ids;
    std::map<uint32_t, Metadata> metadata;
    std::set<uint32_t> unused_metadata;
    std::set<uint32_t> pending_anchors;
    uint32_t generations[4][128]{};
    TagMembers members[4][128];
    AgeHeap oldest[4][2];

    int64_t utc_now() const { return dated ? now + offset : UNKNOWN; }
    void read_clock() { now = backend.seconds(backend.context); }
    bool write_raw(uint32_t slot, const Raw &raw);
    void unindex(uint32_t slot);
    void index(uint32_t slot);
    void forget(uint32_t slot);
    void remember(uint32_t slot, const Raw &raw);
    void classify(uint32_t slot, bool restore);
    void import(uint32_t slot);
    void rebuild();
    void boot();
    int allocate();
    bool invalidate(uint32_t slot);
    bool retire(uint32_t seq);
    uint32_t save_metadata(Metadata value, uint32_t replacing = 0);
    bool reclaim_unused_metadata();
    uint32_t ensure_generation(int bin);
    void expire();
    uint16_t encode_value(unsigned item, float value);
    void add_ram(unsigned item, int bin, int kind, int64_t time, float value,
                 uint32_t slot = NO_SLOT, int64_t absolute = UNKNOWN);
    void emit(unsigned item, int bin, int kind, int64_t time, float value);
    void put(unsigned item, float value);
    bool set_time(int64_t utc);
    std::list<history_element> *find(unsigned item, int bin, float &high, float &low);
};

std::unique_ptr<History> history;

bool History::write_raw(uint32_t slot, const Raw &raw)
{
    if (!available) return false;
    Raw check;
    if (!backend.write(backend.context, slot * 8, raw.data(), raw.size()) ||
        !backend.read(backend.context, slot * 8, check.data(), check.size()) ||
        raw != check) {
        ++statistics.write_failures;
        available = false;
        return false;
    }
    return true;
}

void History::unindex(uint32_t s)
{
    Slot &v = slots[s];
    if (v.use == SlotUse::Relative || v.use == SlotUse::Absolute)
        oldest[v.bin - 1][v.use == SlotUse::Absolute].erase(s);
    tree.set(s, false, NEVER, NEVER);
}

void History::index(uint32_t s)
{
    Slot &v = slots[s];
    int64_t relative = NEVER, absolute = NEVER;
    if (v.use == SlotUse::Relative || v.use == SlotUse::Absolute) {
        oldest[v.bin - 1][v.use == SlotUse::Absolute].insert(s);
        int64_t deadline = v.time + durations[v.bin];
        (v.use == SlotUse::Relative ? relative : absolute) = deadline;
    }
    tree.set(s, v.use == SlotUse::Free, relative, absolute);
}

void History::forget(uint32_t s)
{
    Slot &v = slots[s];
    unindex(s);
    if (v.in_ram && v.item >= 0) {
        auto &points = series[v.item][v.bin].points[v.kind];
        auto it = points.find(v.ram_key);
        if (it != points.end() && it->second.slot == s)
            it->second.slot = NO_SLOT;
    }
    if (v.valid) {
        if (v.raw[6] < 240 && v.item >= 0) {
            --statistics.data_slots;
            if (v.tag >= 0) {
                TagMembers &m = members[v.bin - 1][v.tag];
                if (v.previous_member == NO_SLOT) m.head = v.next_member;
                else slots[v.previous_member].next_member = v.next_member;
                if (v.next_member != NO_SLOT)
                    slots[v.next_member].previous_member = v.previous_member;
                --m.count;
            }
            if (v.tag >= 0 && members[v.bin - 1][v.tag].empty()) {
                uint32_t seq = generations[v.bin - 1][v.tag];
                if (seq) unused_metadata.insert(seq);
            }
        } else if (v.raw[6] >= 240 && v.raw[6] < 248) {
            unsigned id = static_cast<unsigned>(unpack(v.raw.data(), 2));
            auto it = fragments.find(static_cast<uint16_t>(id));
            if (it != fragments.end()) {
                unsigned part = v.raw[6] - 240;
                if (it->second.slots[part] == s)
                    it->second.slots[part] = NO_SLOT;
                if (--it->second.count == 0) {
                    fragments.erase(it);
                    if (id) free_ids.release(id);
                }
            }
        }
    }
    v = Slot{};
    v.use = SlotUse::Reserved;
}

void History::remember(uint32_t s, const Raw &raw)
{
    Slot &v = slots[s];
    v.raw = raw;
    v.valid = crc8(raw.data(), 7) == raw[7];
    v.use = SlotUse::Free;
    if (!v.valid) {
        index(s);
        return;
    }
    if (raw[6] < ITEM_COUNT * 12) {
        unsigned code = raw[6];
        v.item = static_cast<int8_t>(code / 12);
        v.bin = static_cast<int8_t>((code / 3) % 4 + 1);
        v.kind = static_cast<int8_t>(code % 3);
        v.tag = raw[0] & 0x80 ? -1 : static_cast<int8_t>(raw[0]);
        ++statistics.data_slots;
        if (v.tag >= 0) {
            TagMembers &m = members[v.bin - 1][v.tag];
            v.next_member = m.head;
            if (m.head != NO_SLOT) slots[m.head].previous_member = s;
            m.head = s;
            ++m.count;
            unused_metadata.erase(generations[v.bin - 1][v.tag]);
        }
    } else if (raw[6] >= 240 && raw[6] < 248) {
        unsigned id = static_cast<unsigned>(unpack(raw.data(), 2));
        if (id) {
            free_ids.occupy(id);
            Fragments &group = fragments[static_cast<uint16_t>(id)];
            unsigned part = raw[6] - 240;
            if (group.slots[part] != NO_SLOT)
                group.duplicate = true;
            group.slots[part] = s;
            ++group.count;
        }
    }
    index(s);
}

void History::classify(uint32_t s, bool restore)
{
    Slot &v = slots[s];
    if (!v.valid || v.item < 0) return;
    unindex(s);
    v.use = SlotUse::Free;
    if (v.tag < 0) {
        v.time = static_cast<int64_t>(unpack(v.raw.data() + 1, 3) |
                                    (uint64_t(v.raw[0] & 127) << 24));
        v.use = SlotUse::Absolute;
    } else {
        uint32_t seq = generations[v.bin - 1][v.tag];
        auto it = metadata.find(seq);
        if (it != metadata.end()) {
            const Metadata &g = it->second;
            int64_t delta = static_cast<int64_t>(unpack(v.raw.data() + 1, 3)) * tick_unit(v.bin);
            if (g.utc != UNKNOWN) {
                v.time = g.utc + delta;
                v.use = SlotUse::Absolute;
            } else if (g.session == session) {
                int64_t period = wrap_period(v.bin);
                int64_t current = now / period * period;
                if (g.base == current || (current >= period && g.base == current - period)) {
                    v.time = g.base + delta;
                    v.use = SlotUse::Relative;
                }
            }
        }
    }
    index(s);
    if (restore) import(s);
}

void History::add_ram(unsigned item, int bin, int kind, int64_t time, float value,
                      uint32_t slot, int64_t absolute)
{
    if (now - time >= durations[bin]) return; // A backdated turning point can already be expired.
    // A gap at the same second as a sample belongs just before that sample.
    // This ordering must be independent of the physical EEPROM scan order.
    Key key(time, std::isnan(value) ? 0 : ++serial);
    series[item][bin].points[kind].emplace(key, RamPoint{value, slot, absolute});
    if (slot != NO_SLOT) {
        slots[slot].ram_key = key;
        slots[slot].in_ram = true;
    }
}

void History::import(uint32_t s)
{
    Slot &v = slots[s];
    if (v.use != SlotUse::Relative && v.use != SlotUse::Absolute) return;
    if (v.use == SlotUse::Absolute && !dated) return;
    int64_t t = v.use == SlotUse::Absolute ? v.time - offset : v.time;
    if (t > now || now - t >= durations[v.bin]) return;
    add_ram(static_cast<unsigned>(v.item), v.bin, v.kind, t,
            decode_value(static_cast<unsigned>(v.item),
                         static_cast<uint16_t>(unpack(v.raw.data() + 4, 2))),
            s, v.use == SlotUse::Absolute ? v.time : UNKNOWN);
}

void History::expire()
{
    read_clock();
    if (last_expiry == now) return;
    last_expiry = now;
    for (auto &by_bin : series)
        for (int bin = MINUTE_5; bin <= YEAR; ++bin)
            for (auto &points : by_bin[bin].points)
                while (!points.empty() && now - points.begin()->first.first >= durations[bin])
                    points.erase(points.begin());
}

// Rebuild only on boot or a clock mapping change, never for ordinary writes.
// RAM-only points (including evicted EEPROM points and the five-minute bin)
// survive a time fix; a true reboot constructs a fresh History instead.
void History::rebuild()
{
    struct Saved { unsigned item; int bin, kind; int64_t time; RamPoint point; };
    std::vector<Saved> saved;
    for (unsigned item = 0; item < ITEM_COUNT; ++item)
        for (int bin = 0; bin < HISTORY_RANGE_COUNT; ++bin)
            for (int kind = 0; kind < 3; ++kind) {
                auto &points = series[item][bin].points[kind];
                for (const auto &point : points)
                    if (point.second.slot == NO_SLOT)
                        saved.push_back(Saved{item, bin, kind, point.first.first, point.second});
                points.clear();
            }
    for (auto &v : slots) v.in_ram = false;
    for (uint32_t s = 0; s < slots.size(); ++s)
        classify(s, true);
    for (const Saved &s : saved) {
        int64_t t = s.point.absolute == UNKNOWN ? s.time : s.point.absolute - offset;
        if (t <= now && now - t < durations[s.bin])
            add_ram(s.item, s.bin, s.kind, t, s.point.value, NO_SLOT, s.point.absolute);
    }
}

bool History::invalidate(uint32_t s)
{
    Raw erased;
    erased.fill(0xff);
    if (!write_raw(s, erased)) return false;
    forget(s);
    remember(s, erased);
    return true;
}

bool History::retire(uint32_t seq)
{
    auto it = metadata.find(seq);
    if (it == metadata.end()) return true;
    Metadata old = it->second;
    // Invalidate the commit fragment first. Its other fragments can then be
    // reused independently; their transaction ID stays occupied until all go.
    if (!invalidate(old.slots[7])) return false;
    for (uint32_t s : old.slots) {
        unindex(s);
        slots[s].use = SlotUse::Free;
        index(s);
    }
    statistics.metadata_slots -= META_PARTS;
    unused_metadata.erase(seq);
    pending_anchors.erase(seq);
    if (old.kind == GENERATION && generations[old.bin - 1][old.tag] == seq)
        generations[old.bin - 1][old.tag] = 0;
    metadata.erase(it);
    return true;
}

bool History::reclaim_unused_metadata()
{
    for (uint32_t seq : unused_metadata)
        if (seq != protected_seq) return retire(seq);
    return false;
}

int History::allocate()
{
    if (!available || slots.empty()) return -1;
    uint64_t work = 0;
    int selected = tree.next(cursor, now, utc_now(), work);
    ++statistics.slot_searches;
    statistics.max_search_nodes = std::max(statistics.max_search_nodes, work);
    if (selected < 0) {
        // Empty anchors must not consume space at the expense of live data.
        // The reference-count index makes this a logarithmic operation too.
        if (reclaim_unused_metadata()) return allocate();
        // Dated history without a current UTC clock is lower priority than
        // incoming relative history. Within that class sacrifice short bins.
        if (!dated)
            for (int b = 0; b < 4 && selected < 0; ++b)
                if (!oldest[b][1].empty()) {
                    selected = static_cast<int>(oldest[b][1].top());
                    ++statistics.deferred_evictions;
                }
        if (selected < 0)
            for (int b = 0; b < 4 && selected < 0; ++b) {
                const auto &relative = oldest[b][0];
                const auto &absolute = oldest[b][1];
                if (!relative.empty())
                    selected = static_cast<int>(relative.top());
                if (!absolute.empty() && (selected < 0 ||
                    slots[absolute.top()].time - offset < slots[selected].time))
                    selected = static_cast<int>(absolute.top());
            }
        if (selected >= 0)
            ++statistics.forced_evictions[slots[selected].bin];
    }
    if (selected < 0) return -1;
    cursor = (static_cast<uint32_t>(selected) + 1) % static_cast<uint32_t>(slots.size());
    forget(static_cast<uint32_t>(selected));
    return selected;
}

uint32_t History::save_metadata(Metadata m, uint32_t replacing)
{
    if (!available || !next_sequence) return 0;
    uint32_t saved_protection = protected_seq;
    if (replacing) protected_seq = replacing;
    m.seq = next_sequence++;
    if (m.kind == SESSION && !m.session) m.session = m.seq;
    unsigned transaction = free_ids.take();
    if (!transaction) {
        protected_seq = saved_protection;
        return 0;
    }
    m.transaction = static_cast<uint16_t>(transaction);
    std::array<uint8_t, 32> body{};
    body[0] = FORMAT;
    body[1] = m.kind;
    body[2] = m.bin;
    body[3] = m.tag;
    pack(body.data() + 4, m.seq, 4);
    pack(body.data() + 8, m.session, 4);
    pack(body.data() + 12, static_cast<uint64_t>(m.base), 8);
    pack(body.data() + 20, static_cast<uint64_t>(m.utc), 8);
    pack(body.data() + 28, crc32(body.data(), 28), 4);
    auto abandon = [&](unsigned written) {
        for (unsigned i = 0; i < written; ++i) {
            slots[m.slots[i]].use = SlotUse::Free;
            index(m.slots[i]);
        }
        if (!written) free_ids.release(transaction);
    };
    for (unsigned part = 0; part < META_PARTS; ++part) {
        int s = allocate();
        if (s < 0) {
            protected_seq = saved_protection;
            // Already written fragments are harmless uncommitted metadata.
            abandon(part);
            return 0;
        }
        m.slots[part] = static_cast<uint32_t>(s);
        Raw raw{};
        pack(raw.data(), transaction, 2);
        std::copy_n(body.data() + 4 * part, 4, raw.data() + 2);
        raw[6] = static_cast<uint8_t>(240 + part);
        raw[7] = crc8(raw.data(), 7);
        if (!write_raw(static_cast<uint32_t>(s), raw)) {
            protected_seq = saved_protection;
            return 0;
        }
        ++statistics.metadata_writes;
        remember(static_cast<uint32_t>(s), raw);
        unindex(static_cast<uint32_t>(s));
        slots[s].use = SlotUse::Reserved; // do not reuse an unfinished transaction
    }
    metadata.emplace(m.seq, m);
    statistics.metadata_slots += META_PARTS;
    for (uint32_t s : m.slots) {
        slots[s].use = SlotUse::Metadata;
        index(s);
    }
    if (m.kind == GENERATION) {
        generations[m.bin - 1][m.tag] = m.seq;
        if (members[m.bin - 1][m.tag].empty()) unused_metadata.insert(m.seq);
        if (m.session == session && m.utc == UNKNOWN) pending_anchors.insert(m.seq);
    } else
        state_seq = m.seq;
    if (replacing) retire(replacing);
    protected_seq = saved_protection;
    return m.seq;
}

void History::boot()
{
    read_clock();
#ifndef __linux__
    const bool platform_clock = backend.seconds == platform_seconds;
    if (platform_clock && !platform_retained(nullptr)) retained_session = 0;
#endif
    if (now < 0 || configuration.capacity == 0) return;
    slots.resize(configuration.capacity / 8);
    for (auto &bin : oldest)
        for (AgeHeap &heap : bin) heap.bind(slots);
    tree.reset(static_cast<uint32_t>(slots.size()));
    available = true;
    std::array<uint8_t, 256> chunk{};
    for (uint32_t address = 0; address < configuration.capacity;) {
        size_t count = std::min<size_t>(chunk.size(), configuration.capacity - address);
        if (!backend.read(backend.context, address, chunk.data(), count)) {
            available = false;
            return; // never initialize/format a partially read device
        }
        for (size_t p = 0; p < count; p += 8) {
            Raw raw;
            std::copy_n(chunk.data() + p, 8, raw.data());
            uint32_t s = (address + static_cast<uint32_t>(p)) / 8;
            remember(s, raw);
            if (!slots[s].valid &&
                !std::all_of(raw.begin(), raw.end(), [](uint8_t b) { return b == 0xff; }))
                ++statistics.crc_rejections;
        }
        address += static_cast<uint32_t>(count);
    }

    for (const auto &entry : fragments) {
        const Fragments &f = entry.second;
        if (f.duplicate || f.count != META_PARTS) continue;
        std::array<uint8_t, 32> body{};
        bool complete = true;
        for (unsigned part = 0; part < META_PARTS; ++part) {
            if (f.slots[part] == NO_SLOT) { complete = false; break; }
            std::copy_n(slots[f.slots[part]].raw.data() + 2, 4, body.data() + 4 * part);
        }
        if (!complete || body[0] != FORMAT ||
            unpack(body.data() + 28, 4) != crc32(body.data(), 28))
            continue;
        Metadata m;
        m.kind = body[1]; m.bin = body[2]; m.tag = body[3];
        m.seq = static_cast<uint32_t>(unpack(body.data() + 4, 4));
        m.session = static_cast<uint32_t>(unpack(body.data() + 8, 4));
        m.base = static_cast<int64_t>(unpack(body.data() + 12, 8));
        m.utc = static_cast<int64_t>(unpack(body.data() + 20, 8));
        m.transaction = entry.first; m.slots = f.slots;
        if (!m.seq || !m.session || m.base < 0 ||
            (m.kind != SESSION && m.kind != GENERATION) ||
            (m.kind == GENERATION &&
             (m.bin < HOUR || m.bin > YEAR || m.tag >= 128 ||
              m.base % wrap_period(m.bin) != 0)) ||
            (m.kind == SESSION && (m.bin || m.tag)))
            continue;
        // Duplicate sequence numbers are not produced by this format.
        if (!metadata.emplace(m.seq, m).second) continue;
        next_sequence = std::max(next_sequence, m.seq + 1);
        statistics.metadata_slots += META_PARTS;
        for (uint32_t s : m.slots) {
            unindex(s);
            slots[s].use = SlotUse::Metadata;
            index(s);
        }
        if (m.kind == SESSION)
            state_seq = std::max(state_seq, m.seq);
        else {
            generations[m.bin - 1][m.tag] = std::max(generations[m.bin - 1][m.tag], m.seq);
            if (members[m.bin - 1][m.tag].empty()) unused_metadata.insert(m.seq);
        }
    }

    if (!metadata.empty()) {
        // Complete older copies can exist after loss of power during retire.
        // Remove their commits before their replacements can ever be freed.
        std::vector<uint32_t> superseded;
        for (const auto &entry : metadata) {
            const Metadata &m = entry.second;
            if ((m.kind == SESSION && m.seq != state_seq) ||
                (m.kind == GENERATION && generations[m.bin - 1][m.tag] != m.seq))
                superseded.push_back(m.seq);
        }
        for (uint32_t seq : superseded)
            if (available) retire(seq);
    }
    // No metadata does not mean that the EEPROM is unformatted: independently
    // dated samples remain recoverable after checkpoint corruption. The
    // format-specific record CRC already excludes legacy payloads.

    auto state = metadata.find(state_seq);
    bool retained = backend.clock_retained(backend.context) && state != metadata.end() &&
                    now >= state->second.base;
#ifndef __linux__
    if (retained && platform_clock && state->second.session != retained_session)
        retained = false;
#endif
    if (retained) {
        session = state->second.session;
        dated = state->second.utc != UNKNOWN;
        offset = dated ? state->second.utc : 0;
        // A fix can be interrupted after an anchor commits but before the
        // session checkpoint commits. Its mapping is still valid on this clock.
        if (!dated)
            for (const auto &entry : metadata) {
                const Metadata &m = entry.second;
                if (m.kind == GENERATION && m.session == session && m.utc != UNKNOWN) {
                    dated = true;
                    offset = m.utc - m.base;
                }
            }
    }
    if (state != metadata.end()) {
        cursor = (state->second.slots.back() + 1) % static_cast<uint32_t>(slots.size());
        // Even when its clock was lost, records from the preceding session
        // reveal where its writer stopped. Without this, repeated cold boots
        // keep restarting immediately after the old session header and wear
        // the same few slots instead of progressing around the whole medium.
        const uint32_t origin = cursor;
        uint32_t furthest = 0;
        int64_t newest = UNKNOWN;
        for (uint32_t s = 0; s < slots.size(); ++s) {
            const Slot &v = slots[s];
            if (!v.valid || v.item < 0) continue;
            int64_t t = UNKNOWN;
            if (v.tag >= 0) {
                auto g = metadata.find(generations[v.bin - 1][v.tag]);
                if (g != metadata.end() && g->second.session == state->second.session)
                    t = g->second.base + static_cast<int64_t>(unpack(v.raw.data() + 1, 3)) * tick_unit(v.bin);
            } else if (state->second.utc != UNKNOWN) {
                t = static_cast<int64_t>(unpack(v.raw.data() + 1, 3) |
                                        (uint64_t(v.raw[0] & 127) << 24)) - state->second.utc;
            }
            if (t == UNKNOWN || t < state->second.base) continue;
            uint32_t distance = (s + static_cast<uint32_t>(slots.size()) - origin) %
                                static_cast<uint32_t>(slots.size());
            if (t > newest || (t == newest && distance >= furthest)) {
                newest = t;
                furthest = distance;
                cursor = (s + 1) % static_cast<uint32_t>(slots.size());
            }
        }
    }
    for (uint32_t s = 0; s < slots.size(); ++s)
        classify(s, false);

    if (!retained && available) {
        Metadata fresh;
        fresh.kind = SESSION;
        fresh.base = now;
        uint32_t seq = save_metadata(fresh, state_seq);
        if (seq) session = metadata.at(seq).session;
    }
    // Old unanchored sessions can never become dated during this boot.
    std::vector<uint32_t> lost;
    for (const auto &entry : metadata) {
        const Metadata &m = entry.second;
        if (m.kind == GENERATION && m.utc == UNKNOWN && m.session != session)
            lost.push_back(m.seq);
    }
    for (uint32_t seq : lost)
        if (available) retire(seq);

    for (const auto &entry : metadata) {
        const Metadata &m = entry.second;
        if (m.kind == GENERATION && members[m.bin - 1][m.tag].empty())
            unused_metadata.insert(m.seq);
        if (m.kind == GENERATION && m.session == session && m.utc == UNKNOWN)
            pending_anchors.insert(m.seq);
    }

    rebuild();
    // Finish a GPS fix interrupted between its per-generation anchors. The
    // continuous clock plus a committed mapping are sufficient without GPS.
    if (dated && !pending_anchors.empty() && available)
        set_time(utc_now());
    for (unsigned item = 0; item < ITEM_COUNT; ++item)
        for (int bin = HOUR; bin <= YEAR; ++bin) {
            Series &s = series[item][bin];
            for (auto it = s.points[VALUE].rbegin(); it != s.points[VALUE].rend(); ++it) {
                if (std::isfinite(it->second.value)) {
                    s.input.last_mean = it->first.first;
                    break;
                }
            }
            s.input.resume_gap = !s.points[VALUE].empty();
        }
#ifndef __linux__
    if (platform_clock && session && metadata.count(state_seq) &&
        metadata.at(state_seq).session == session)
        retained_session = session;
#endif
}

uint32_t History::ensure_generation(int bin)
{
    int b = bin - 1;
    int64_t base = now / wrap_period(bin) * wrap_period(bin);
    for (unsigned tag = 0; tag < 128; ++tag) {
        auto it = metadata.find(generations[b][tag]);
        if (it != metadata.end() && it->second.session == session &&
            it->second.base == base && it->second.utc == UNKNOWN)
            return it->first;
    }

    // Prefer a completely unused tag, otherwise recycle the least populated
    // tag. The slot membership index avoids scanning the EEPROM to purge it.
    unsigned tag = 0;
    size_t best = std::numeric_limits<size_t>::max();
    for (unsigned candidate = 0; candidate < 128; ++candidate) {
        size_t count = members[b][candidate].size();
        if (!generations[b][candidate] && !count) {
            tag = candidate; best = 0; break;
        }
        if (count < best) { best = count; tag = candidate; }
    }
    if (best) ++statistics.generation_reclaims;
    while (!members[b][tag].empty() && available) {
        uint32_t s = members[b][tag].head;
        const Slot &v = slots[s];
        bool useful = (v.use == SlotUse::Relative && now - v.time < durations[bin]) ||
                      (v.use == SlotUse::Absolute &&
                       (!dated || utc_now() - v.time < durations[bin]));
        if (useful) ++statistics.forced_evictions[bin];
        if (!invalidate(s)) return 0;
    }
    uint32_t old = generations[b][tag];
    if (old && !retire(old)) return 0;
    Metadata m;
    m.kind = GENERATION;
    m.bin = static_cast<uint8_t>(bin);
    m.tag = static_cast<uint8_t>(tag);
    m.session = session;
    m.base = base;
    return save_metadata(m);
}

uint16_t History::encode_value(unsigned item, float value)
{
    if (!std::isfinite(value)) return UINT16_MAX;
    double scale, origin;
    codec(item, scale, origin);
    double encoded = (static_cast<double>(value) - origin) * scale;
    if (encoded < -0.5 || encoded >= 65534.5) {
        ++statistics.unrepresentable_values;
        return UINT16_MAX;
    }
    return static_cast<uint16_t>(std::llround(std::max(0.0, encoded)));
}

void History::emit(unsigned item, int bin, int kind, int64_t time, float value)
{
    uint32_t slot = NO_SLOT;
    int64_t absolute = dated ? time + offset : UNKNOWN;
    int64_t stored_time = time;
    if (bin > MINUTE_5 && available && session) {
        Raw raw{};
        bool encodable = true;
        if (dated) {
            if (absolute < 0 || absolute >= ABS_LIMIT)
                encodable = false;
            else {
                raw[0] = static_cast<uint8_t>(0x80 | (uint64_t(absolute) >> 24));
                pack(raw.data() + 1, static_cast<uint64_t>(absolute), 3);
            }
        } else {
            // A turning point can precede the current wrap. Find its own
            // generation; create only the current generation for new samples.
            uint32_t seq = ensure_generation(bin);
            if (seq && time / wrap_period(bin) != metadata.at(seq).base / wrap_period(bin)) {
                seq = 0;
                int64_t base = time / wrap_period(bin) * wrap_period(bin);
                for (unsigned tag = 0; tag < 128; ++tag) {
                    auto it = metadata.find(generations[bin - 1][tag]);
                    if (it != metadata.end() && it->second.session == session &&
                        it->second.base == base && it->second.utc == UNKNOWN) {
                        seq = it->first; break;
                    }
                }
            }
            if (!seq) encodable = false;
            else {
                const Metadata &g = metadata.at(seq);
                protected_seq = seq;
                raw[0] = g.tag;
                int64_t ticks = (time - g.base) / tick_unit(bin);
                pack(raw.data() + 1, static_cast<uint64_t>(ticks), 3);
                stored_time = g.base + ticks * tick_unit(bin);
            }
        }
        if (encodable && available) {
            uint16_t encoded = encode_value(item, value);
            pack(raw.data() + 4, encoded, 2);
            raw[6] = static_cast<uint8_t>((item * 4 + unsigned(bin - 1)) * 3 + unsigned(kind));
            raw[7] = crc8(raw.data(), 7);
            int selected = allocate();
            if (selected >= 0 && write_raw(static_cast<uint32_t>(selected), raw)) {
                slot = static_cast<uint32_t>(selected);
                remember(slot, raw);
                classify(slot, false);
                ++statistics.sample_writes;
            }
        }
        protected_seq = 0;
    }
    add_ram(item, bin, kind, stored_time, value, slot, absolute);
}

void History::put(unsigned item, float value)
{
    expire();
    if (!std::isfinite(value)) value = NAN;
    const bool circular = items[item] == WIND_ANGLE || items[item] == TRUE_WIND_ANGLE ||
                          items[item] == GPS_HEADING || items[item] == COMPASS_HEADING;
    const double radians = value * (3.14159265358979323846 / 180);
    const double sine = circular ? std::sin(radians) : 0;
    const double cosine = circular ? std::cos(radians) : 0;
    for (int bin = MINUTE_5; bin <= YEAR; ++bin) {
        Series &s = series[item][bin];
        Accumulator &a = s.input;
        int64_t interval = durations[bin] / 80;
        if (a.last_input != UNKNOWN && now - a.last_input > 2 * interval) {
            a.clear_bucket();
            a.clear_turns();
            if (!s.points[VALUE].empty() &&
                (a.last_gap == UNKNOWN || now - a.last_gap >= interval)) {
                emit(item, bin, VALUE, now, NAN);
                a.last_gap = now;
            }
        }
        a.last_input = now;
        if (a.resume_gap) {
            if (a.last_gap != now) emit(item, bin, VALUE, now, NAN);
            a.last_gap = now;
            a.resume_gap = false;
        }
        if (std::isnan(value)) {
            if (!a.missing && (a.last_gap == UNKNOWN || now - a.last_gap >= interval)) {
                emit(item, bin, VALUE, now, NAN);
                a.last_gap = now;
            }
            a.missing = true;
            a.clear_bucket();
            a.clear_turns();
            continue;
        }
        a.missing = false;
        a.sum += value;
        if (circular) {
            a.sin_sum += sine; a.cos_sum += cosine;
        }
        ++a.count;
        if (std::isnan(a.low) || value < a.low) a.low = value;
        if (std::isnan(a.high) || value > a.high) a.high = value;
        if (a.last_mean != UNKNOWN && now - a.last_mean < interval) continue;

        if (a.older_high < a.previous_high && a.previous_high >= a.high)
            emit(item, bin, SAMPLE_HIGH, a.previous_time, a.previous_high);
        if (a.older_low > a.previous_low && a.previous_low <= a.low)
            emit(item, bin, SAMPLE_LOW, a.previous_time, a.previous_low);
        double mean = a.sum / static_cast<double>(a.count);
        if (circular) {
            mean = std::hypot(a.sin_sum, a.cos_sum) < 1e-8 ? value :
                std::atan2(a.sin_sum, a.cos_sum) * (180 / 3.14159265358979323846);
            if ((items[item] == GPS_HEADING || items[item] == COMPASS_HEADING) && mean < 0) mean += 360;
        }
        emit(item, bin, VALUE, now, static_cast<float>(mean));
        a.older_low = a.previous_low; a.previous_low = a.low;
        a.older_high = a.previous_high; a.previous_high = a.high;
        a.previous_time = a.last_mean = now;
        a.clear_bucket();
    }
}

bool History::set_time(int64_t utc)
{
    read_clock();
    int64_t new_offset = utc - now;
    if (dated && std::llabs(new_offset - offset) <= 2) {
        if (pending_anchors.empty() || !available) return true;
        new_offset = offset;
    }
    bool first_fix = !dated;
    if (first_fix) {
        // Pin existing RAM-only samples too, so later GPS corrections do not
        // silently move measurements that already had a known date.
        for (auto &by_bin : series)
            for (Series &s : by_bin)
                for (Points &points : s.points)
                    for (auto &p : points)
                        if (p.second.absolute == UNKNOWN)
                            p.second.absolute = p.first.first + new_offset;

    }
    const std::vector<uint32_t> to_anchor(pending_anchors.begin(), pending_anchors.end());
    for (uint32_t seq : to_anchor) {
        if (!available) break;
        auto it = metadata.find(seq);
        if (it == metadata.end()) continue;
        Metadata anchored = it->second;
        int64_t current = now / wrap_period(anchored.bin) * wrap_period(anchored.bin);
        if (anchored.base != current && anchored.base != current - wrap_period(anchored.bin)) {
            // No retained window can reach these unanchored generations.
            // Clear the pending work as well, so subsequent identical GPS
            // fixes do not keep writing unchanged session checkpoints.
            retire(seq);
            continue;
        }
        anchored.utc = anchored.base + new_offset;
        save_metadata(anchored, seq);
    }
    if (available && session) {
        Metadata state;
        state.kind = SESSION;
        state.session = session;
        state.base = now;
        state.utc = new_offset;
        save_metadata(state, state_seq);
    }
    dated = true;
    offset = new_offset;
    rebuild();
    // Never average samples across a clock correction or an off interval.
    for (auto &by_bin : series)
        for (Series &s : by_bin) {
            s.input.clear_bucket();
            s.input.clear_turns();
            s.input.last_mean = UNKNOWN;
            for (auto it = s.points[VALUE].rbegin(); it != s.points[VALUE].rend(); ++it)
                if (std::isfinite(it->second.value)) {
                    s.input.last_mean = it->first.first;
                    break;
                }
        }
    return true;
}

std::list<history_element> *History::find(unsigned item, int bin, float &high, float &low)
{
    expire();
    Series &s = series[item][bin];
    s.view.clear();
    high = low = NAN;
    auto bound = [&](float value) {
        if (!std::isfinite(value)) return;
        if (std::isnan(high) || value > high) high = value;
        if (std::isnan(low) || value < low) low = value;
    };
    for (int kind = 0; kind < 3; ++kind)
        for (auto it = s.points[kind].rbegin(); it != s.points[kind].rend(); ++it) {
            if (it->first.first > now) continue;
            bound(it->second.value);
            if (kind == VALUE)
                s.view.emplace_back(it->second.value, it->first.first);
        }
    if (s.input.last_mean != UNKNOWN && now - s.input.last_mean < durations[bin]) {
        bound(s.input.low); bound(s.input.high);
        bound(s.input.previous_low); bound(s.input.previous_high);
    }
    if (s.view.empty()) return nullptr;
    if (std::isnan(high)) high = low = 0;
    return &s.view;
}

bool calendar_time(uint32_t date, int hour, int minute, float second, int64_t &utc)
{
    int year = static_cast<int>(date % 100) + 2000;
    int month = static_cast<int>((date / 100) % 100);
    int day = static_cast<int>(date / 10000);
    if (year < 2020 || month < 1 || month > 12 || day < 1 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        !std::isfinite(second) || second < 0 || second >= 60)
        return false;
    auto leap = [](int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); };
    const int lengths[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (day > lengths[month - 1] + (month == 2 && leap(year) ? 1 : 0)) return false;
    int64_t days = day - 1;
    for (int y = 2020; y < year; ++y) days += leap(y) ? 366 : 365;
    for (int m = 1; m < month; ++m)
        days += lengths[m - 1] + (m == 2 && leap(year) ? 1 : 0);
    utc = ((days * 24 + hour) * 60 + minute) * 60 + static_cast<int>(second);
    return utc >= 0 && utc < ABS_LIMIT;
}
} // namespace

bool history_configure(const history_storage_config &config, const history_backend *io)
{
    std::lock_guard<std::mutex> guard(history_mutex);
    // Bank bits are the contiguous low bits of the device address. Accepting
    // a mask such as 2 would silently alias bank 1 onto bank 0.
    if (config.address > 0x7f ||
        (config.bank_address_mask & (unsigned(config.bank_address_mask) + 1)))
        return false;
    // At least a session, live generation descriptors, and a replacement
    // transaction must fit. Capacity zero explicitly requests RAM-only history.
    if (config.capacity && (config.capacity < 1024 || config.capacity % 8 ||
        config.page_size < 8 || config.page_size % 8 ||
        config.capacity > 8U * 65535U))
        return false;
    if (!io && config.capacity > (uint32_t(config.bank_address_mask) + 1) * 65536U)
        return false;
    if (io && (!io->read || !io->write || !io->seconds || !io->clock_retained))
        return false;
    history.reset();
    configuration = config;
    backend = io ? *io : default_backend();
    return true;
}

void history_setup()
{
    std::lock_guard<std::mutex> guard(history_mutex);
    if (!backend.seconds) backend = default_backend();
    history.reset(new History);
    history->boot();
}

void history_poll()
{
    std::lock_guard<std::mutex> guard(history_mutex);
    if (history) history->expire();
}

void history_put(display_item_e item, float value)
{
    std::lock_guard<std::mutex> guard(history_mutex);
    int index = item_index(item);
    if (history && index >= 0)
        history->put(static_cast<unsigned>(index), value);
}

void history_set_time(uint32_t date, int hour, int minute, float second)
{
    std::lock_guard<std::mutex> guard(history_mutex);
    int64_t utc;
    if (history && calendar_time(date, hour, minute, second, utc))
        history->set_time(utc);
}

std::list<history_element> *history_find(display_item_e item, int range,
                                        int &total_seconds, float &high, float &low, int64_t *now)
{
    std::lock_guard<std::mutex> guard(history_mutex);
    total_seconds = 0;
    if(now) *now = 0;
    high = low = 0;
    int index = item_index(item);
    if (!history || index < 0 || range < MINUTE_5 || range > YEAR) return nullptr;
    total_seconds = static_cast<int>(durations[range]);
    auto *result = history->find(static_cast<unsigned>(index), range, high, low);
    if(now) *now = history->now;
    return result;
}

std::string history_get_label(history_range_e range)
{
    switch (range) {
    case MINUTE_5: return "5m";
    case HOUR: return "1h";
    case DAY: return "1d";
    case MONTH: return "1m";
    case YEAR: return "1y";
    default: return "";
    }
}

history_snapshot history_get_snapshot(display_item_e item, history_range_e range)
{
    std::lock_guard<std::mutex> guard(history_mutex);
    history_snapshot out;
    int index = item_index(item);
    if (index < 0 || range < MINUTE_5 || range > YEAR) return out;
    out.supported = true;
    out.duration = durations[range];
    if (!history) return out;
    history->expire();
    out.now = history->now;
    Series &s = history->series[index][range];
    auto bound = [&](float v) {
        if (!std::isfinite(v)) return;
        if (std::isnan(out.high) || v > out.high) out.high = v;
        if (std::isnan(out.low) || v < out.low) out.low = v;
    };
    for (const Points &points : s.points)
        for (const auto &p : points)
            if (p.first.first <= out.now) bound(p.second.value);
    if (s.input.last_mean != UNKNOWN && out.now - s.input.last_mean < durations[range]) {
        bound(s.input.low); bound(s.input.high);
        bound(s.input.previous_low); bound(s.input.previous_high);
    }
    for (const auto &p : s.points[VALUE])
        if (p.first.first <= out.now)
            out.points.push_back({p.first.first, p.first.second, p.second.value});
    return out;
}

std::string history_get_data(display_item_e item, history_range_e range)
{
    // Preserve the legacy JSON API; both transports use the same snapshot reader.
    const auto s = history_get_snapshot(item, range);
    if (s.points.empty()) return "{}";
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.SetMaxDecimalPlaces(item == BAROMETRIC_PRESSURE ? 5 : 2);
    writer.StartObject();
    writer.Key("data"); writer.StartArray();
    for (auto it = s.points.rbegin(); it != s.points.rend(); ++it) {
        writer.StartArray(); writer.Int64(it->time);
        if (std::isfinite(it->value)) writer.Double(it->value);
        else writer.Bool(false);
        writer.EndArray();
    }
    writer.EndArray();
    writer.Key("high"); writer.Double(std::isfinite(s.high) ? s.high : 0);
    writer.Key("low"); writer.Double(std::isfinite(s.low) ? s.low : 0);
    writer.Key("total_time"); writer.Int64(s.duration);
    writer.EndObject();
    return buffer.GetString();
}

history_statistics history_get_statistics()
{
    std::lock_guard<std::mutex> guard(history_mutex);
    if (!history) return history_statistics{};
    history_statistics stats = history->statistics;
    stats.storage_available = history->available;
    stats.absolute_time_known = history->dated;
    return stats;
}
