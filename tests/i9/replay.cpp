// Replay the Rust controller's exact input through the production host queue.
// The test drives dispatch and completion. No UI, consent or GPU thread starts.
#include "host.h"
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {
void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

struct Replay {
    std::unique_ptr<VgHost> host;
    std::shared_ptr<winrt::handle> cancel;
    // Native priority requests and queue contenders take their own tickets.
    uint64_t ticket{}, active{}, retired{}, epoch{}, controllerSeq{};
    bool blocked{}, live{}, wanted{};

    char offer() const { return !wanted || blocked || active ? '-' : live ? 'A' : 'Q'; }
    VgCmd command(uint32_t op, uint32_t flags = 0)
    {
        VgCmd cmd{sizeof(VgCmd), op, ++ticket, epoch, flags};
        cmd.edge = 1;
        return cmd;
    }

    void dispatch(const VgCmd& cmd)
    {
        check(vg_submit(host.get(), &cmd) == VG_OK, "admission");
        const auto next = host->next();
        check(next && next->seq == cmd.seq && next->op == cmd.op && next->flags == cmd.flags,
              "wrong dispatch");
    }

    void expect(uint64_t seq, uint32_t kind)
    {
        VgEvent reply{sizeof(VgEvent)};
        check(vg_poll(host.get(), 0, &reply) == VG_OK && reply.seq == seq &&
              reply.kind == kind && reply.epoch == epoch, "wrong or missing reply");
    }

    void publish()
    {
        host->publish(epoch, live ? VG_LIVE : VG_SOLID, blocked ? VG_PRESENTATION : live ? 0u : VG_MANUAL);
        expect(0, VG_STATE);
    }

    void rejected()
    {
        if (!active) return;
        check(cancel && WaitForSingleObject(cancel->get(), 0) == WAIT_OBJECT_0, "source not cancelled");
        host->complete(active, VG_APPLIED); // A dispatched operation races the stop.
        expect(active, VG_REJECTED);
        retired = active;
        active = 0;
        cancel.reset();
    }

    void advance(char event)
    {
        if (event == 'R') {
            if (host) {
                check(vg_stop(host.get(), 0) == VG_OK, "disconnect");
                rejected();
                const auto late = command(VG_RETRY);
                check(vg_submit(host.get(), &late) == VG_CLOSING, "closed host accepted work");
            }
            host = std::make_unique<VgHost>();
            blocked = live = wanted = false;
            epoch = 1;
            ticket = 0;
            controllerSeq = 2; // The solid startup consumed sequence 1.
            publish();
            const auto start = command(VG_SYNC, VG_PAUSE);
            dispatch(start);
            retired = start.seq;
            host->complete(retired, VG_QUIESCED);
            expect(retired, VG_QUIESCED);
        } else if (event == '5') {
            host->intent(VG_WANT_CLEAR);
            expect(0, VG_INTENT);
            wanted = !blocked;
        } else if (event == 'B' || event == 'S') {
            if (offer() == '-') return;
            if (event == 'B') dispatch(command(VG_RETRY));
            const auto cmd = live ? command(VG_APPLY) : command(VG_SYNC, VG_ALLOW | VG_RESUME);
            if (event == 'B') {
                check(vg_submit(host.get(), &cmd) == VG_BUSY, "busy consumed a choice");
                host->complete(cmd.seq - 1, VG_REJECTED);
                expect(cmd.seq - 1, VG_REJECTED);
            } else {
                dispatch(cmd);
                cancel = host->arm(active = cmd.seq);
                check(cancel && WaitForSingleObject(cancel->get(), 0) == WAIT_TIMEOUT, "invalid arm");
                wanted = false;
                ++controllerSeq;
            }
        } else if (event == 'G') {
            if (!active) return;
            check(!blocked, "grant while protected");
            live = true;
            publish();
            host->complete(active, VG_APPLIED);
            expect(active, VG_APPLIED);
            retired = active;
            active = 0;
            cancel.reset();
        } else if (event == '4' || event == 'T' || event == 'D') {
            auto stop = command(VG_INHIBIT);
            --stop.epoch; // An old layout cannot prevent revocation.
            dispatch(stop);
            rejected();
            blocked |= event == '4';
            wanted = live = false;
            ++epoch;
            publish();
            host->complete(stop.seq, VG_QUIESCED);
            expect(stop.seq, VG_QUIESCED);
        } else if (event == 'U') {
            if (!blocked) return;
            blocked = false;
            ++epoch;
            publish();
        } else if (event == 'L') {
            host->complete(retired, VG_APPLIED);
            auto stale = command(VG_SYNC, VG_ALLOW | VG_RESUME);
            --stale.epoch;
            VgEvent out{sizeof(VgEvent)};
            check(vg_submit(host.get(), &stale) == VG_EXPIRED &&
                  vg_poll(host.get(), 0, &out) == VG_TIMEOUT, "old grant or duplicate reply");
        } else throw std::runtime_error("unknown event");
    }
};
} // namespace

int main()
{
    std::ifstream trace("i9-r1.trace");
    unsigned seed{}, step{}, id{}, index{};
    uint64_t epoch{}, seq{};
    char event{'?'}, action{};
    try {
        for (seed = 1; seed <= 10; ++seed) {
            Replay replay;
            for (step = 0; step < 1000; ++step) {
                check((trace >> id >> index >> event >> epoch >> action >> seq) && id == seed &&
                      index == step && (step || event == 'R'), "missing or unordered controller trace");
                replay.advance(event);
                check(epoch == replay.epoch && action == replay.offer() &&
                      seq == (action == '-' ? 0 : replay.controllerSeq), "controller divergence");
            }
        }
        check(!(trace >> event), "extra trace data");
        std::puts("R1 Controller + VgHost: 10 seeds x 1000 events, protection, Busy, stale and restart passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "R1 seed=%u step=%u event=%c: %s\n", seed, step, event, error.what());
        return 1;
    }
}
