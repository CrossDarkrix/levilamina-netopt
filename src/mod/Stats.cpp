#include "mod/Stats.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace netopt {

void Stats::record(Direction& dir, int id, std::string_view name, uint64_t size) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    dir.totalCount.fetch_add(1, std::memory_order_relaxed);
    dir.totalBytes.fetch_add(size, std::memory_order_relaxed);
    if (id < 0 || id >= kMaxPacketId) {
        dir.outOfRange.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    auto& stat = dir.byId[static_cast<size_t>(id)];
    stat.count.fetch_add(1, std::memory_order_relaxed);
    stat.bytes.fetch_add(size, std::memory_order_relaxed);
    if (dir.names[static_cast<size_t>(id)].empty() && !name.empty()) {
        // Benign race: worst case the same name is written twice.
        dir.names[static_cast<size_t>(id)] = std::string(name);
    }
}

void Stats::reset() {
    for (auto* dir : {&mSent, &mRecv, &mSentViaSender}) {
        for (auto& stat : dir->byId) {
            stat.count.store(0, std::memory_order_relaxed);
            stat.bytes.store(0, std::memory_order_relaxed);
        }
        dir->totalCount.store(0, std::memory_order_relaxed);
        dir->totalBytes.store(0, std::memory_order_relaxed);
        dir->outOfRange.store(0, std::memory_order_relaxed);
    }
}

std::string Stats::formatDirection(char const* label, Direction const& dir, int topN) {
    struct Row { int id; uint64_t count; uint64_t bytes; };
    std::vector<Row> rows;
    for (int id = 0; id < kMaxPacketId; ++id) {
        uint64_t count = dir.byId[static_cast<size_t>(id)].count.load(std::memory_order_relaxed);
        if (count == 0) continue;
        rows.push_back({id, count, dir.byId[static_cast<size_t>(id)].bytes.load(std::memory_order_relaxed)});
    }
    std::sort(rows.begin(), rows.end(), [](Row const& a, Row const& b) { return a.bytes > b.bytes; });

    char buf[256];
    std::snprintf(buf, sizeof(buf), "[%s] total %llu packets, %llu bytes (out-of-range id: %llu)\n",
                  label,
                  static_cast<unsigned long long>(dir.totalCount.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(dir.totalBytes.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(dir.outOfRange.load(std::memory_order_relaxed)));
    std::string out = buf;
    int shown = 0;
    for (auto const& row : rows) {
        if (shown++ >= topN) break;
        auto const& name = dir.names[static_cast<size_t>(row.id)];
        std::snprintf(buf, sizeof(buf), "  id=%d %-40s count=%llu bytes=%llu avg=%.1f\n",
                      row.id, name.empty() ? "(unknown)" : name.c_str(),
                      static_cast<unsigned long long>(row.count),
                      static_cast<unsigned long long>(row.bytes),
                      row.count ? static_cast<double>(row.bytes) / static_cast<double>(row.count) : 0.0);
        out += buf;
    }
    if (rows.empty()) out += "  (no packets recorded yet)\n";
    return out;
}

std::string Stats::formatReport(int topN) const {
    if (topN <= 0) topN = 15;
    std::string out = "NetOptClient Phase1 stats (measure only)\n";
    out += formatDirection("sent", mSent, topN);
    out += formatDirection("recv", mRecv, topN);
    if (mSentViaSender.totalCount.load(std::memory_order_relaxed) > 0) {
        out += formatDirection("sent-via-sender-hook", mSentViaSender, topN);
    }
    return out;
}

} // namespace netopt
