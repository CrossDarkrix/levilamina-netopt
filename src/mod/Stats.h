#pragma once
// Phase 1 measurement core. No LeviLamina includes: unit-testable standalone.
#include <array>
#include <atomic>
#include <cstdint>
#include <string>

namespace netopt {

struct PacketStat {
    std::atomic<uint64_t> count{0};
    std::atomic<uint64_t> bytes{0};
};

class Stats {
public:
    static constexpr int kMaxPacketId = 1024;

    static Stats& getInstance() {
        static Stats instance;
        return instance;
    }

    std::atomic<bool> enabled{true};

    void onSend(int id, std::string_view name, uint64_t size) { record(mSent, id, name, size); }
    void onRecv(int id, std::string_view name, uint64_t size) { record(mRecv, id, name, size); }
    // Fallback sender-hook counter (kept separate to avoid double counting).
    void onSendViaSenderHook(int id, std::string_view name) { record(mSentViaSender, id, name, 0); }

    void reset();
    // Human-readable top-N report. topN <= 0 means 15.
    std::string formatReport(int topN) const;

private:
    struct Direction {
        std::array<PacketStat, kMaxPacketId> byId;
        std::array<std::string, kMaxPacketId> names;
        std::atomic<uint64_t> totalCount{0};
        std::atomic<uint64_t> totalBytes{0};
        std::atomic<uint64_t> outOfRange{0};
    };
    Direction mSent;
    Direction mRecv;
    Direction mSentViaSender;

    void record(Direction& dir, int id, std::string_view name, uint64_t size);
    static std::string formatDirection(char const* label, Direction const& dir, int topN);
};

} // namespace netopt
