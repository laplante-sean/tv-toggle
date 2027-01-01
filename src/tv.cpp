#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <winhttp.h>

#include "tv.h"

#include <algorithm>
#include <cstdio>
#include <optional>

namespace {

struct Winsock {
    Winsock() {
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
    }
    ~Winsock() { WSACleanup(); }
};

struct Http {
    HINTERNET h = nullptr;
    explicit Http(HINTERNET handle) : h(handle) {}
    ~Http() { if (h) WinHttpCloseHandle(h); }
    Http(const Http&) = delete;
    Http& operator=(const Http&) = delete;
    operator HINTERNET() const { return h; }
};

struct Socket {
    SOCKET s;
    explicit Socket(SOCKET handle) : s(handle) {}
    ~Socket() { if (s != INVALID_SOCKET) closesocket(s); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    operator SOCKET() const { return s; }
};

struct Reply {
    DWORD status = 0;
    std::string body;
    bool ok() const { return status == 200 && body.find("\"error\"") == std::string::npos; }
};

// Returns nothing if the TV could not be reached at all.
std::optional<Reply> Call(const std::wstring& address, const wchar_t* service, const std::string& method,
                          const std::string& params, const std::wstring& key = {}) {
    if (address.empty()) return std::nullopt;
    Http session(WinHttpOpen(L"TvToggle", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0));
    if (!session) return std::nullopt;
    WinHttpSetTimeouts(session, 2000, 1500, 2000, 4000);
    Http connection(WinHttpConnect(session, address.c_str(), INTERNET_DEFAULT_HTTP_PORT, 0));
    if (!connection) return std::nullopt;
    std::wstring path = std::wstring(L"/sony/") + service;
    Http request(WinHttpOpenRequest(connection, L"POST", path.c_str(), nullptr, nullptr, nullptr, 0));
    if (!request) return std::nullopt;
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;  // the key must only ever go to the TV itself
    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));

    std::wstring headers = L"Content-Type: application/json\r\n";
    if (!key.empty()) {
        if (key.find_first_of(L"\r\n") != std::wstring::npos) return std::nullopt;
        headers += L"X-Auth-PSK: " + key + L"\r\n";
    }
    std::string body = "{\"method\":\"" + method + "\",\"id\":1,\"params\":[" + params + "],\"version\":\"1.0\"}";
    if (!WinHttpSendRequest(request, headers.c_str(), (DWORD)-1, body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) ||
        !WinHttpReceiveResponse(request, nullptr))
        return std::nullopt;

    Reply reply;
    DWORD size = sizeof(reply.status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &reply.status, &size, nullptr);
    char buffer[2048];
    DWORD got = 0;
    while (reply.body.size() < 64 * 1024 && WinHttpReadData(request, buffer, sizeof(buffer), &got) && got)
        reply.body.append(buffer, got);
    return reply;
}

// The replies are tiny and flat, so looking up "name":"value" is all the JSON this needs.
std::string Field(const std::string& json, const char* name) {
    std::string tag = std::string("\"") + name + "\"";
    size_t i = json.find(tag);
    if (i == std::string::npos) return {};
    i = json.find_first_not_of(" :\t", i + tag.size());
    if (i == std::string::npos) return {};
    if (json[i] == '"') {
        size_t end = json.find('"', i + 1);
        return end == std::string::npos ? std::string() : json.substr(i + 1, end - i - 1);
    }
    return json.substr(i, json.find_first_of(",}]", i) - i);
}

std::wstring Widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

struct LocalAddress {
    ULONG address, mask;  // host byte order
};

std::vector<LocalAddress> LocalAddresses() {
    ULONG size = 32 * 1024;
    std::vector<BYTE> buffer;
    ULONG e;
    do {
        buffer.resize(size);
        e = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                 nullptr, (IP_ADAPTER_ADDRESSES*)buffer.data(), &size);
    } while (e == ERROR_BUFFER_OVERFLOW);
    std::vector<LocalAddress> out;
    if (e != NO_ERROR) return out;
    for (auto* a = (IP_ADAPTER_ADDRESSES*)buffer.data(); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            ULONG mask = 0;
            ConvertLengthToIpv4Mask(u->OnLinkPrefixLength, &mask);
            out.push_back({ntohl(((sockaddr_in*)u->Address.lpSockaddr)->sin_addr.s_addr), ntohl(mask)});
        }
    }
    return out;
}

sockaddr_in Endpoint(ULONG hostOrderAddress, u_short port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(hostOrderAddress);
    a.sin_port = htons(port);
    return a;
}

}  // namespace

TvPower QueryTvPower(const std::wstring& address) {
    auto r = Call(address, L"system", "getPowerStatus", "");
    if (!r || !r->ok()) return TvPower::NoAnswer;
    return Field(r->body, "status") == "active" ? TvPower::On : TvPower::Standby;
}

std::wstring QueryTvModel(const std::wstring& address) {
    auto r = Call(address, L"system", "getInterfaceInformation", "");
    return r && r->ok() ? Widen(Field(r->body, "modelName")) : std::wstring();
}

TvKey CheckTvKey(const std::wstring& address, const std::wstring& key, bool* remoteStart) {
    auto r = Call(address, L"system", "getWolMode", "", key);
    if (!r) return TvKey::NoAnswer;
    if (!r->ok()) return TvKey::Rejected;
    if (remoteStart) *remoteStart = Field(r->body, "enabled") == "true";
    return TvKey::Accepted;
}

bool SetTvPower(const std::wstring& address, const std::wstring& key, bool on) {
    auto r = Call(address, L"system", "setPowerStatus", on ? "{\"status\":true}" : "{\"status\":false}", key);
    return r && r->ok();
}

static std::string InputUri(int hdmiPort) { return "extInput:hdmi?port=" + std::to_string(hdmiPort); }

bool SetTvInput(const std::wstring& address, const std::wstring& key, int hdmiPort) {
    auto r = Call(address, L"avContent", "setPlayContent", "{\"uri\":\"" + InputUri(hdmiPort) + "\"}", key);
    return r && r->ok();
}

bool IsTvOnInput(const std::wstring& address, const std::wstring& key, int hdmiPort) {
    // While an app is open the TV answers with an error, which also means "not on that input".
    auto r = Call(address, L"avContent", "getPlayingContentInfo", "", key);
    return r && r->ok() && Field(r->body, "uri") == InputUri(hdmiPort);
}

std::wstring ReadMac(const std::wstring& address) {
    IN_ADDR ip{};
    if (InetPtonW(AF_INET, address.c_str(), &ip) != 1) return {};
    BYTE mac[8]{};
    ULONG size = sizeof(mac);
    if (SendARP(ip.s_addr, 0, mac, &size) != NO_ERROR || size != 6) return {};
    wchar_t text[18];
    swprintf_s(text, L"%02X-%02X-%02X-%02X-%02X-%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return text;
}

bool WakeOnLan(const std::wstring& mac, const std::wstring& address) {
    unsigned b[6];
    if (swscanf_s(mac.c_str(), L"%2x-%2x-%2x-%2x-%2x-%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) return false;
    BYTE packet[102];
    std::fill_n(packet, 6, (BYTE)0xFF);
    for (int i = 6; i < 102; ++i) packet[i] = (BYTE)b[i % 6];

    Winsock winsock;
    IN_ADDR ip{};
    InetPtonW(AF_INET, address.c_str(), &ip);
    ULONG tv = ntohl(ip.s_addr);

    // Broadcast on the TV's own network. This PC also has virtual adapters (VMware, Hyper-V), and a
    // plain 255.255.255.255 broadcast could leave through one of those instead.
    bool sent = false;
    for (auto& local : LocalAddresses()) {
        if (tv && (tv & local.mask) != (local.address & local.mask)) continue;
        Socket s(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
        if (s == INVALID_SOCKET) continue;
        BOOL yes = TRUE;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char*)&yes, sizeof(yes));
        auto from = Endpoint(local.address, 0);
        bind(s, (sockaddr*)&from, sizeof(from));
        for (u_short port : {(u_short)9, (u_short)7}) {
            auto to = Endpoint(local.address | ~local.mask, port);
            sent |= sendto(s, (char*)packet, sizeof(packet), 0, (sockaddr*)&to, sizeof(to)) == sizeof(packet);
        }
    }
    return sent;
}

bool IsOnSameNetwork(const std::wstring& address) {
    IN_ADDR ip{};
    if (InetPtonW(AF_INET, address.c_str(), &ip) != 1) return false;
    for (auto& local : LocalAddresses())
        if ((ntohl(ip.s_addr) & local.mask) == (local.address & local.mask)) return true;
    return false;
}

std::vector<FoundTv> FindTvs() {
    Winsock winsock;
    const char search[] =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n"
        "ST: urn:schemas-sony-com:service:ScalarWebAPI:1\r\n\r\n";
    auto group = Endpoint(0xEFFFFFFA, 1900);  // 239.255.255.250

    std::vector<SOCKET> sockets;
    for (auto& local : LocalAddresses()) {
        if (sockets.size() == FD_SETSIZE) break;
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) continue;
        auto from = Endpoint(local.address, 0);
        IN_ADDR outgoing = from.sin_addr;
        setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (char*)&outgoing, sizeof(outgoing));
        if (bind(s, (sockaddr*)&from, sizeof(from)) != 0) {
            closesocket(s);
            continue;
        }
        for (int i = 0; i < 2; ++i) sendto(s, search, sizeof(search) - 1, 0, (sockaddr*)&group, sizeof(group));
        sockets.push_back(s);
    }

    std::vector<std::wstring> addresses;
    ULONGLONG end = GetTickCount64() + 3000;
    while (!sockets.empty()) {
        ULONGLONG now = GetTickCount64();
        if (now >= end) break;
        fd_set ready;
        FD_ZERO(&ready);
        for (SOCKET s : sockets) FD_SET(s, &ready);
        timeval wait{(long)((end - now) / 1000), (long)((end - now) % 1000 * 1000)};
        if (select(0, &ready, nullptr, nullptr, &wait) <= 0) break;
        for (SOCKET s : sockets) {
            if (!FD_ISSET(s, &ready)) continue;
            char buffer[2048];
            sockaddr_in from{};
            int size = sizeof(from);
            int n = recvfrom(s, buffer, sizeof(buffer), 0, (sockaddr*)&from, &size);
            if (n <= 0) continue;
            if (std::string(buffer, n).find("schemas-sony-com") == std::string::npos) continue;
            wchar_t text[16];
            InetNtopW(AF_INET, &from.sin_addr, text, 16);
            if (std::find(addresses.begin(), addresses.end(), text) == addresses.end()) addresses.push_back(text);
        }
    }
    for (SOCKET s : sockets) closesocket(s);

    std::vector<FoundTv> found;
    for (auto& a : addresses) {
        auto r = Call(a, L"system", "getInterfaceInformation", "");  // soundbars and recorders answer too
        if (r && r->ok() && Field(r->body, "productCategory") == "tv") found.push_back({a, Widen(Field(r->body, "modelName"))});
    }
    return found;
}
