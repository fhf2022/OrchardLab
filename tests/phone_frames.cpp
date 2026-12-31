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

static void startupChecks()
{
    using namespace honguo;
    assert(!validPhoneWork(PhoneWork(0)) && !validPhoneWork(PhoneWork(255)));
    constexpr unsigned initial = 1 | phoneShellEntered | 16;
    constexpr unsigned restarted = initial | phoneShellRestarted;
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
    PhoneStartup first;
    assert(first.sample(1, false, 0) == PhoneWork::Starting);
    assert(first.sample(89999, false, 1) == PhoneWork::Starting);
    assert(first.sample(90000, false, 1) == PhoneWork::Idle);
    assert(first.sample(130000, true, 1) == PhoneWork::OpeningHome);
    assert(first.sample(209999, false, 1) == PhoneWork::OpeningHome);
    assert(first.sample(210000, true, 1) == PhoneWork::Idle);
    assert(first.sample(210001, true, 1) == PhoneWork::Idle && first.finished);
    PhoneStartup stalled;
    assert(stalled.sample(50000, true, 1) == PhoneWork::OpeningHome);
    assert(stalled.sample(149999, true, 1) == PhoneWork::OpeningHome);
    assert(stalled.sample(150000, true, 1) == PhoneWork::Idle && stalled.finished);
    PhoneStartup fast;
    assert(fast.sample(7010, true, 1) == PhoneWork::OpeningHome);
    assert(fast.sample(9100, false, 2) == PhoneWork::Idle);
    assert(fast.sample(9110, true, 0) == PhoneWork::Idle && fast.finished);
    PhoneStartup late;
    assert(late.sample(209000, true, 1) == PhoneWork::OpeningHome);
    assert(late.sample(210000, true, 1) == PhoneWork::Idle && late.finished);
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
        Publisher untrusted;
        untrusted.attach(321);
        assert(!untrusted.next());
        Publisher sender;
        sender.attach(123);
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
