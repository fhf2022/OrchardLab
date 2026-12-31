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
    assert(deferSearchPreview(search, PhoneWork::OpeningHome, false));
    assert(deferSearchPreview(search, PhoneWork::FirstInteraction, false));
    assert(!deferSearchPreview(search, PhoneWork::FirstInteraction, true));
    assert(!deferSearchPreview(search, PhoneWork::OpeningHome, true));
    assert(!deferSearchPreview(search, PhoneWork::Installing, false));
    assert(deferSearchPreview(search, PhoneWork::Idle, false));
    assert(!deferSearchPreview(search, PhoneWork::Idle, true));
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
    assert(!deferSearchPreview("/Applications/Test.app/Spotlight", PhoneWork::OpeningHome, false));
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
    arenaChecks();
    startupChecks();
    stressChecks();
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
            uint32_t top = 0, end = 0;
            const bool changed = Scanout::draw(pic, plane->pixels, sender.previous(), &top, &end);
            if (changed) sender.publish(*plane, top, end);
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
            assert(decoder.copy(output.data(), width * 4, previous, &previous) == width * 4);
            assert(output[0] == c && output[3] == 255 && output.back() == 255);
        }
        const auto old = previous;
        data[width * 4 * 111 + 2] = 22;
        assert(send(4) && record(decoder, notice, width, height));
        assert(decoder.copy(output.data(), width * 4, previous, &previous) == width * 4);
        assert(output[width * 4 * 111] == 22);
        data[width * 4 * (height - 1) + 2] = 99;
        assert(send(4) && record(decoder, notice, width, height));
        // A second window buffer missed both updates, but not a publication.
        assert(decoder.copy(output.data(), width * 4, old, &previous) == width * 8);
        assert(output[width * 4 * (height - 1)] == 99);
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
    assert(Scanout::draw(pic, plane->pixels, second.previous()));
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
