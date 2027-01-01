#include "mod/Hooks.h"
#include "mod/Stats.h"

#include "ll/api/memory/Hook.h"
#include "mc/network/LoopbackPacketSender.h"
#include "mc/network/NetworkStatistics.h"
#include "mc/network/Packet.h"

// Verified against LeviLamina headers (2026-12-31, 26.60 line):
//  - NetworkStatistics::packetSentTo(NetworkIdentifier const&, Packet const&, uint)
//  - NetworkStatistics::packetReceivedFrom(NetworkIdentifier const&, Packet const&, uint)
//    (mc/network/NetworkStatistics.h, overrides of IPacketObserver)
//  - LoopbackPacketSender::sendToServer(Packet&)  (mc/network/LoopbackPacketSender.h)
//  - Packet::getId() -> MinecraftPacketIds, Packet::getName() -> std::string_view
//    (mc/network/Packet.h, pure virtuals)
// Virtual functions must be hooked via the $-prefixed workaround
// member (e.g. &NetworkStatistics::$packetSentTo); the plain virtual
// member pointer trips a static_assert in LL_TYPE_INSTANCE_HOOK.
// TODO(RE): confirm on device that NetworkStatistics observer callbacks actually
// fire for remote (Realms/BDS) connections, not only loopback. If they do not,
// enable useSenderHook in config and compare the separate counter.

LL_TYPE_INSTANCE_HOOK(
    NetOptPacketSentHook,
    ll::memory::HookPriority::Normal,
    ::NetworkStatistics,
    &::NetworkStatistics::$packetSentTo,
    void,
    ::NetworkIdentifier const& target,
    ::Packet const& packet,
    uint size
) {
    netopt::Stats::getInstance().onSend(static_cast<int>(packet.getId()), packet.getName(), size);
    origin(target, packet, size);
}

LL_TYPE_INSTANCE_HOOK(
    NetOptPacketReceivedHook,
    ll::memory::HookPriority::Normal,
    ::NetworkStatistics,
    &::NetworkStatistics::$packetReceivedFrom,
    void,
    ::NetworkIdentifier const& source,
    ::Packet const& packet,
    uint size
) {
    netopt::Stats::getInstance().onRecv(static_cast<int>(packet.getId()), packet.getName(), size);
    origin(source, packet, size);
}

LL_TYPE_INSTANCE_HOOK(
    NetOptSendToServerHook,
    ll::memory::HookPriority::Normal,
    ::LoopbackPacketSender,
    &::LoopbackPacketSender::$sendToServer,
    void,
    ::Packet& packet
) {
    netopt::Stats::getInstance().onSendViaSenderHook(static_cast<int>(packet.getId()), packet.getName());
    origin(packet);
}

namespace netopt::hooks {

void hookObserver() {
    NetOptPacketSentHook::hook();
    NetOptPacketReceivedHook::hook();
}
void unhookObserver() {
    NetOptPacketSentHook::unhook();
    NetOptPacketReceivedHook::unhook();
}
void hookSender() { NetOptSendToServerHook::hook(); }
void unhookSender() { NetOptSendToServerHook::unhook(); }

} // namespace netopt::hooks
