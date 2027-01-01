#pragma once

#include "ll/api/mod/NativeMod.h"

namespace netopt {

struct Config {
    int  version = 1;
    bool enabled = true;
    bool measureOnly = true;
    // Primary measurement: hook NetworkStatistics::packetSentTo/packetReceivedFrom
    // (gives packet + serialized size in both directions).
    bool useObserverHooks = true;
    // Fallback/comparison: hook LoopbackPacketSender::sendToServer (count only).
    // Kept in a separate counter so enabling both never double-counts the main stats.
    bool useSenderHook = false;
    int  logIntervalSec = 60;
    int  topN = 15;
};

class NetOptClient {
public:
    static NetOptClient& getInstance();

    NetOptClient() : mSelf(*ll::mod::NativeMod::current()) {}

    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }
    [[nodiscard]] Config const& getConfig() const { return mConfig; }

    bool load();
    bool enable();
    bool disable();

    // Kill switch: unhook everything and stop counting, without restart.
    void setMeasuring(bool on);
    [[nodiscard]] bool isMeasuring() const { return mMeasuring; }

private:
    ll::mod::NativeMod& mSelf;
    Config mConfig;
    bool mMeasuring = false;
    bool mCommandRegistered = false;

    void registerCommand();
    void registerTickLogger();
};

} // namespace netopt
