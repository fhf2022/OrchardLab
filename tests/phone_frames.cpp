// SPDX-License-Identifier: GPL-3.0-or-later
// Compile with ORCHARD_PHONE, ORCHARD_FRAMES and the prepared native sources.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <process.h>
#else
#include <thread>
#endif
#include "phone_work.h"
#include "phone_arena.h"
#include "ohos/mach_queue.h"
#include "phone_frames.h"
#include "panel_wire.h"
#include "ohos/panel_scan.h"
#include "ohos/cache_late.h"
#include <cassert>
#include <cstdio>
#include <memory>
#include <vector>

using namespace orchard::frames;
using honguo::panel::Decoder;
using honguo::panel::Scanout;

static bool record(Decoder &decoder, uint32_t type, uint32_t w, uint32_t h)
{
    uint32_t header[4]{type, w, h, 123};
    auto *p = reinterpret_cast<const uint8_t *>(header);
    for (size_t i = 0; i < sizeof header; ++i)
        if (!decoder.feed(p + i, 1)) return false;
    return true;
}

static void arenaChecks()
{
    namespace arena = orchard::arena;
    struct Block { uint64_t size; Block *next; };
    struct alignas(128) Slot { Block block; uint8_t payload[112]; };
    Slot slots[5]{};
    auto *a = &slots[1].block;
    auto *b = &slots[2].block;
    const auto base = reinterpret_cast<uintptr_t>(slots);
    bool punched, detached;
    Block *head = nullptr;
    auto take = [&] {
        return arena::take(head, base, sizeof(Slot), sizeof slots, sizeof(Slot), punched, detached);
    };
    auto put = [&](Block *p, bool holes = false) {
        return arena::release(head, p, sizeof(Slot), holes);
    };
    a->size = b->size = 128;
    assert(!take() && !detached);
    assert(put(a) && put(b) && !put(a));
    assert(take() == b && !detached && !punched && !b->next && b->size == 128);
    assert(take() == a && !head && !detached && !punched && a->size == 128);

    // PLR-AL30: an IPC port tag was interpreted as a spare pointer.
    constexpr auto tag = honguo::mach::queueKey(3326, 1);
    static_assert(tag == 0x1000019fdULL);
    auto *marker = reinterpret_cast<Block *>(tag);
    head = marker;
    assert(!take() && detached && !head);
    a->next = marker;
    head = a;
    assert(!take() && detached && !head && a->next == marker);
    assert(put(b));
    b->next = marker;
    assert(!take() && detached && !head);
    // A stale head may be aligned and point into a live allocation.
    a->next = nullptr;
    head = a;
    assert(!take() && detached && !head && a->size == 128);
    head = &slots[0].block;
    assert(!take() && detached && !head);
    head = reinterpret_cast<Block *>(base + sizeof slots - 32);
    assert(!take() && detached && !head);
    head = reinterpret_cast<Block *>(base + 129);
    assert(!take() && detached && !head);

    // A cycle must never hand a live block to a second caller.
    b->size = 128;
    assert(put(b) && put(a));
    b->next = a;
    assert(take() == a && take() == b && !take() && detached && !head);
    assert(put(a));
    a->next = a;
    assert(!take() && detached && !head);
    // Cross-class links and the punched-page flag.
    b->size = 256 | arena::freeBit;
    head = b;
    assert(!take() && detached && !head);
    struct alignas(64) Pool { uint8_t reserved[64]; Block value; uint8_t data[65536]; };
    auto large = std::make_unique<Pool>();
    large->value.size = 65536;
    assert(arena::release(head, &large->value, 65536, true));
    assert(arena::take(head, reinterpret_cast<uintptr_t>(large.get()), 64, sizeof(Pool),
                       65536, punched, detached) == &large->value);
    assert(punched && !detached && !head && large->value.size == 65536);
    puts("Shared arena ownership, invalid links, duplicate free and punched pages passed");
}

static void startupChecks()
{
    using namespace honguo;
    constexpr auto search = "/Applications/Spotlight.app/Spotlight";
    PhoneSwitchBudget budget;
    constexpr unsigned soft = 338 * 1024;
    constexpr int64_t t = 1'000'000'000;
    assert(budget.retain(t, 18, false, soft-1, false, false));
    assert(budget.retain(2*t, 27, false, 346424, false, false));
    assert(budget.retain(3*t, 27, false, soft, false, false));
    assert(budget.retain(4*t, 27, false, 338768, false, false));
    assert(!budget.aboveSince);
    assert(budget.retain(5*t, 24, false, soft, false, false));
    assert(!budget.retain(7*t, 24, false, soft, false, false));
    budget = {};
    assert(!budget.retain(t, 23, false, soft, false, false));
    assert(!budget.retain(t, 30, false, 342*1024, false, false));
    assert(!budget.retain(t, 17, false, soft-1, false, false));
    assert(!budget.retain(t, 27, true, soft-1, false, false));
    assert(!budget.retain(t, 27, false, 0, false, false));
    assert(!budget.retain(t, 27, false, soft-1, true, false));
    assert(!budget.retain(t, 27, false, soft-1, false, true));
    PhoneSearch access;
    unsigned checks = 0;
    bool foreground = true;
    auto inApp = [&] { ++checks; return foreground; };
    for (auto stage : {PhoneWork::OpeningHome, PhoneWork::FirstInteraction, PhoneWork::Idle})
        assert(access.defer(search, stage, 60, inApp));
    assert(!access.defer(search, PhoneWork::Installing, 60, inApp));
    assert(!access.defer("/Applications/Test.app/Spotlight", PhoneWork::Idle, 60, inApp));
    assert(!checks);
    access.touchUs.store(80);
    assert(access.defer(search, PhoneWork::Idle, 800, inApp));
    assert(checks == 1 && !access.touchUs.load());
    foreground = false;
    assert(access.defer(search, PhoneWork::Idle, 810, inApp));
    assert(checks == 1);
    access.touchUs.store(820);
    for (auto stage : {PhoneWork::OpeningHome, PhoneWork::FirstInteraction, PhoneWork::Idle})
        assert(!access.defer(search, stage, 900, inApp));
    foreground = true;
    access.directUs.store(920);
    assert(!access.defer(search, PhoneWork::Idle, 930, inApp));
    assert(checks == 4);
    assert(access.defer(search, PhoneWork::Idle, 5'000'920, inApp));
    access.reset();
    assert(!access.touchUs.load() && !access.directUs.load());
    access.touchUs.store(1000);
    assert(access.defer(search, PhoneWork::Idle, 1050, [&] {
        access.touchUs.store(1060);
        return true;
    }));
    assert(access.touchUs.load() == 1060);
    static_assert(!recentSearchInput(0, 15) && !recentSearchInput(200, 199));
    static_assert(recentSearchInput(200, 200) && recentSearchInput(200, 5'000'199));
    static_assert(!recentSearchInput(200, 5'000'200));
    // The old session-wide latch let idle Spotlight restart long after
    // opening a menu, Control Center or Preferences. Replay those paths.
    PhoneGesture finger;
    assert(!finger.canSearch(0, .61f, .24f) && !finger.canSearch(2, .61f, .24f));
    assert(!finger.canSearch(0, .90f, .01f) && !finger.canSearch(1, .89f, .34f));
    assert(!finger.canSearch(2, .88f, .67f) && !finger.down);
    assert(!finger.canSearch(0, .61f, .465f) && !finger.canSearch(2, .61f, .465f));
    assert(!finger.canSearch(0, .50f, .99f) && !finger.canSearch(1, .51f, .88f));
    assert(!finger.canSearch(2, .50f, .53f) && !finger.down);
    assert(!finger.canSearch(0, .50f, .62f) && !finger.canSearch(2, .50f, .32f));
    assert(!finger.canSearch(0, .10f, .82f) && !finger.canSearch(2, .10f, .82f));
    assert(!finger.canSearch(0, .92f, .77f));
    assert(!finger.canSearch(1, .51f, .76f));
    assert(!finger.canSearch(2, .07f, .78f));
    assert(!finger.down);
    assert(!finger.canSearch(0, .08f, .77f));
    assert(!finger.canSearch(2, .92f, .75f));
    assert(!finger.canSearch(0, .50f, .84f));
    assert(finger.canSearch(2, .51f, .84f) && !finger.down);
    assert(!finger.canSearch(0, .50f, .24f));
    assert(finger.canSearch(1, .51f, .28f));
    assert(!finger.canSearch(0, .50f, .24f));
    assert(!finger.canSearch(3, .50f, .24f) && !finger.down);
    assert(!finger.canSearch(1, .50f, .44f));
    assert(!finger.canSearch(0, .5f, .6f));
    assert(finger.canSearch(2, .5f, .7f));
    assert(!validPhoneWork(PhoneWork(0)) && !validPhoneWork(PhoneWork(255)));
    static_assert(phoneSignal(true, -56, 4) == 227 && phoneSignal(true, -75, 2) == 302);
    static_assert(phoneSignal(false, -56, 4) == 0 && phoneSignal(true, 0, 4) == 0);
    static_assert(phoneSignal(true, -56, -1) == 0 && phoneSignal(true, -128, 0) == 0);
    PhoneControl next{};
    assert(next.valid());
    for (int dbm = -127; dbm < 0; ++dbm) for (int level = 0; level <= 4; ++level) {
        next.wifi = phoneSignal(true, dbm, level);
        assert(next.valid() && next.wifi >> 2 == -dbm && (next.wifi & 3));
    }
    static_assert(!phoneCell(0) && !phoneCell(7) && !phoneCell(63));
    static_assert(phoneCell(5 * 8 + 4) == 6 * 8 + 4);
    static_assert(phoneCell(6 * 8 + 3) == 10 * 8 + 3);
    next.primary = phoneCell(6 * 8 + 3);
    next.secondary = phoneCell(3 * 8 + 1);
    assert(next.valid() && (next.status() & 511) == next.wifi);
    assert(((next.status() >> 9) & 127) == next.primary && (next.status() >> 16) == next.secondary);
    next.secondary = 255;
    assert(!next.valid());
    next.secondary = 0;
    next.wifi = 512;
    assert(!next.valid());
    next.wifi = -2;
    assert(!next.valid());
    constexpr unsigned initial = 1 | phoneShellEntered | 16;
    constexpr unsigned restarted = initial | phoneShellRestarted;
    assert(livePrograms(initial, 27) == initial);
    assert(livePrograms(initial, -27) == (restarted & ~phoneShellEntered));
    assert(!(livePrograms(initial, 0) & phoneShellEntered));
    assert(!shellChanged(0, 27) && !shellChanged(27, 27) && !shellChanged(27, 0));
    assert(shellChanged(27, -27) && shellChanged(-27, 116) && shellChanged(27, 116));
    assert(shellChanged(0, -27) && !shellChanged(-27, -27));
    assert(reportedPrograms(initial, 0, 42) == initial);
    assert(reportedPrograms(restarted, 42, 42) == (restarted & ~phoneShellEntered));
    assert(!(reportedPrograms(restarted, 42, 0) & phoneShellEntered));
    assert(reportedPrograms(restarted, 42, 43) == restarted);
    assert(reportedPrograms(restarted, 0, 43) == restarted);
    cache_text::Later later;
    later.arm(101, 0);
    assert(later.claim(101, 3000000) == 1 && !later.claim(101, 9000000));
    assert(later.claim(101, 18000000) == 2 && !later.claim(101, 40000000));
    later.arm(101, 0, true);
    unsigned expected = 0;
    for (uint64_t sec : {3, 9, 18, 40, 80}) {
        const auto now = sec * 1000000;
        assert(!later.claim(101, now - 1));
        assert(later.claim(101, now) == ++expected && !later.claim(101, now));
    }
    later.arm(101, 0, true);
    assert(later.claim(101, 38000000) == 1 && !later.claim(101, 40000000));
    assert(!later.claim(102, 80000000) && !later.claim(101, 80000001));
    Decoder screen;
    screen.frames = 2;
    screen.frame.width = 80;
    screen.frame.height = 120;
    screen.frame.pixels.resize(80 * 120 * 4);
    for (unsigned offset = 3; offset < screen.imageSize(); offset += 4) screen.frame.pixels[offset] = 255;
    assert(!screen.hasScreenContent());
    for (unsigned y = 48; y < 72; ++y)
        for (unsigned x = 30; x < 50; ++x)
            screen.frame.pixels[4 * (y * 80 + x)] = 255;
    assert(screen.hasColorVariation() && !screen.hasScreenContent());
    for (unsigned i = 0; i < 80 * 120; ++i) screen.frame.pixels[4 * i + 1] = i % 80;
    assert(screen.hasScreenContent());
    screen.power = false;
    assert(!screen.hasScreenContent());
    screen.power = true;
    screen.frame.pixels.resize(80 * 4);
    assert(!screen.hasScreenContent());
    PhoneStartup poster;
    assert(validPhoneWork(PhoneWork::LoadingPoster));
    assert(poster.sample(21000, false, false, phoneShellEntered) == PhoneWork::Starting);
    assert(poster.sample(26270, false, false, phonePosterEntered | phoneShellEntered) == PhoneWork::LoadingPoster);
    assert(poster.sample(52510, true, false, phonePosterEntered) == PhoneWork::OpeningHome);
    assert(validPhoneWork(PhoneWork::FirstInteraction));
    assert(poster.sample(57680, false, true, phonePosterEntered) == PhoneWork::FirstInteraction);
    assert(poster.sample(77679, false, true) == PhoneWork::FirstInteraction);
    assert(poster.sample(77680, true, true) == PhoneWork::Idle && poster.finished);
    assert(PhoneStartup{}.sample(90000, false, false, phonePosterEntered) == PhoneWork::Idle);
    PhoneStartup first;
    assert(first.sample(1, false, false) == PhoneWork::Starting);
    assert(first.sample(89999, false, false) == PhoneWork::Starting);
    assert(first.sample(90000, false, false) == PhoneWork::Idle);
    assert(first.sample(130000, true, false) == PhoneWork::OpeningHome);
    assert(first.sample(209999, false, false) == PhoneWork::OpeningHome);
    assert(first.sample(210000, true, false) == PhoneWork::Idle);
    assert(first.sample(210001, true, false) == PhoneWork::Idle && first.finished);
    first.restart(350000);
    assert(!first.finished && first.readyAt == -1 && first.paintedAt == -1);
    assert(first.sample(350010, false, false, phonePosterEntered) == PhoneWork::LoadingPoster);
    assert(first.sample(381000, true, false) == PhoneWork::OpeningHome);
    assert(first.sample(392000, true, true) == PhoneWork::FirstInteraction);
    assert(first.sample(412000, true, true) == PhoneWork::Idle);
    first.restart(412010);
    assert(first.sample(412020, false, false) == PhoneWork::Starting);
    assert(first.sample(622010, false, false) == PhoneWork::Idle && first.finished);
    first.restart(700000);
    assert(first.sample(600000, false, false) == PhoneWork::Idle);
    PhoneStartup duringBoot;
    duringBoot.restart(86800);
    assert(duringBoot.sample(91500, false, false, phonePosterEntered) == PhoneWork::LoadingPoster);
    assert(duringBoot.sample(176800, false, false) == PhoneWork::Idle);
    PhoneStartup stalled;
    assert(stalled.sample(50000, true, false) == PhoneWork::OpeningHome);
    assert(stalled.sample(149999, true, false) == PhoneWork::OpeningHome);
    assert(stalled.sample(150000, true, false) == PhoneWork::Idle && stalled.finished);
    PhoneStartup fast;
    assert(fast.sample(7010, true, false) == PhoneWork::OpeningHome);
    assert(fast.sample(9100, false, true) == PhoneWork::FirstInteraction);
    assert(fast.sample(29100, true, false) == PhoneWork::Idle && fast.finished);
    PhoneStartup late;
    assert(late.sample(209000, true, false) == PhoneWork::OpeningHome);
    assert(late.sample(210000, true, false) == PhoneWork::Idle && late.finished);
    const std::string evidence =
        "ikernel: abort_with_payload (pid 1 /sbin/launchd) namespace 7 code 0x1: "
        "assertion failed: 24B156: launchd + 257104 [B6C82430-974D-3E03-AE51-F9AFD8EEC778]: 0x0\n"
        "host-session-end ms=133000694 leader=45440 exit=134 signal=0 supervisorError=0 phase=-\n";
    assert(knownLaunchAbort(evidence, 45440));
    assert(!knownLaunchAbort(evidence, 4544));
    for (std::string key : {"pid 1", "257104", "24B156", "exit=134", "signal=0", "supervisorError=0"}) {
        auto mismatch = evidence;
        mismatch[mismatch.find(key) + key.size()-1] = '9';
        assert(!knownLaunchAbort(mismatch, 45440));
    }
    puts("Boot checks: early exit signature, deadline, first frame and timeout passed");
}

// Exercise both the NEON blocks and the short final span on the phone.
// The ordinary socket encoder provides an independent complete image.
static void formatChecks()
{
    using idroid::hostlink::Picture;
    constexpr auto pitch = width * 4 + 16;
    std::vector<uint8_t> source(pitch * 2 * height);
    auto a = std::make_unique<Plane>();
    auto b = std::make_unique<Plane>();
    Picture p{source.data(), width, height, pitch, false, true};
    Scanout socket;
    auto set = [&](unsigned x, unsigned y, uint32_t color) {
        memcpy(source.data() + y * pitch + x * 4, &color, sizeof color);
    };
    constexpr uint32_t xr = 894u << 20 | 639u << 10 | 385u;
    set(31, 50, xr);
    set(779, 0, xr);
    assert(Scanout::draw(p, *a, nullptr));
    const uint8_t rgba[4] = {255, 128, 1, 255};
    assert(!memcmp(a->pixels + (50 * width + 31) * 4, rgba, 4));
    assert(!memcmp(a->pixels + (width - 1) * 4, rgba, 4));
    auto full = socket.read(p, 1, false);
    assert(full.size == bytes && !memcmp(full.data, a->pixels, bytes));
    assert(!Scanout::draw(p, *b, a->pixels));
    assert(!socket.read(p, 2, true).size);
    set(32, 50, xr);
    set(width - 1, 50, xr);
    assert(Scanout::draw(p, *b, a->pixels));
    assert(b->damage[50] == (2u | (1u << 24)));
    auto row = socket.read(p, 3, true);
    assert(row.header[0] == honguo::panel::kRows && row.header[1] == 50 && row.size == width * 4);
    assert(!memcmp(row.data, b->pixels + width * 4 * 50, row.size));
    p.rgba16f = true;
    assert(!Scanout::draw(p, *a, b->pixels));
    p.bgr10xr = false;
    p.bytes_per_row = pitch * 2;
    const _Float16 hdr[4] = {1.25f, 0.5f, -0.5f, 0.0f};
    memcpy(source.data(), hdr, sizeof hdr);
    assert(Scanout::draw(p, *a, b->pixels));
    assert(a->pixels[0] == 255 && a->pixels[1] == 128 && !a->pixels[2] && a->pixels[3] == 255);
    assert(!Scanout::draw(p, *b, a->pixels));
    p.bytes_per_row = width * 8 - 1;
    assert(!Scanout::draw(p, *a, nullptr));
    p.width = width - 1;
    assert(!Scanout::draw(p, *a, nullptr));
    puts("Extended BGR, float16, alpha, pitched rows and socket encoder passed");
}

// Stress the same atomic hand-off with small planes. A slow consumer can
// skip publications, but a frame must never tear or move backwards.
struct Stress {
    Exchange exchange;
    static constexpr uint32_t last = 100000;
    uint32_t planes[3][128]{};
    void produce()
    {
        for (uint32_t i = 1; i <= last; ++i) {
            auto& row = planes[exchange.writing];
            for (uint32_t j = 0; j < 128; ++j) row[j] = i ^ j;
            exchange.publish();
        }
    }
    void consume()
    {
        uint32_t seen = 0;
        while (seen < last) {
            if (!exchange.acquire()) continue;
            const auto& row = planes[exchange.reading];
            const auto seq = row[0];
            assert(seq > seen && seq <= last);
            for (uint32_t j = 1; j < 128; ++j) assert((row[j] ^ j) == seq);
            seen = seq;
        }
    }
};

static void stressChecks()
{
    Stress state;
#ifdef _WIN32
    auto produce = [](void *p) -> unsigned {
        static_cast<Stress *>(p)->produce();
        return 0;
    };
    auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, produce, &state, 0, nullptr));
    assert(thread);
    state.consume();
    assert(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0);
    CloseHandle(thread);
#else
    std::thread thread([&state] { state.produce(); });
    state.consume();
    thread.join();
#endif
    puts("Shared phone panel: 100000 concurrent publications passed");
}

int main()
{
    honguo::panel::WindowStamps stamps;
    for (unsigned i = 0; i < 8; ++i) {
        auto& stamp = stamps.get(8 * i);
        assert(!stamp.revision);
        stamp.revision = i+1;
    }
    for (unsigned i = 0; i < 8; ++i) assert(stamps.get(8 * i).revision == i+1);
    assert(!stamps.get(99).revision);
    stamps.get(99).revision = 9;
    assert(stamps.get(8).revision == 2 && !stamps.get(0).revision);
    stamps = {};
    assert(!stamps.get(8).revision);
    arenaChecks();
    startupChecks();
    stressChecks();
    formatChecks();
    auto pool = std::make_unique<Pool>();
    pool->state.client = 123;
    current.store(pool.get());
    std::vector<uint8_t> data(bytes);
    std::vector<uint8_t> output(bytes);
    idroid::hostlink::Picture pic{data.data(), width, height, width * 4, false};
    Decoder decoder;
    assert(!record(decoder, notice, width + 1, height));
    decoder = {};
    {
        assert(scanLimit(0) == 60 && scanLimit(24) == 60 && scanLimit(60) == 60);
        assert(scanLimit(90) == 90 && scanLimit(120) == 120);
        assert(scanLimit(144) == 120 && scanLimit(241) == 60);
        pool->state.scanLimit = 120;
        Publisher untrusted;
        untrusted.attach(321);
        assert(!untrusted.next() && untrusted.limit() == 60);
        Publisher sender;
        sender.attach(123);
        assert(sender.limit() == 120);
        Publisher duplicate;
        duplicate.attach(123);
        assert(!duplicate.next());
        auto send = [&](uint8_t red) {
            data[2] = red;
            auto *plane = sender.next();
            assert(plane && plane != decoder.shared);
            const bool changed = Scanout::draw(pic, *plane, sender.previous());
            if (changed) sender.publish(*plane);
            return changed;
        };
        assert(send(1));
        assert(record(decoder, notice, width, height));
        assert(decoder.frames == 1 && decoder.hasColorVariation());
        honguo::panel::Stamp before;
        assert(decoder.copy(output.data(), width * 4, {}, &before) == bytes);
        assert(!send(1));
        assert(send(2));
        assert(send(3));
        assert(send(4));
        // Overfill the queue without changing any bytes being presented.
        assert(decoder.imageData()[0] == 1);
        assert(record(decoder, notice, width, height));
        assert(record(decoder, notice, width, height));
        assert(record(decoder, notice, width, height));
        assert(decoder.frames == 2 && decoder.imageData()[0] == 4);
        // Skipped serials invalidate even a previously initialized buffer.
        honguo::panel::Stamp previous;
        assert(decoder.copy(output.data(), width * 4, before, &previous) == bytes);
        for (uint8_t c : {1, 4, 1, 4}) {
            assert(send(c));
            assert(record(decoder, notice, width, height));
            assert(decoder.copy(output.data(), width * 4, previous, &previous) == span * 4);
            assert(output[0] == c && output[3] == 255 && output.back() == 255);
        }
        const auto old = previous;
        data[width * 4 * 111 + 2] = 22;
        assert(send(4) && record(decoder, notice, width, height));
        assert(decoder.copy(output.data(), width * 4, previous, &previous) == span * 4);
        assert(output[width * 4 * 111] == 22);
        data[width * 4 * (height - 1) + 2] = 99;
        assert(send(4) && record(decoder, notice, width, height));
        // A second window buffer missed both updates, but not a publication.
        assert(decoder.copy(output.data(), width * 4, old, &previous) == span * 8);
        assert(output[width * 4 * (height - 1)] == 99);
        // Two non-adjacent changes in the same row and a short final
        // span. Never copy across the row or into window padding.
        const size_t last = (height - 1) * width * 4;
        data[last + 2] = 52;
        data[last + (width - 1) * 4 + 2] = 101;
        assert(send(4) && record(decoder, notice, width, height));
        assert(decoder.copy(output.data(), width * 4, previous, &previous) == (span + width % span) * 4);
        assert(output[last] == 52 && output[last + (width - 1) * 4] == 101);
        assert(decoder.copy(output.data(), width * 4, previous) == 0);

        // Arbitrarily rotated native buffers, including a stale one.
        constexpr size_t pitch = width * 4 + 16;
        std::vector<uint8_t> buffers[3];
        honguo::panel::Stamp stamps[3]{};
        for (auto& b : buffers) b.assign(pitch * height, 0x6f);
        uint32_t seed = 41;
        auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed; };
        for (unsigned i : {0u,1u,2u,0u,0u,1u,0u,1u,0u,1u,0u,1u,2u,2u,0u,1u,2u}) {
            for (int j = 0; j < 45; ++j) {
                const auto x = rnd() % width, y = rnd() % height;
                data[(y * width + x) * 4 + 2] ^= 0x6d;
            }
            assert(send(4) && record(decoder, notice, width, height));
            auto& b = buffers[i];
            const auto age = previous.revision + 1 - stamps[i].revision;
            const auto n = decoder.copy(b.data(), pitch, stamps[i], &stamps[i]);
            if (age > DamageHistory::capacity) assert(n == bytes);
            else assert(n > 0 && n < bytes);
            for (size_t y = 0; y < height; ++y) {
                const auto *d = b.data() + y * pitch;
                assert(!memcmp(d, decoder.imageData() + y * width * 4, width * 4));
                for (size_t x = 0; x < width; ++x)
                    assert(d[x * 4] == data[(y * width + x) * 4 + 2] && d[x * 4 + 3] == 255);
                for (size_t x = width * 4; x < pitch; ++x) assert(d[x] == 0x6f);
            }
            previous = stamps[i];
        }
        puts("Native damage: edge spans, padding, 3 rotated buffers, stale fallback and pixels passed");
        sender.reset();
        assert(send(4) && record(decoder, notice, width, height));
        assert(decoder.copy(output.data(), width * 4, previous, &previous) == bytes);
        assert(record(decoder, honguo::panel::tag("IDPW"), 0, 0));
        decoder.copy(output.data(), width * 4);
        assert(!output[0] && output[3] == 255);
        assert(record(decoder, honguo::panel::tag("IDPW"), 1, 0));
        // A reconnect can follow a send that did not deliver its notification.
        assert(send(5));
    }
    Publisher second;
    second.attach(123);
    auto *plane = second.next();
    assert(plane && plane != decoder.shared);
    assert(Scanout::draw(pic, *plane, second.previous()));
    second.publish(*plane);
    assert(record(decoder, notice, width, height));
    assert(decoder.imageData()[0] == 5);
    // Ordinary socket image plus a row delta must still work after a mode change.
    assert(record(decoder, honguo::panel::kFullFrame, 1, 2));
    const uint8_t pixels[8]{8, 1, 2, 255, 9, 3, 4, 255};
    assert(decoder.feed(pixels, sizeof pixels));
    assert(!decoder.shared && decoder.imageSize() == 8 && decoder.imageData()[4] == 9);
    assert(record(decoder, honguo::panel::kRows, 1, 1));
    assert(decoder.feed(pixels, 4) && decoder.imageData()[4] == 8);
    current.store(nullptr);
    assert(!record(decoder, notice, width, height));
    puts("Shared phone panel: ownership, coalescing, pixels, reconnect and fallback passed");
}
