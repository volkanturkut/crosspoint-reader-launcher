// Small mDNS responder for Android (RFC 6762 subset).
//
// The firmware's File Transfer screen and Calibre flow advertise
// "http://<hostname>.local/" via Arduino's MDNS object. Android has no
// app-facing mDNS responder, so this thread listens on 224.0.0.251:5353,
// announces <hostname>.local (A record with the phone's Wi-Fi / hotspot IP)
// and the _http._tcp service (PTR / SRV / TXT), and answers matching queries.
// Receiving multicast needs a WifiManager.MulticastLock (acquired through
// WifiBridge.setMulticast from WiFiClass/Android JNI).
#include <ESPmDNS.h>
#include <WiFi.h>
#include <android/log.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#define MDNSLOG(...) __android_log_print(ANDROID_LOG_DEBUG, "CrossPointMdns", __VA_ARGS__)
#define MDNSLOGW(...) __android_log_print(ANDROID_LOG_WARN, "CrossPointMdns", __VA_ARGS__)

void setWifiMulticast(bool on);  // wifi_bridge.cpp

MDNSResponder MDNS;

namespace {

constexpr uint32_t kMdnsGroup = 0xE00000FB;  // 224.0.0.251
constexpr uint16_t kMdnsPort = 5353;
constexpr uint32_t kTtlHost = 120;
constexpr uint32_t kTtlService = 4500;

struct Iface {
  std::string name;
  uint32_t addr = 0;  // network byte order
};

struct State {
  std::atomic<bool> running{false};
  std::thread thread;
  int sock = -1;
  std::string host;      // "crosspoint"
  std::string service;   // "_http"
  std::string proto;     // "_tcp"
  std::string instance;  // "CrossPoint"
  uint16_t port = 80;
  std::atomic<uint16_t> httpPort{0};
  std::atomic<uint32_t> lastAnnounce{0};
} g;

std::string lowerCopy(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::vector<Iface> listInterfaces() {
  std::vector<Iface> out;
  struct ifaddrs* ifs = nullptr;
  if (getifaddrs(&ifs) != 0) return out;
  for (struct ifaddrs* it = ifs; it; it = it->ifa_next) {
    if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
    if (!(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
    const std::string name = it->ifa_name;
    if (name.rfind("rmnet", 0) == 0 || name.rfind("dummy", 0) == 0 || name.rfind("tun", 0) == 0 ||
        name.rfind("p2p", 0) == 0 || name.rfind("ccmni", 0) == 0)
      continue;
    auto* sin = reinterpret_cast<struct sockaddr_in*>(it->ifa_addr);
    if (sin->sin_addr.s_addr == 0) continue;
    Iface f;
    f.name = name;
    f.addr = sin->sin_addr.s_addr;
    out.push_back(f);
  }
  freeifaddrs(ifs);
  return out;
}

// IPv4 address in host byte order (192.168.1.33 -> 0xC0A80121), as written
// big-endian into the A record.
uint32_t currentIp() {
  // AP mode: the hotspot's own address; otherwise the station address the
  // firmware knows; never 0.0.0.0.
  const wifi_mode_t m = WiFi.getMode();
  if (m & WIFI_MODE_AP) {
    const IPAddress ap = WiFi.softAPIP();
    if (ap.v4() != 0) return ap.v4();
  }
  const IPAddress sta = WiFi.localIP();
  if (sta.v4() != 0) return sta.v4();
  for (const auto& f : listInterfaces()) {
    if (f.name == "wlan0") return ntohl(f.addr);
  }
  for (const auto& f : listInterfaces()) {
    if (f.name.find("wlan") != std::string::npos || f.name.find("swlan") != std::string::npos) return ntohl(f.addr);
  }
  return 0;
}

// ---------------------------------------------------------------- wire helpers
void push16(std::string& b, uint16_t v) {
  b.push_back(static_cast<char>(v >> 8));
  b.push_back(static_cast<char>(v & 0xFF));
}
void push32(std::string& b, uint32_t v) {
  b.push_back(static_cast<char>((v >> 24) & 0xFF));
  b.push_back(static_cast<char>((v >> 16) & 0xFF));
  b.push_back(static_cast<char>((v >> 8) & 0xFF));
  b.push_back(static_cast<char>(v & 0xFF));
}
void pushName(std::string& b, const std::string& dotted) {
  size_t pos = 0;
  while (pos < dotted.size()) {
    size_t dot = dotted.find('.', pos);
    if (dot == std::string::npos) dot = dotted.size();
    const size_t len = dot - pos;
    if (len == 0 || len > 63) break;
    b.push_back(static_cast<char>(len));
    b.append(dotted, pos, len);
    pos = dot + 1;
  }
  b.push_back('\0');
}
uint16_t read16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

// Reads a (possibly compressed) name starting at off; returns the offset after
// the name in the original buffer.
size_t readName(const uint8_t* buf, size_t len, size_t off, std::string& out) {
  size_t pos = off;
  size_t after = off;
  bool jumped = false;
  int guard = 0;
  while (pos < len && guard++ < 64) {
    const uint8_t c = buf[pos];
    if (c == 0) {
      if (!jumped) after = pos + 1;
      break;
    }
    if ((c & 0xC0) == 0xC0) {
      if (pos + 1 >= len) break;
      const size_t ptr = ((c & 0x3F) << 8) | buf[pos + 1];
      if (!jumped) after = pos + 2;
      jumped = true;
      pos = ptr;
      continue;
    }
    if (c & 0xC0) break;  // unsupported label type
    const size_t l = std::min<size_t>(c, len - pos - 1);
    if (!out.empty()) out.push_back('.');
    out.append(reinterpret_cast<const char*>(buf + pos + 1), l);
    pos += 1 + l;
    if (!jumped) after = pos;
  }
  return after;
}

struct Query {
  std::string name;  // lower-case, no trailing dot
  uint16_t type = 0;
  uint16_t qclass = 0;
};

void addRecord(std::string& pkt, const std::string& name, uint16_t type, uint16_t cls, uint32_t ttl,
               const std::string& rdata) {
  pushName(pkt, name);
  push16(pkt, type);
  push16(pkt, cls);
  push32(pkt, ttl);
  push16(pkt, static_cast<uint16_t>(rdata.size()));
  pkt += rdata;
}

// Builds the records that answer a query for `qname` (lower-case) / qtype.
// Returns true when at least one record was added to `answers`.
bool buildAnswers(const std::vector<Query>& questions, bool announceAll, std::string& answers) {
  const uint32_t ip = currentIp();
  const std::string hostFqdn = lowerCopy(g.host) + ".local";
  const std::string svc = g.service + "." + g.proto + ".local";
  const std::string inst = lowerCopy(g.instance) + "." + svc;
  const uint16_t port = g.httpPort.load() != 0 ? g.httpPort.load() : g.port;
  const bool hasIp = ip != 0;
  size_t before = answers.size();

  auto addHost = [&]() {
    if (!hasIp) return;
    std::string rdata;
    push32(rdata, ip);
    addRecord(answers, hostFqdn, 1 /*A*/, 0x8001 /*IN + cache-flush*/, kTtlHost, rdata);
  };
  auto addSrv = [&]() {
    std::string rdata;
    push16(rdata, 0);  // priority
    push16(rdata, 0);  // weight
    push16(rdata, port);
    pushName(rdata, hostFqdn);
    addRecord(answers, inst, 33 /*SRV*/, 0x8001, kTtlHost, rdata);
  };
  auto addTxt = [&]() {
    std::string rdata;
    rdata.push_back('\0');
    addRecord(answers, inst, 16 /*TXT*/, 0x8001, kTtlService, rdata);
  };
  auto addPtr = [&]() {
    std::string rdata;
    pushName(rdata, inst);
    addRecord(answers, svc, 12 /*PTR*/, 1, kTtlService, rdata);
  };
  auto addServicesPtr = [&]() {
    std::string rdata;
    pushName(rdata, svc);
    addRecord(answers, "_services._dns-sd._udp.local", 12 /*PTR*/, 1, kTtlService, rdata);
  };

  if (announceAll) {
    addHost();
    addPtr();
    addSrv();
    addTxt();
    addServicesPtr();
    return answers.size() > before;
  }

  for (const Query& q : questions) {
    const std::string& n = q.name;
    const uint16_t t = q.type;
    if (n == hostFqdn) {
      if (t == 1 || t == 255) addHost();
    } else if (n == svc) {
      if (t == 12 || t == 255) addPtr();
    } else if (n == inst) {
      if (t == 33 || t == 255) addSrv();
      if (t == 16 || t == 255) addTxt();
      if (t == 255) addHost();
    } else if (n == "_services._dns-sd._udp.local") {
      if (t == 12 || t == 255) addServicesPtr();
    }
  }
  return answers.size() > before;
}

void sendPacket(int sock, const std::string& pkt, const struct sockaddr_in* dst, uint32_t ifaceAddr) {
  if (ifaceAddr != 0) {
    struct ip_mreq mreq {};
    mreq.imr_multiaddr.s_addr = htonl(kMdnsGroup);
    mreq.imr_interface.s_addr = ifaceAddr;
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &mreq.imr_interface, sizeof(struct in_addr));
  }
  ::sendto(sock, pkt.data(), pkt.size(), 0, reinterpret_cast<const struct sockaddr*>(dst), sizeof(*dst));
}

void announce(int sock) {
  std::string answers;
  if (!buildAnswers({}, true, answers)) return;
  std::string pkt;
  push16(pkt, 0);  // id
  push16(pkt, 0x8400);  // response + authoritative
  push16(pkt, 0);  // qdcount
  push16(pkt, static_cast<uint16_t>([&] {
           // count records in answers (parse via sequential name skip)
           size_t off = 0, count = 0;
           const uint8_t* b = reinterpret_cast<const uint8_t*>(answers.data());
           while (off < answers.size()) {
             std::string nm;
             off = readName(b, answers.size(), off, nm);
             if (off + 10 > answers.size()) break;
             const uint16_t rdlen = read16(b + off + 8);
             off += 10 + rdlen;
             count++;
           }
           return count;
         }()));
  push16(pkt, 0);
  push16(pkt, 0);
  pkt += answers;
  struct sockaddr_in dst {};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(kMdnsPort);
  dst.sin_addr.s_addr = htonl(kMdnsGroup);
  for (const auto& f : listInterfaces()) sendPacket(sock, pkt, &dst, f.addr);
}

thread_local struct sockaddr_in tlsLastSender {};

void handlePacket(int sock, const uint8_t* buf, size_t len) {
  if (len < 12) return;
  const uint16_t flags = read16(buf + 2);
  if (flags & 0x8000) return;  // a response, not a query
  const uint16_t qd = read16(buf + 4);
  std::vector<Query> qs;
  size_t off = 12;
  for (uint16_t i = 0; i < qd && off < len; i++) {
    std::string name;
    off = readName(buf, len, off, name);
    if (off + 4 > len) break;
    Query q;
    q.name = lowerCopy(name);
    q.type = read16(buf + off);
    q.qclass = read16(buf + off + 2);
    off += 4;
    qs.push_back(q);
  }
  if (qs.empty()) return;
  std::string answers;
  const bool matched = buildAnswers(qs, false, answers);
  MDNSLOG("query %s type %u from port %u -> %s", qs[0].name.c_str(), qs[0].type, ntohs(tlsLastSender.sin_port),
          matched ? "answering" : "no match");
  if (!matched) return;

  // Count answers.
  size_t count = 0;
  {
    size_t o = 0;
    const uint8_t* b = reinterpret_cast<const uint8_t*>(answers.data());
    while (o < answers.size()) {
      std::string nm;
      o = readName(b, answers.size(), o, nm);
      if (o + 10 > answers.size()) break;
      o += 10 + read16(b + o + 8);
      count++;
    }
  }

  struct sockaddr_in from {};
  socklen_t fromLen = sizeof(from);
  if (::getpeername(sock, reinterpret_cast<struct sockaddr*>(&from), &fromLen) != 0) {
    // Not connected: fall back to multicast outgoing (handled by caller).
  }

  // Legacy unicast query (source port != 5353): reply directly to the sender,
  // echoing the id and the question section (RFC 6762 section 6.7).
  const bool legacy = ntohs(tlsLastSender.sin_port) != kMdnsPort;
  if (legacy) {
    std::string pkt;
    push16(pkt, read16(buf));  // id
    push16(pkt, 0x8400);
    push16(pkt, 1);
    push16(pkt, static_cast<uint16_t>(count));
    push16(pkt, 0);
    push16(pkt, 0);
    std::string qname;
    readName(buf, len, 12, qname);
    pushName(pkt, qname);
    push16(pkt, qs[0].type);
    push16(pkt, 0x0001);
    pkt += answers;
    ::sendto(sock, pkt.data(), pkt.size(), 0, reinterpret_cast<const struct sockaddr*>(&tlsLastSender),
             sizeof(tlsLastSender));
    return;
  }

  // Multicast query from a real mDNS client: multicast the response out of
  // every interface so it reaches the link the query came from.
  std::string pkt;
  push16(pkt, 0);
  push16(pkt, 0x8400);
  push16(pkt, 0);
  push16(pkt, static_cast<uint16_t>(count));
  push16(pkt, 0);
  push16(pkt, 0);
  pkt += answers;
  struct sockaddr_in dst {};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(kMdnsPort);
  dst.sin_addr.s_addr = htonl(kMdnsGroup);
  for (const auto& f : listInterfaces()) sendPacket(sock, pkt, &dst, f.addr);
}

void loop() {
  while (g.running.load()) {
    struct pollfd pfd {g.sock, POLLIN, 0};
    const int r = ::poll(&pfd, 1, 500);
    if (r > 0 && (pfd.revents & POLLIN)) {
      uint8_t buf[1500];
      struct sockaddr_in from {};
      socklen_t fromLen = sizeof(from);
      const ssize_t n = ::recvfrom(g.sock, buf, sizeof(buf), 0, reinterpret_cast<struct sockaddr*>(&from), &fromLen);
      if (n > 0) {
        tlsLastSender = from;
        handlePacket(g.sock, buf, static_cast<size_t>(n));
      }
    }
    const uint32_t now = millis();
    if (now - g.lastAnnounce.load() >= 60000) {
      g.lastAnnounce = now;
      announce(g.sock);
    }
  }
}

}  // namespace

void MDNSResponder::setHttpPort(uint16_t port) { g.httpPort = port; }

bool MDNSResponder::begin(const char* hostname) {
  end();
  std::string h = hostname && *hostname ? hostname : "crosspoint";
  h = lowerCopy(h);
  if (h.size() > 6 && h.compare(h.size() - 6, 6, ".local") == 0) h.resize(h.size() - 6);
  g.host = h;
  g.instance = g.host.empty() ? std::string("CrossPoint") : std::string(1, static_cast<char>(std::toupper(g.host[0]))) + g.host.substr(1);
  if (g.service.empty()) {
    g.service = "_http";
    g.proto = "_tcp";
  }
  g.port = g.httpPort.load() != 0 ? g.httpPort.load() : 80;

  setWifiMulticast(true);
  const int sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock < 0) {
    MDNSLOGW("socket failed: %s", std::strerror(errno));
    return false;
  }
  int one = 1;
  setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
  setsockopt(sock, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
  int ttl = 255;
  setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
  setsockopt(sock, IPPROTO_IP, IP_MULTICAST_LOOP, &one, sizeof(one));
  struct sockaddr_in addr {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(kMdnsPort);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    MDNSLOGW("bind 5353 failed: %s", std::strerror(errno));
    ::close(sock);
    return false;
  }
  bool joinedAny = false;
  for (const auto& f : listInterfaces()) {
    struct ip_mreq mreq {};
    mreq.imr_multiaddr.s_addr = htonl(kMdnsGroup);
    mreq.imr_interface.s_addr = f.addr;
    if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) == 0) joinedAny = true;
  }
  if (!joinedAny) {
    MDNSLOGW("could not join 224.0.0.251 on any interface");
  }
  g.sock = sock;
  g.running = true;
  g.lastAnnounce = millis();
  g.thread = std::thread(loop);
  MDNSLOG("mDNS responder for %s.local (%s.%s port %u)", g.host.c_str(), g.service.c_str(), g.proto.c_str(),
          static_cast<unsigned>(g.port));
  // First announcement once the thread is up.
  std::thread([] {
    delay(50);
    if (g.running.load()) announce(g.sock);
  }).detach();
  return true;
}

void MDNSResponder::end() {
  if (!g.running.exchange(false)) {
    return;
  }
  if (g.thread.joinable()) g.thread.join();
  if (g.sock >= 0) {
    ::close(g.sock);
    g.sock = -1;
  }
  setWifiMulticast(false);
  MDNSLOG("mDNS responder stopped");
}

void MDNSResponder::addService(const char* service, const char* proto, uint16_t port, const char* instanceName) {
  if (service && proto) {
    g.service = std::string("_") + service;
    g.proto = std::string("_") + proto;
    g.port = port;
  }
  if (instanceName && *instanceName) g.instance = instanceName;
}
