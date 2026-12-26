/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/proxy-udp)
//
// The plain NSPR pieces the WebRTC gtests share: a receiver, the address of the host, and a SOCKS5 proxy that carries UDP. NSPR only,
// so a unit with nICEr headers and a unit with IPDL headers (which do not mix) both include it.

#ifndef StealthTestNet_h
#define StealthTestNet_h

#include "gtest/gtest.h"

#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "nsThreadUtils.h"
#include "prerror.h"
#include "prio.h"
#include "prnetdb.h"

namespace stealthtest {

// A plain NSPR UDP socket bound to the wildcard, on a port the system chose.
inline PRFileDesc* PlainSocketOnAnyPort() {
  PRFileDesc* s = PR_NewUDPSocket();
  PRNetAddr any;
  PR_InitializeNetAddr(PR_IpAddrAny, 0, &any);
  EXPECT_EQ(PR_SUCCESS, PR_Bind(s, &any));
  return s;
}

inline uint16_t PortOf(PRFileDesc* aSocket) {
  PRNetAddr bound;
  EXPECT_EQ(PR_SUCCESS, PR_GetSockName(aSocket, &bound));
  return PR_ntohs(bound.inet.port);
}

// The address of this host that is not loopback (a datagram to the loopback goes direct in every state): where a receiver can stand.
inline std::string HostAddressString() {
  PRNetAddr probe;
  PR_InitializeNetAddr(PR_IpAddrNull, 9, &probe);
  probe.inet.ip = PR_htonl(0xC0000201);  // 192.0.2.1: nothing is sent
  PRFileDesc* s = PR_NewUDPSocket();
  PRNetAddr mine;
  PR_InitializeNetAddr(PR_IpAddrAny, 0, &mine);
  if (PR_Connect(s, &probe, PR_INTERVAL_NO_WAIT) == PR_SUCCESS) {
    PR_GetSockName(s, &mine);
  }
  PR_Close(s);
  char text[64] = {0};
  EXPECT_EQ(PR_SUCCESS, PR_NetAddrToString(&mine, text, sizeof(text)));
  return text;
}

inline bool RecvAll(PRFileDesc* aFd, uint8_t* aBuf, int32_t aLen) {
  int32_t got = 0;
  while (got < aLen) {
    int32_t n = PR_Recv(aFd, aBuf + got, aLen - got, 0, PR_SecondsToInterval(5));
    if (n <= 0) {
      return false;
    }
    got += n;
  }
  return true;
}

// A SOCKS5 proxy that carries UDP, for one test: "no authentication", every UDP ASSOCIATE answered with a relay on the loopback, the
// control connection kept until the client closes it (RFC 1928 section 6). It counts the associations it answered.
class UdpCarryingSocks final {
 public:
  UdpCarryingSocks() {
    mListener = PR_NewTCPSocket();
    PRNetAddr addr;
    PR_InitializeNetAddr(PR_IpAddrLoopback, 0, &addr);
    EXPECT_EQ(PR_SUCCESS, PR_Bind(mListener, &addr));
    EXPECT_EQ(PR_SUCCESS, PR_Listen(mListener, 16));
    PRNetAddr bound;
    EXPECT_EQ(PR_SUCCESS, PR_GetSockName(mListener, &bound));
    mPort = PR_ntohs(bound.inet.port);
    mRelay = PR_NewUDPSocket();
    EXPECT_EQ(PR_SUCCESS, PR_Bind(mRelay, &addr));
    EXPECT_EQ(PR_SUCCESS, PR_GetSockName(mRelay, &bound));
    mRelayPort = bound.inet.port;  // network order, as the reply carries it
    mAcceptor = std::thread([this] { Accept(); });
  }
  ~UdpCarryingSocks() {
    mStop = true;
    mAcceptor.join();
    for (std::thread& client : mClients) {
      client.join();
    }
    PR_Close(mListener);
    PR_Close(mRelay);
  }
  uint16_t Port() const { return mPort; }
  // The relay a test reads: what the client sent through the proxy, with the SOCKS5 header of each datagram.
  PRFileDesc* Relay() const { return mRelay; }
  uint32_t Answered() const { return mAnswered; }
  // The clients whose handshake ended without an answer from this proxy: an end state that excludes a further answer.
  uint32_t Unanswered() const { return mUnanswered; }

 private:
  // The main thread of a test spins on Answered() and Unanswered() and re-reads them only after an event of its own: each change
  // of either, made on a thread of the proxy, wakes it.
  static void WakeTheMainThread() { NS_DispatchToMainThread(NS_NewRunnableFunction("StealthTest SOCKS proxy", [] {})); }

  void Accept() {
    while (!mStop) {
      PRNetAddr from;
      PRFileDesc* client = PR_Accept(mListener, &from, PR_MillisecondsToInterval(50));
      if (client) {
        mClients.emplace_back([this, client] { Serve(client); });
      }
    }
  }
  void Serve(PRFileDesc* aClient) {
    uint8_t greeting[2];
    uint8_t methods[255];
    uint8_t associate[10];
    const uint8_t chosen[2] = {0x05, 0x00};
    bool answered = false;
    if (RecvAll(aClient, greeting, 2) && RecvAll(aClient, methods, greeting[1]) &&
        PR_Send(aClient, chosen, 2, 0, PR_SecondsToInterval(5)) == 2 && RecvAll(aClient, associate, sizeof(associate))) {
      uint8_t reply[10] = {0x05, 0x00, 0x00, 0x01, 127, 0, 0, 1, 0, 0};
      std::memcpy(reply + 8, &mRelayPort, 2);
      if (PR_Send(aClient, reply, sizeof(reply), 0, PR_SecondsToInterval(5)) == static_cast<int32_t>(sizeof(reply))) {
        answered = true;
        ++mAnswered;
        WakeTheMainThread();
        uint8_t b;
        while (!mStop) {
          int32_t n = PR_Recv(aClient, &b, 1, 0, PR_MillisecondsToInterval(20));
          if (n == 0 || (n < 0 && PR_GetError() != PR_IO_TIMEOUT_ERROR)) {
            break;
          }
        }
      }
    }
    if (!answered) {
      ++mUnanswered;
      WakeTheMainThread();
    }
    PR_Close(aClient);
  }

  PRFileDesc* mListener = nullptr;
  PRFileDesc* mRelay = nullptr;
  uint16_t mPort = 0;
  uint16_t mRelayPort = 0;
  std::thread mAcceptor;
  std::vector<std::thread> mClients;  // only the acceptor adds; the destructor joins them after the acceptor is gone
  std::atomic<bool> mStop{false};
  std::atomic<uint32_t> mAnswered{0};
  std::atomic<uint32_t> mUnanswered{0};
};

}  // namespace stealthtest

#endif  // StealthTestNet_h
