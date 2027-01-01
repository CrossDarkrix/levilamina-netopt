#pragma once
namespace netopt::hooks {
// Manual hook/unhook so the kill switch can return to pure vanilla behaviour.
void hookObserver();   // NetworkStatistics::packetSentTo / packetReceivedFrom
void unhookObserver();
void hookSender();     // LoopbackPacketSender::sendToServer (fallback, count only)
void unhookSender();
} // namespace netopt::hooks
