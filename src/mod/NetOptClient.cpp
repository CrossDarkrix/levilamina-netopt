#include "mod/NetOptClient.h"
#include "mod/Hooks.h"
#include "mod/Stats.h"

#include "ll/api/Config.h"
#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/world/ClientLevelTickEvent.h"
#include "ll/api/mod/RegisterHelper.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandPermissionLevel.h"

#include <chrono>
#include <string>

// Verified API (LeviLamina headers/docs, 2026-12-31):
//  - ll::config::loadConfig/saveConfig (ll/api/Config.h), aggregate + int version
//  - CommandRegistrar::getClientInstance() (client build only), getOrCreateCommand
//  - ClientLevelTickEvent: ll::event::world, header ll/api/event/world/ClientLevelTickEvent.h
//  - EventBus::emplaceListener<T>(callback)
// TODO(RE): client command must not leak to the server; verify /netopt on Realms.

namespace netopt {

NetOptClient& NetOptClient::getInstance() {
    static NetOptClient instance;
    return instance;
}

bool NetOptClient::load() {
    auto configPath = getSelf().getConfigDir() / "config.json";
    if (!ll::config::loadConfig(mConfig, configPath)) {
        ll::config::saveConfig(mConfig, configPath);
    }
    getSelf().getLogger().info(
        "NetOptClient loaded (Phase1 measureOnly={}, observerHooks={}, senderHook={})",
        mConfig.measureOnly, mConfig.useObserverHooks, mConfig.useSenderHook);
    return true;
}

bool NetOptClient::enable() {
    registerCommand();
    registerTickLogger();
    if (mConfig.enabled) setMeasuring(true);
    return true;
}

bool NetOptClient::disable() {
    setMeasuring(false);
    return true;
}

void NetOptClient::setMeasuring(bool on) {
    if (on == mMeasuring) return;
    mMeasuring = on;
    Stats::getInstance().enabled.store(on, std::memory_order_relaxed);
    if (on) {
        if (mConfig.useObserverHooks) hooks::hookObserver();
        if (mConfig.useSenderHook) hooks::hookSender();
        getSelf().getLogger().info("NetOptClient measuring ON (behaviour unchanged)");
    } else {
        hooks::unhookObserver();
        hooks::unhookSender();
        getSelf().getLogger().info("NetOptClient measuring OFF (all hooks removed)");
    }
}

void NetOptClient::registerCommand() {
    if (mCommandRegistered) return;
    mCommandRegistered = true;
    auto& cmd = ll::command::CommandRegistrar::getClientInstance().getOrCreateCommand(
        "netopt", "NetOptClient packet measurement stats", CommandPermissionLevel::Any);

    // /netopt  -> stats report to chat + log
    cmd.overload().execute([](CommandOrigin const&, CommandOutput& output) {
        auto& self = NetOptClient::getInstance();
        std::string report = Stats::getInstance().formatReport(self.getConfig().topN);
        self.getSelf().getLogger().info("{}", report);
        output.success("{}", report);
    });
}

void NetOptClient::registerTickLogger() {
    // Periodic summary to the log file; also the future Phase2 flush point.
    ll::event::EventBus::getInstance().emplaceListener<ll::event::world::ClientLevelTickEvent>(
        [](ll::event::world::ClientLevelTickEvent&) {
            auto& self = NetOptClient::getInstance();
            if (!self.isMeasuring() || self.getConfig().logIntervalSec <= 0) return;
            static auto last = std::chrono::steady_clock::now();
            auto now = std::chrono::steady_clock::now();
            if (now - last < std::chrono::seconds(self.getConfig().logIntervalSec)) return;
            last = now;
            self.getSelf().getLogger().info("{}", Stats::getInstance().formatReport(self.getConfig().topN));
        });
}

} // namespace netopt

LL_REGISTER_MOD(netopt::NetOptClient, netopt::NetOptClient::getInstance());
