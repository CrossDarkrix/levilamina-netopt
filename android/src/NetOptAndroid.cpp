// NetOpt Android Phase 1: transport-layer measurement only.
//
// Why transport layer: on Android there is no LeviLamina typed packet API,
// and libminecraftpe.so is stripped, so packet-type hooks would need
// version-specific signature RE. The UDP datagram layer (libc
// sendto/recvfrom/sendmsg/recvmsg/send/recv, inline-hooked via the
// Preloader SDK) is version-independent and measures exactly what
// Realms traffic costs on the wire: datagram count, bytes, size
// distribution, peer ports, first-byte distribution. Payloads are
// encrypted (RakNet/NetherNet), so packet types are NOT visible here;
// that remains a Phase 1.5 signature task. No protocol change, no
// delaying/dropping: every hook counts and calls the original.
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <mutex>
#include <vector>
#include <filesystem>

#include <android/log.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <jni.h>

// v0.2.4: Stats core removed from hot path (std::string name race under burst).

namespace {

constexpr const char* kTag = "NetOptAndroid";
constexpr int kLogIntervalSec = 10;

std::atomic<bool> gEnabled{false};
std::atomic<bool> gThreadRun{false};
std::string gLogPath;

// Size buckets recorded through the shared Stats core (id = bucket).
// 0:<64 1:64-127 2:128-255 3:256-511 4:512-1023 5:1024-1279
// 6:1280-1499 7:>=1500
const char* kBucketNames[8] = {"<64B",     "64-127B",  "128-255B", "256-511B",
                               "512-1023B", "1024-1279B", "1280-1499B", ">=1500B"};

int bucketOf(size_t n) {
    if (n < 64) return 0;
    if (n < 128) return 1;
    if (n < 256) return 2;
    if (n < 512) return 3;
    if (n < 1024) return 4;
    if (n < 1280) return 5;
    if (n < 1500) return 6;
    return 7;
}

// Per-peer-port and first-byte counters (UDP only).
std::array<std::atomic<uint64_t>, 65536> gPortSentBytes;
std::array<std::atomic<uint64_t>, 65536> gPortRecvBytes;
std::array<std::atomic<uint64_t>, 256> gFirstByteSent;
std::array<std::atomic<uint64_t>, 256> gFirstByteRecv;
std::atomic<uint64_t> gTcpSentBytes{0};
std::atomic<uint64_t> gTcpRecvBytes{0};
std::atomic<uint64_t> gUdpSentDgrams{0};
std::atomic<uint64_t> gUdpRecvDgrams{0};
std::atomic<uint64_t> gUdpSentBytes{0};
std::atomic<uint64_t> gUdpRecvBytes{0};
std::array<std::atomic<uint64_t>,8> gBucketSentCount{};
std::array<std::atomic<uint64_t>,8> gBucketSentBytes{};
std::array<std::atomic<uint64_t>,8> gBucketRecvCount{};
std::array<std::atomic<uint64_t>,8> gBucketRecvBytes{};
std::atomic<bool> gHooksInstalled{false};
std::atomic<bool> gToastShown{false};
std::mutex gLogMutex;
std::atomic<bool> gShowOverlay{true};
std::atomic<bool> gFontOk{false};
std::atomic<uint64_t> gSubmitCount{0};
void marker(const char* msg){ __android_log_print(ANDROID_LOG_INFO,kTag,"%s",msg); std::lock_guard<std::mutex> lk(gLogMutex); if(!gLogPath.empty()){ if(FILE* f=std::fopen(gLogPath.c_str(),"a")){ std::fprintf(f,"[marker] %s\n",msg); std::fclose(f);} } }
constexpr const char* kModuleId = "netopt.udp_meter";

bool isDatagram(int fd) {
    int type = 0;
    socklen_t len = sizeof(type);
    if (::getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) != 0) return false;
    return (type & SOCK_DGRAM) != 0;
}

uint16_t peerPort(const struct sockaddr* addr, socklen_t len) {
    if (!addr || len < static_cast<socklen_t>(sizeof(sa_family_t))) return 0;
    if (addr->sa_family == AF_INET && len >= static_cast<socklen_t>(sizeof(sockaddr_in))) {
        return ntohs(reinterpret_cast<const sockaddr_in*>(addr)->sin_port);
    }
    if (addr->sa_family == AF_INET6 && len >= static_cast<socklen_t>(sizeof(sockaddr_in6))) {
        return ntohs(reinterpret_cast<const sockaddr_in6*>(addr)->sin6_port);
    }
    return 0;
}

void record(bool sent, int fd, const void* buf, ssize_t n,
            const struct sockaddr* addr, socklen_t addrLen) {
    if (!gEnabled.load(std::memory_order_relaxed) || n <= 0) return;
    if (!isDatagram(fd)) {
        (sent ? gTcpSentBytes : gTcpRecvBytes)
            .fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
        return;
    }
    // Hot path: atomics only. No allocation, no std::string, no file I/O.
    int bucket = bucketOf(static_cast<size_t>(n));
    if (sent) {
        gBucketSentCount[bucket].fetch_add(1, std::memory_order_relaxed);
        gBucketSentBytes[bucket].fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
        gUdpSentDgrams.fetch_add(1, std::memory_order_relaxed);
        gUdpSentBytes.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
    } else {
        gBucketRecvCount[bucket].fetch_add(1, std::memory_order_relaxed);
        gBucketRecvBytes[bucket].fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
        gUdpRecvDgrams.fetch_add(1, std::memory_order_relaxed);
        gUdpRecvBytes.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
    }
    if (buf) {
        auto first = static_cast<const uint8_t*>(buf)[0];
        (sent ? gFirstByteSent : gFirstByteRecv)[first].fetch_add(
            1, std::memory_order_relaxed);
    }
    uint16_t port = peerPort(addr, addrLen);
    if (port != 0) {
        (sent ? gPortSentBytes : gPortRecvBytes)[port].fetch_add(
            static_cast<uint64_t>(n), std::memory_order_relaxed);
    }
}

// ---- originals + detours ----
using SendToFn = ssize_t (*)(int, const void*, size_t, int,
                             const struct sockaddr*, socklen_t);
using RecvFromFn = ssize_t (*)(int, void*, size_t, int, struct sockaddr*,
                               socklen_t*);
using SendMsgFn = ssize_t (*)(int, const struct msghdr*, int);
using RecvMsgFn = ssize_t (*)(int, struct msghdr*, int);
using SendFn = ssize_t (*)(int, const void*, size_t, int);
using RecvFn = ssize_t (*)(int, void*, size_t, int);

SendToFn gOrigSendTo = nullptr;
RecvFromFn gOrigRecvFrom = nullptr;
SendMsgFn gOrigSendMsg = nullptr;
RecvMsgFn gOrigRecvMsg = nullptr;
SendFn gOrigSend = nullptr;
RecvFn gOrigRecv = nullptr;

ssize_t detourSendTo(int fd, const void* buf, size_t len, int flags,
                     const struct sockaddr* addr, socklen_t addrLen) {
    ssize_t n = gOrigSendTo(fd, buf, len, flags, addr, addrLen);
    record(true, fd, buf, n, addr, addrLen);
    return n;
}
ssize_t detourRecvFrom(int fd, void* buf, size_t len, int flags,
                       struct sockaddr* addr, socklen_t* addrLen) {
    ssize_t n = gOrigRecvFrom(fd, buf, len, flags, addr, addrLen);
    record(false, fd, buf, n, addr, addrLen ? *addrLen : 0);
    return n;
}
size_t msgBytes(const struct msghdr* msg, ssize_t n) {
    (void)msg;
    return n > 0 ? static_cast<size_t>(n) : 0;
}
const void* msgFirstBuf(const struct msghdr* msg) {
    if (!msg || msg->msg_iovlen <= 0 || !msg->msg_iov || msg->msg_iov[0].iov_len == 0) return nullptr;
    return msg->msg_iov[0].iov_base;
}
ssize_t detourSendMsg(int fd, const struct msghdr* msg, int flags) {
    ssize_t n = gOrigSendMsg(fd, msg, flags);
    record(true, fd, msgFirstBuf(msg), n,
           msg ? static_cast<const struct sockaddr*>(msg->msg_name) : nullptr,
           msg ? msg->msg_namelen : 0);
    return n;
}
ssize_t detourRecvMsg(int fd, struct msghdr* msg, int flags) {
    ssize_t n = gOrigRecvMsg(fd, msg, flags);
    record(false, fd, msgFirstBuf(msg), n,
           msg ? static_cast<const struct sockaddr*>(msg->msg_name) : nullptr,
           msg ? msg->msg_namelen : 0);
    return n;
}
ssize_t detourSend(int fd, const void* buf, size_t len, int flags) {
    ssize_t n = gOrigSend(fd, buf, len, flags);
    record(true, fd, buf, n, nullptr, 0);
    return n;
}
ssize_t detourRecv(int fd, void* buf, size_t len, int flags) {
    ssize_t n = gOrigRecv(fd, buf, len, flags);
    record(false, fd, buf, n, nullptr, 0);
    return n;
}

struct HookSpec {
    const char* name;
    void* detour;
    void** original;
    void* target = nullptr;
    bool installed = false;
};
HookSpec gHooks[] = {
    {"sendto", reinterpret_cast<void*>(&detourSendTo),
     reinterpret_cast<void**>(&gOrigSendTo)},
    {"recvfrom", reinterpret_cast<void*>(&detourRecvFrom),
     reinterpret_cast<void**>(&gOrigRecvFrom)},
    {"sendmsg", reinterpret_cast<void*>(&detourSendMsg),
     reinterpret_cast<void**>(&gOrigSendMsg)},
    {"recvmsg", reinterpret_cast<void*>(&detourRecvMsg),
     reinterpret_cast<void**>(&gOrigRecvMsg)},
    {"send", reinterpret_cast<void*>(&detourSend),
     reinterpret_cast<void**>(&gOrigSend)},
    {"recv", reinterpret_cast<void*>(&detourRecv),
     reinterpret_cast<void**>(&gOrigRecv)},
};

std::string topPorts(const std::array<std::atomic<uint64_t>, 65536>& arr) {
    // Simple top-5 scan; runs once per log interval.
    uint64_t best[5] = {};
    int bestPort[5] = {};
    for (int p = 1; p < 65536; ++p) {
        uint64_t v = arr[p].load(std::memory_order_relaxed);
        if (v == 0) continue;
        for (int i = 0; i < 5; ++i) {
            if (v > best[i]) {
                for (int j = 4; j > i; --j) {
                    best[j] = best[j - 1];
                    bestPort[j] = bestPort[j - 1];
                }
                best[i] = v;
                bestPort[i] = p;
                break;
            }
        }
    }
    std::string out;
    char tmp[64];
    for (int i = 0; i < 5 && best[i] > 0; ++i) {
        std::snprintf(tmp, sizeof(tmp), " %d:%lluB", bestPort[i],
                      static_cast<unsigned long long>(best[i]));
        out += tmp;
    }
    return out.empty() ? " (none)" : out;
}

std::string topFirstBytes(const std::array<std::atomic<uint64_t>, 256>& arr) {
    uint64_t best[5] = {};
    int bestByte[5] = {};
    for (int b = 0; b < 256; ++b) {
        uint64_t v = arr[b].load(std::memory_order_relaxed);
        if (v == 0) continue;
        for (int i = 0; i < 5; ++i) {
            if (v > best[i]) {
                for (int j = 4; j > i; --j) {
                    best[j] = best[j - 1];
                    bestByte[j] = bestByte[j - 1];
                }
                best[i] = v;
                bestByte[i] = b;
                break;
            }
        }
    }
    std::string out;
    char tmp[64];
    for (int i = 0; i < 5 && best[i] > 0; ++i) {
        std::snprintf(tmp, sizeof(tmp), " 0x%02x:%llu", bestByte[i],
                      static_cast<unsigned long long>(best[i]));
        out += tmp;
    }
    return out.empty() ? " (none)" : out;
}

void logReport() {
    std::string report;
    for (int i = 0; i < 8; ++i) {
        char b[160];
        std::snprintf(b, sizeof(b), "  bucket %s sent %llu/%lluB recv %llu/%lluB\n",
            kBucketNames[i],
            (unsigned long long)gBucketSentCount[i].load(std::memory_order_relaxed),
            (unsigned long long)gBucketSentBytes[i].load(std::memory_order_relaxed),
            (unsigned long long)gBucketRecvCount[i].load(std::memory_order_relaxed),
            (unsigned long long)gBucketRecvBytes[i].load(std::memory_order_relaxed));
        report += b;
    }
    char head[256];
    std::snprintf(head, sizeof(head),
                  "[NetOpt] udp sent %llu dgrams, recv %llu dgrams, "
                  "tcp sent %lluB recv %lluB (excluded)\n",
                  static_cast<unsigned long long>(gUdpSentDgrams.load()),
                  static_cast<unsigned long long>(gUdpRecvDgrams.load()),
                  static_cast<unsigned long long>(gTcpSentBytes.load()),
                  static_cast<unsigned long long>(gTcpRecvBytes.load()));
    std::string ports = "[NetOpt] top peer ports sent:" + topPorts(gPortSentBytes) +
                        " recv:" + topPorts(gPortRecvBytes) + "\n";
    std::string first = "[NetOpt] top first-byte sent:" + topFirstBytes(gFirstByteSent) +
                        " recv:" + topFirstBytes(gFirstByteRecv) + "\n";
    std::string all = head + report + ports + first;
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", all.c_str());
    { std::lock_guard<std::mutex> lk(gLogMutex);
    if (!gLogPath.empty()) {
        if (FILE* f = std::fopen(gLogPath.c_str(), "a")) {
            std::fwrite(all.data(), 1, all.size(), f);
            std::fclose(f);
        }
    } }
}


// ---- HUD overlay (Mod Menu API) ----
std::string fmtRate(uint64_t bytesPerSec) {
    char tmp[64];
    if (bytesPerSec >= 1024 * 1024)
        std::snprintf(tmp, sizeof(tmp), "%.2f MB/s", bytesPerSec / 1048576.0);
    else if (bytesPerSec >= 1024)
        std::snprintf(tmp, sizeof(tmp), "%.1f KB/s", bytesPerSec / 1024.0);
    else
        std::snprintf(tmp, sizeof(tmp), "%llu B/s",
                      static_cast<unsigned long long>(bytesPerSec));
    return tmp;
}
std::string fmtTotal(uint64_t bytes) {
    char tmp[64];
    if (bytes >= 1024 * 1024)
        std::snprintf(tmp, sizeof(tmp), "%.2f MB", bytes / 1048576.0);
    else if (bytes >= 1024)
        std::snprintf(tmp, sizeof(tmp), "%.1f KB", bytes / 1024.0);
    else
        std::snprintf(tmp, sizeof(tmp), "%llu B",
                      static_cast<unsigned long long>(bytes));
    return tmp;
}

bool registerOverlayFont() {
    // Use a system font at runtime; no font file bundled.
    const char* paths[] = {"/system/fonts/Roboto-Regular.ttf",
                           "/system/fonts/DroidSans.ttf",
                           "/system/fonts/NotoSans-Regular.ttf",
                           "/system/fonts/RobotoStatic-Regular.ttf"};
    for (const char* path : paths) {
        FILE* f = std::fopen(path, "rb");
        if (!f) continue;
        std::fseek(f, 0, SEEK_END);
        long size = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (size <= 0) { std::fclose(f); continue; }
        std::vector<unsigned char> data(static_cast<size_t>(size));
        size_t got = std::fread(data.data(), 1, data.size(), f);
        std::fclose(f);
        if (got != data.size()) continue;
        if (pl::modmenu::registerFont("netopt.font", data)) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "overlay font: %s", path);
            return true;
        }
    }
    __android_log_print(ANDROID_LOG_WARN, kTag, "overlay font registration failed");
    return false;
}

void submitOverlay(uint64_t upRate, uint64_t downRate,
                   uint64_t upDgramsRate, uint64_t downDgramsRate) {
    using namespace pl::modmenu;
    if (!gShowOverlay.load(std::memory_order_relaxed)) {
        submitDrawCommands(kModuleId, {});
        return;
    }
    char line1[128], line2[128], line3[128];
    std::snprintf(line1, sizeof(line1), "NetOpt  UP %s  DOWN %s",
                  fmtRate(upRate).c_str(), fmtRate(downRate).c_str());
    std::snprintf(line2, sizeof(line2), "dgrams/s  up %llu  down %llu",
                  static_cast<unsigned long long>(upDgramsRate),
                  static_cast<unsigned long long>(downDgramsRate));
    std::snprintf(line3, sizeof(line3), "total  up %s  down %s",
                  fmtTotal(gUdpSentBytes.load()).c_str(),
                  fmtTotal(gUdpRecvBytes.load()).c_str());
    auto text = [](float y, const char* str, uint32_t color) {
        DrawCommand c;
        c.type = DrawCommandType::Text;
        c.x = 16.0f; c.y = y; c.color = color; c.size = 28.0f;
        c.text = str; c.fontId = gFontOk.load() ? "netopt.font" : "";
        return c;
    };
    DrawCommand bg;
    bg.type = DrawCommandType::RectFilled;
    bg.x = 8.0f; bg.y = 8.0f; bg.w = 640.0f; bg.h = 128.0f;
    bg.color = 0xB0101418u; // translucent dark (ARGB); light text stays readable
    std::vector<DrawCommand> cmds = {bg, text(16.0f, line1, 0xFFFFFFFFu),
                                     text(52.0f, line2, 0xFFB0E0FFu),
                                     text(88.0f, line3, 0xFFB0FFB0u)};
    submitDrawCommands(kModuleId, cmds);
}

void overlayThread() {
    uint64_t prevUp = 0, prevDown = 0, prevUpD = 0, prevDownD = 0;
    while (gThreadRun.load(std::memory_order_relaxed)) {
        uint64_t up = gUdpSentBytes.load(), down = gUdpRecvBytes.load();
        uint64_t upD = gUdpSentDgrams.load(), downD = gUdpRecvDgrams.load();
        submitOverlay(up - prevUp, down - prevDown, upD - prevUpD, downD - prevDownD);
        uint64_t sc = gSubmitCount.fetch_add(1)+1;
        if (sc==1) { char m[160]; std::snprintf(m,sizeof(m),"submitOverlay #%llu show=%d font=%d up=%llu down=%llu",(unsigned long long)sc,gShowOverlay.load()?1:0,gFontOk.load()?1:0,(unsigned long long)up,(unsigned long long)down); marker(m); }
        prevUp = up; prevDown = down; prevUpD = upD; prevDownD = downD;
        for (int i = 0; i < 10 && gThreadRun.load(std::memory_order_relaxed); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    pl::modmenu::submitDrawCommands(kModuleId, {});
}

void reporterThread() {
    while (gThreadRun.load(std::memory_order_relaxed)) {
        for (int i = 0; i < kLogIntervalSec * 10 &&
                        gThreadRun.load(std::memory_order_relaxed);
             ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (gThreadRun.load(std::memory_order_relaxed)) logReport();
    }
}


// Visible load marker even if ModMenu/HUD fails: Android Toast via JNI.
void toastMarker(JavaVM* vm, const char* msg) {
    if (!vm) return;
    std::thread([vm, text = std::string(msg)] {
        JNIEnv* env = nullptr;
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        auto find = [&](const char* n){ jclass c = env->FindClass(n); if (env->ExceptionCheck()) env->ExceptionClear(); return c; };
        jclass looperCls = find("android/os/Looper");
        jclass toastCls = find("android/widget/Toast");
        jclass atCls = find("android/app/ActivityThread");
        if (looperCls && toastCls && atCls) {
            jmethodID prepare = env->GetStaticMethodID(looperCls, "prepare", "()V");
            jmethodID loop = env->GetStaticMethodID(looperCls, "loop", "()V");
            jmethodID curApp = env->GetStaticMethodID(atCls, "currentApplication", "()Landroid/app/Application;");
            jmethodID makeText = env->GetStaticMethodID(toastCls, "makeText", "(Landroid/content/Context;Ljava/lang/CharSequence;I)Landroid/widget/Toast;");
            jmethodID show = env->GetMethodID(toastCls, "show", "()V");
            if (prepare && curApp && makeText && show) {
                env->CallStaticVoidMethod(looperCls, prepare);
                jobject app = env->CallStaticObjectMethod(atCls, curApp);
                jstring jmsg = env->NewStringUTF(text.c_str());
                if (app && jmsg) {
                    jobject toast = env->CallStaticObjectMethod(toastCls, makeText, app, jmsg, 1);
                    if (toast) env->CallVoidMethod(toast, show);
                }
                if (env->ExceptionCheck()) env->ExceptionClear();
                if (loop) {
                    // Pump briefly so the toast actually displays, then quit via timeout thread is complex;
                    // loop() blocks this detached thread only.
                    env->CallStaticVoidMethod(looperCls, loop);
                }
            }
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        vm->DetachCurrentThread();
    }).detach();
}

class NetOptAndroid {
public:
    static NetOptAndroid& instance() {
        static NetOptAndroid mod;
        return mod;
    }

    bool load(pl::mod::ModContext& context) {
        auto dataDir = context.dataDir();
        std::error_code ec;
        std::filesystem::create_directories(dataDir, ec);
        gLogPath = (dataDir / "netopt.log").string();
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "NetOptAndroid loaded, log=%s", gLogPath.c_str());
        marker("load v0.2.4"); if (!gToastShown.exchange(true)) toastMarker(context.javaVm(), "NetOptAndroid v0.2.4 loaded");
        return true;
    }

    bool enable(pl::mod::ModContext& context) {
        // Re-enable without disable would double-hook: original would point
        // at our own detour -> infinite recursion / stack overflow on the
        // next packet burst (e.g. re-entering Realms).
        if (gHooksInstalled.exchange(true)) { marker("enable: already enabled, skipping re-hook"); return true; }
        int ok = 0;
        for (auto& h : gHooks) {
            h.target = dlsym(RTLD_DEFAULT, h.name);
            if (!h.target) {
                __android_log_print(ANDROID_LOG_WARN, kTag,
                                    "dlsym %s failed, skipping", h.name);
                continue;
            }
            int rc = pl::memory::hook(h.target, h.detour, h.original,
                                      pl::memory::HookPriority::Normal);
            h.installed = (rc == 0 && *h.original != nullptr);
            if (h.installed) {
                ++ok;
            } else {
                __android_log_print(ANDROID_LOG_WARN, kTag,
                                    "hook %s failed rc=%d", h.name, rc);
            }
        }
        if (ok == 0) {
            gHooksInstalled.store(false);
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "no hooks installed, measurement disabled");
            return false;
        }
        gEnabled.store(true);
        gThreadRun.store(true);
        gFontOk.store(registerOverlayFont());
        bool menuOk = pl::modmenu::ModuleBuilder(kModuleId, "NetOpt UDP Meter")
                          .modId(context.id())
                          .description("UDP up/down rate overlay (Phase 1 measurement)")
                          .defaultEnabled(true)
                          .onToggle([](std::string_view, bool enabled) {
                              gShowOverlay.store(enabled); marker(enabled?"onToggle ON":"onToggle OFF");
                          })
                          .registerModule();
        pl::modmenu::setModuleEnabled(kModuleId, true);
        gShowOverlay.store(true);
        { char m[256]; std::snprintf(m,sizeof(m),"enable: modId=%s register=%d font=%d hooks=%d",context.id().c_str(),menuOk?1:0,gFontOk.load()?1:0,ok); marker(m); }
        std::thread(reporterThread).detach();
        std::thread(overlayThread).detach();
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "NetOptAndroid enabled: %d/6 hooks, report every %ds",
                            ok, kLogIntervalSec);
        return true;
    }

    bool disable() {
        if (!gHooksInstalled.exchange(false)) return true;
        gEnabled.store(false);
        gThreadRun.store(false);
        pl::modmenu::submitDrawCommands(kModuleId, {});
        pl::modmenu::unregisterModule(kModuleId);
        logReport();
        for (auto& h : gHooks) {
            if (h.installed && h.target) {
                pl::memory::unhook(h.target, h.detour);
                h.installed = false;
            }
        }
        __android_log_print(ANDROID_LOG_INFO, kTag, "NetOptAndroid disabled");
        return true;
    }

    bool unload() { return true; }
};

} // namespace

PL_REGISTER_MOD(NetOptAndroid, NetOptAndroid::instance())
