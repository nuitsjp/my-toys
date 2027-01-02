#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dpapi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "../wire.h"

using Bytes = std::vector<uint8_t>;

[[noreturn]] static void fail(const char *reason)
{
    fprintf(stderr, "%s\n", reason);
    exit(1);
}

static std::string hex(const uint8_t *data, size_t size)
{
    char text[MAX_LINE];
    encode_hex(text, data, size);
    return text;
}

// The existing DPAPI container holds OpenThread settings as little-endian
// (key, length, value) records. Only the active dataset (key 1) is portable.
static Bytes readDataset()
{
    std::ifstream file("thread.dpapi", std::ios::binary);
    if (!file) fail("Missing thread.dpapi");
    Bytes encrypted(std::istreambuf_iterator<char>(file), {});
    DATA_BLOB in{static_cast<DWORD>(encrypted.size()), encrypted.data()}, plain{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain))
        fail("Cannot read Thread settings as this Windows user");

    Bytes dataset;
    auto b = plain.pbData;
    if (!plain.cbData || b[0] != 1) fail("Unknown Thread settings format");
    for (size_t i = 1; i < plain.cbData;) {
        if (plain.cbData - i < 4) fail("Invalid settings header");
        int key = b[i] | b[i + 1] << 8;
        size_t n = b[i + 2] | b[i + 3] << 8;
        i += 4;
        if (n > plain.cbData - i) fail("Invalid settings size");
        if (key == 1) dataset.assign(b + i, b + i + n);
        i += n;
    }
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    if (dataset.empty() || dataset.size() > 254) fail("Missing active dataset");
    return dataset;
}

static void saveNewDataset(const Bytes &dataset)
{
    Bytes record{1, 1, 0, static_cast<uint8_t>(dataset.size()), 0};
    record.insert(record.end(), dataset.begin(), dataset.end());
    DATA_BLOB in{static_cast<DWORD>(record.size()), record.data()}, encrypted{};
    if (!CryptProtectData(&in, L"NanoC6 Thread", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted))
        fail("Cannot protect the Thread dataset");
    HANDLE file = CreateFileW(L"thread.dpapi", GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) fail("Cannot create thread.dpapi. Use an empty state folder");
    DWORD written;
    if (!WriteFile(file, encrypted.pbData, encrypted.cbData, &written, nullptr) ||
        written != encrypted.cbData || !FlushFileBuffers(file)) fail("Cannot save thread.dpapi");
    CloseHandle(file);
    LocalFree(encrypted.pbData);
    SecureZeroMemory(record.data(), record.size());
    if (readDataset() != dataset) fail("Thread settings verification failed");
}

static std::string networkId(const Bytes &dataset)
{
    for (size_t i = 0; i + 2 <= dataset.size();) {
        size_t n = dataset[i + 1];
        if (i + 2 + n > dataset.size()) break;
        if (dataset[i] == 2 && n == 8) return hex(&dataset[i + 2], n);
        i += 2 + n;
    }
    fail("Invalid Thread dataset");
}

struct Serial {
    const char *port;
    HANDLE handle = INVALID_HANDLE_VALUE;
    LineBuffer line{};

    bool open()
    {
        std::string path = std::string("\\\\.\\") + port;
        handle = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        DCB d{};
        d.DCBlength = sizeof(d);
        COMMTIMEOUTS timeout{MAXDWORD, 0, 0, 0, 1000};
        if (!BuildCommDCBA("baud=460800 parity=n data=8 stop=1 dtr=off rts=off", &d) ||
            !SetCommState(handle, &d) || !SetCommTimeouts(handle, &timeout) || !PurgeComm(handle, PURGE_RXCLEAR)) {
            close();
            return false;
        }
        line.size = 0;
        return true;
    }

    void close()
    {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }

    bool sendLine(const std::string &text)
    {
        auto frame = "\n" + text + "\n";
        DWORD n;
        bool ok = WriteFile(handle, frame.data(), static_cast<DWORD>(frame.size()), &n, nullptr) && n == frame.size();
        SecureZeroMemory(frame.data(), frame.size());
        return ok;
    }

    template<class F> bool receive(F onLine)
    {
        char buf[4096];
        DWORD n;
        if (!ReadFile(handle, buf, sizeof(buf), &n, nullptr)) return false;
        for (DWORD i = 0; i < n; ++i)
            if (line_ready(&line, buf[i])) onLine(line.data);
        return true;
    }

    std::string request(const std::string &command, const char *prefix)
    {
        std::string reply;
        if (!sendLine(command)) fail("Cannot send to NanoC6");
        auto end = GetTickCount64() + 5000;
        while (GetTickCount64() < end) {
            if (!receive([&](const char *s) {
                if (strcmp(s, "INSTALL_ERROR") == 0) fail("NanoC6 rejected the dataset");
                if (strncmp(s, prefix, strlen(prefix)) == 0) reply = s;
            })) fail("USB disconnected");
            if (!reply.empty()) return reply;
            Sleep(5);
        }
        fail("No response from NanoC6 parent firmware");
    }
};

struct Status {
    unsigned long long uptime, liveSince, lastReport;
    char boot[9], role[16], service[34], network[17];
    int reason, children, srp;
    unsigned age;
    char phase[16];
    unsigned group, detail, product, reports, history, events, retries, lastError, stack, heap;

    bool parse(const char *s)
    {
        return sscanf(s, "PARENT %llu %8[0-9a-f] %d %15[a-z] %d %u %d %33[0-9A-Fa-f-] %16[0-9a-f-]"
                      " %15[a-z] %u %u %u %u %u %u %u %u %u %u %llu %llu",
                      &uptime, boot, &reason, role, &children, &age, &srp, service, network, phase,
                      &group, &detail, &product, &reports, &history, &events, &retries, &lastError,
                      &stack, &heap, &liveSince, &lastReport) == 22;
    }

    bool registered() const { return srp && strcmp(service, "-") != 0; }

    std::string state() const
    {
        if (!strcmp(phase, "failed") || !strcmp(phase, "empty") || !strcmp(network, "-")) return "ERROR";
        if (!srp || (strcmp(role, "leader") && strcmp(role, "router"))) return "STARTING";
        // A verified subscription can precede renewal of the SRP registration.
        if (!children) return "WAIT";
        if (!strcmp(phase, "live")) return "LIVE " + std::to_string(group);
        return "CONNECT";
    }

    void print(const char *port) const
    {
        printf("DEVICE %llu %s %d %s %d %u %d %d %s\n", uptime, boot, reason, role, children, age, srp,
               registered(), port);
    }
};

static void setup(Serial &usb, const std::string &mode)
{
    if (!usb.open()) fail("Cannot open NanoC6 serial port");
    Status status{};
    if (!status.parse(usb.request("STATUS", "PARENT ").c_str())) fail("Invalid NanoC6 status");
    status.print(usb.port);
    if (mode == "--status") {
        printf("MATTER %s group=%u detail=%u product=%u reports=%u history=%u events=%u "
               "retries=%u lastError=%u stackFree=%u heapFree=%u liveSinceMs=%llu lastReportMs=%llu\n",
               status.phase, status.group,
               status.detail, status.product, status.reports, status.history, status.events,
               status.retries, status.lastError, status.stack, status.heap, status.liveSince, status.lastReport);
        return;
    }
    if (mode == "--install") {
        auto dataset = readDataset();
        if (networkId(dataset) != status.network) fail("Wrong Thread network");
        SecureZeroMemory(dataset.data(), dataset.size());
        if (strcmp(status.phase, "empty")) fail("Controller is not awaiting installation");
        if (!status.registered()) fail("Wait for the BILRESA service to register");
        auto key = usb.request("KEY", "KEY ");
        printf("%s %s\n", key.c_str(), status.service);
        char message[MAX_LINE];
        if (!fgets(message, sizeof(message), stdin)) fail("No controller setup data");
        message[strcspn(message, "\r\n")] = 0;
        if (strncmp(message, "SETUP ", 6) || !usb.sendLine(message)) fail("Cannot install controller");
        SecureZeroMemory(message, sizeof(message));
        for (int i=0; i<50; ++i) {
            Sleep(100);
            if (!status.parse(usb.request("STATUS", "PARENT ").c_str())) fail("Invalid NanoC6 status");
            if (!strcmp(status.phase,"failed")) fail("Controller credentials rejected");
            if (strcmp(status.phase,"installing") && strcmp(status.phase,"empty") && strcmp(status.phase,"boot")) {
                puts("INSTALLED");
                return;
            }
        }
        fail("Controller installation timed out");
    }
    if (strcmp(status.network, "-") != 0) fail("NanoC6 already has a network. No changes made");
    if (mode == "--create") {
        auto candidate = usb.request("NEW", "NEW ");
        Bytes bytes(254);
        bytes.resize(decode_hex(bytes.data(), bytes.size(), candidate.c_str() + 4));
        networkId(bytes);
        saveNewDataset(bytes);
    }
    auto dataset = readDataset();
    auto expected = networkId(dataset);
    if (!status.parse(usb.request("INSTALL " + hex(dataset.data(), dataset.size()), "PARENT ").c_str()) ||
        expected != status.network) fail("Verify the active network on the NanoC6");
    status.print(usb.port);
    puts("PROVISIONED");
}

// Only used during BLE commissioning, before the NanoC6 owns the fabric.
static void pairDevice(Serial &usb)
{
    Bytes dataset = readDataset();
    auto expected = networkId(dataset);
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws)) fail("Winsock unavailable");
    SOCKET sock = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in6 local{}, peer{};
    local.sin6_family = AF_INET6;
    local.sin6_addr = in6addr_loopback;
    int len = sizeof(local);
    u_long nonblocking = 1;
    if (bind(sock, reinterpret_cast<sockaddr *>(&local), len) ||
        getsockname(sock, reinterpret_cast<sockaddr *>(&local), &len) ||
        ioctlsocket(sock, FIONBIO, &nonblocking)) fail("Cannot open loopback UDP socket");
    printf("PORT %d\n", ntohs(local.sin6_port));

    bool online = false, ready = false, registered = false, sent = false, returned = false;
    ULONGLONG retry = 0, poll = 0, deadline = 0;
    std::string service;
    uint8_t payload[MAX_DATAGRAM];
    auto disconnect = [&] {
        usb.close();
        puts("OFFLINE");
        retry = GetTickCount64() + 1000;
        online = registered = ready = false;
        service.clear();
    };
    auto onLine = [&](const char *line) {
        Status s{};
        if (s.parse(line)) {
            deadline = GetTickCount64() + 4000;
            s.print(usb.port);
            if (strcmp(s.network, "-") == 0) fail("Provision the NanoC6 first");
            if (expected != s.network) fail("Wrong Thread network");
            if (!strcmp(s.phase, "boot")) return;
            if (strcmp(s.phase, "empty")) fail("Controller already installed or unavailable");
            bool active = s.srp && (!strcmp(s.role, "leader") || !strcmp(s.role, "router"));
            if (active && !ready) {
                puts("READY");
                if (!dataset.empty()) {
                    printf("PRIVATE %s\n", hex(dataset.data(), dataset.size()).c_str());
                    SecureZeroMemory(dataset.data(), dataset.size());
                    dataset.clear();
                }
            }
            if (!active && (!online || ready)) puts("STARTING");
            online = true;
            ready = active;
            registered = ready && s.registered();
            std::string next = registered ? s.service : "";
            if (service != next) {
                service = next;
                if (registered) printf("SERVICE %s\n", service.c_str());
                else if (ready) puts("READY");
            }
        } else if (registered && peer.sin6_port && !strncmp(line, "UDP ", 4)) {
            auto n = decode_hex(payload, sizeof(payload), line + 4);
            if (n && sendto(sock, reinterpret_cast<char *>(payload), static_cast<int>(n), 0,
                            reinterpret_cast<sockaddr *>(&peer), sizeof(peer)) > 0 && !returned) {
                returned = true;
                puts("RADIO_REPLY");
            }
        } else if (!strcmp(line, "SEND_ERROR")) puts("SEND_ERROR");
    };

    // Keep the loopback endpoint across a USB reconnect during commissioning.
    for (;;) {
        DWORD pending = 0;
        if (!PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &pending, nullptr) || pending) break;
        auto now = GetTickCount64();
        if (usb.handle == INVALID_HANDLE_VALUE) {
            if (now < retry) { Sleep(50); continue; }
            if (!usb.open()) {
                if (!retry) puts("OFFLINE");
                retry = now + 1500;
                continue;
            }
            poll = 0;
            deadline = now + 5000;
        }
        if (now >= deadline || (now >= poll && !usb.sendLine("STATUS"))) {
            disconnect();
            continue;
        }
        if (now >= poll) poll = now + 1000;
        if (!usb.receive(onLine)) { disconnect(); continue; }

        sockaddr_in6 from{};
        len = sizeof(from);
        int n = recvfrom(sock, reinterpret_cast<char *>(payload), sizeof(payload), 0,
                         reinterpret_cast<sockaddr *>(&from), &len);
        if (registered && n > 0) {
            peer = from;
            if (!usb.sendLine("UDP " + hex(payload, n))) { disconnect(); continue; }
            if (!sent) { sent = true; puts("RADIO_SEND"); }
        } else Sleep(2);
    }
    closesocket(sock);
    WSACleanup();
}

// Normal operation has no Windows-side Matter sessions, sockets or key store.
static void monitor(Serial &usb)
{
    std::string state, phase;
    auto show = [&](const std::string &next) {
        if (next != state) { puts(next.c_str()); state = next; }
    };
    ULONGLONG deadline = 0, poll = 0;
    LineBuffer input{};
    HANDLE commands = GetStdHandle(STD_INPUT_HANDLE);
    auto onLine = [&](const char *line) {
        Status s{};
        if (s.parse(line)) {
            deadline = GetTickCount64() + 4000;
            s.print(usb.port);
            if (phase != s.phase) {
                phase = s.phase;
                printf("TRACE matter_%s detail=%u reports=%u history=%u events=%u retries=%u liveSinceMs=%llu lastReportMs=%llu\n",
                       s.phase, s.detail, s.reports, s.history, s.events, s.retries, s.liveSince, s.lastReport);
            }
            show(s.state());
        } else if (!strncmp(line, "EVENT ", 6) && state.rfind("LIVE ", 0) == 0) {
            puts(line);
        }
    };
    for (;;) {
        DWORD pending = 0;
        if (!PeekNamedPipe(commands, nullptr, 0, nullptr, &pending, nullptr)) break;
        if (pending) {
            char chunk[64];
            DWORD n;
            if (!ReadFile(commands, chunk, pending < sizeof(chunk) ? pending : sizeof(chunk), &n, nullptr)) break;
            for (DWORD i = 0; i < n; ++i) {
                if (chunk[i] == '\r' || !line_ready(&input, chunk[i])) continue;
                const char *cmd = input.data;
                if (!strncmp(cmd, "GROUP ", 6) && cmd[6] >= '0' && cmd[6] <= '3' && !cmd[7] &&
                    state.rfind("LIVE ", 0) == 0) {
                    // WPF has already entered CONNECT before sending GROUP.
                    state = "CONNECT";
                    if (!usb.sendLine(cmd)) deadline = 0;
                    poll = 0;
                }
            }
        }
        auto now = GetTickCount64();
        if (usb.handle == INVALID_HANDLE_VALUE) {
            if (!usb.open()) { show("OFFLINE"); Sleep(1000); continue; }
            deadline = now + 5000;
            poll = 0;
        }
        if (now >= deadline || (now >= poll && !usb.sendLine("STATUS")) || !usb.receive(onLine)) {
            usb.close();
            show("OFFLINE");
            phase.clear();
            Sleep(500);
            continue;
        }
        if (now >= poll) poll = now + (state == "CONNECT" ? 200 : 1000);
        Sleep(5);
    }
}

int main(int argc, char **argv)
{
    setbuf(stdout, nullptr);
    std::string mode = argc == 2 ? argv[1] : "";
    const char *port = getenv("MYTOYS_NANOC6_PORT");
    if (!port) port = "COM8";
    if (strncmp(port, "COM", 3) || !port[3] || strspn(port + 3, "0123456789") != strlen(port + 3))
        fail("Invalid serial port");
    Serial usb{port};
    if (argc == 1 || mode == "--pair" || mode == "--install") {
        if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE ||
            GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_PIPE)
            fail("Start from Bilresa, pair.mjs or install.mjs");
        if (mode == "--pair") pairDevice(usb);
        else if (mode == "--install") setup(usb, mode);
        else monitor(usb);
    } else if (mode == "--status" || mode == "--provision" || mode == "--create") {
        setup(usb, mode);
    } else fail("Usage: monitor.exe [--status|--provision|--create|--pair|--install]");
    usb.close();
    return 0;
}
