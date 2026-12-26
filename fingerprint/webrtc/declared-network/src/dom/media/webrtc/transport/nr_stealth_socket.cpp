/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network): see nr_stealth_socket.h and nr_stealth_address_layer.h. */

#include "StealthExitFamily.h"
#include "nsString.h"
#include "prerror.h"
#include "prio.h"
#include "prnetdb.h"

// nICEr is C++: its headers are not wrapped in extern "C". The config header first: the definitions nICEr is built with.
// clang-format off
#include "nr_stealth_nicer_config.h"
#include <csi_platform.h>
#include "nr_api.h"
#include "transport_addr.h"
#include "local_addr.h"
#include "nr_stealth_network.h"
#include "nr_stealth_address_layer.h"
#include "nr_stealth_socket.h"
// clang-format on

namespace mozilla {

namespace {

/* What one address layer knows of its socket. */
struct AddressLayerData {
  int64_t mContext = -1;
  bool mDeclared = false;  // bound to the declared address
  nr_transport_addr mSelf{};  // the declared address with the port the socket holds
  PRNetAddr mSelfAddr{};      // the same, as NSPR reads it
  uint16_t mOwnPort = 0;      // the port this layer registered as ours (0: none, or its owner registers it)
  /* The ports of ours this socket has exchanged a datagram with. Lives as long as the socket. */
  StealthOwnPorts mExchangedWith;
};

PRDescIdentity gAddressIdentity = PR_INVALID_IO_LAYER;
PRIOMethods gAddressMethods;

AddressLayerData* DataOf(PRFileDesc* aFd) { return reinterpret_cast<AddressLayerData*>(aFd->secret); }

uint16_t PortOf(const PRNetAddr& aAddr) {
  return PR_ntohs(aAddr.raw.family == PR_AF_INET6 ? aAddr.ipv6.port : aAddr.inet.port);
}

/* The peer is one of ours if its port is one of the process's now, or this socket already exchanged with it as ours: a
 * datagram is read after its sender closed (the DTLS close_notify of a closing PeerConnection), and one is still sent to
 * a peer that just closed. No time and no queue: the memory is the socket's own. */
using RewritePeer = int (*)(const nr_transport_addr*, const StealthOwnPorts&, nr_transport_addr*);

bool RewriteOwnPeer(RewritePeer aRewrite, AddressLayerData* aData, nr_transport_addr* aPeer) {
  if (!aRewrite(&aData->mSelf, StealthOwnPortsOfThisProcess(), aPeer)) {
    return aRewrite(&aData->mSelf, aData->mExchangedWith, aPeer) != 0;
  }
  uint16_t port = 0;
  if (!nr_transport_addr_get_port(aPeer, &port)) {
    aData->mExchangedWith.Add(aPeer->ip_version, port);
  }
  return true;
}

/* The socket holds the port of `aDeclared` (an address with a port): from here the layer reports it as its own. */
bool Declare(AddressLayerData* aData, const nr_transport_addr* aDeclared) {
  char text[64];
  uint16_t port = 0;
  if (nr_transport_addr_copy(&aData->mSelf, aDeclared) || nr_transport_addr_get_port(aDeclared, &port) ||
      nr_transport_addr_get_addrstring(aDeclared, text, sizeof(text)) ||
      PR_StringToNetAddr(text, &aData->mSelfAddr) != PR_SUCCESS) {
    return false;
  }
  if (aData->mSelfAddr.raw.family == PR_AF_INET6) {
    aData->mSelfAddr.ipv6.port = PR_htons(port);
  } else {
    aData->mSelfAddr.inet.port = PR_htons(port);
  }
  aData->mDeclared = true;
  return true;
}

/* True when `aAddr` is an address the machine is declared to have: the IPv4 of the declaration, or, for a socket of a
 * known context, the IPv6 of the exit of that context. */
bool IsDeclaredAddress(const nr_transport_addr* aAddr, int64_t aContext) {
  if (aAddr->ip_version == NR_IPV4) {
    nr_local_addr declared[2];
    int count = 0;
    if (nr_stealth_declared_addrs(declared, 2, &count)) {
      return false;
    }
    for (int i = 0; i < count; ++i) {
      if (declared[i].addr.ip_version == NR_IPV4 &&
          !nr_transport_addr_cmp(&declared[i].addr, aAddr, NR_TRANSPORT_ADDR_CMP_MODE_ADDR)) {
        return true;
      }
    }
    return false;
  }
  nsAutoCString text;
  nr_transport_addr exit;
  return aContext >= 0 && net::StealthContextIPv6Of(static_cast<uint32_t>(aContext), text) &&
         !nr_str_port_to_transport_addr(text.get(), nullptr, 0, IPPROTO_UDP, &exit) &&
         !nr_transport_addr_cmp(&exit, aAddr, NR_TRANSPORT_ADDR_CMP_MODE_ADDR);
}

PRStatus PR_CALLBACK AddressBind(PRFileDesc* aFd, const PRNetAddr* aAddr) {
  AddressLayerData* data = DataOf(aFd);
  nr_transport_addr wanted;
  uint16_t port = 0;
  if (nr_praddr_to_transport_addr(aAddr, &wanted, IPPROTO_UDP, 0) || nr_transport_addr_get_port(&wanted, &port)) {
    PR_SetError(PR_INVALID_ARGUMENT_ERROR, 0);
    return PR_FAILURE;
  }
  if (nr_stealth_addr_is_wildcard_ip(&wanted) || nr_transport_addr_is_loopback(&wanted)) {
    return StealthBind(aFd->lower, aAddr) ? PR_SUCCESS : PR_FAILURE;
  }
  if (!IsDeclaredAddress(&wanted, data->mContext)) {
    PR_SetError(PR_ADDRESS_NOT_AVAILABLE_ERROR, 0);
    return PR_FAILURE;
  }

  // The port asked for, and the next ones while another socket holds it (or the system keeps it): the ports of one
  // connection stay consecutive. A port outside the dynamic range (0) is asked once.
  PRNetAddr any;
  for (uint32_t n = 0;; ++n) {
    if (PR_SetNetAddr(PR_IpAddrAny, aAddr->raw.family, port, &any) != PR_SUCCESS) {
      return PR_FAILURE;
    }
    PR_SetError(0, 0);
    if (StealthBind(aFd->lower, &any)) {
      break;
    }
    const PRErrorCode error = PR_GetError();
    if ((error != PR_ADDRESS_IN_USE_ERROR && error != PR_NO_ACCESS_RIGHTS_ERROR) || port < StealthHostPorts::kFirst ||
        n >= StealthHostPorts::kLast - StealthHostPorts::kFirst) {
      return PR_FAILURE;
    }
    port = port == StealthHostPorts::kLast ? StealthHostPorts::kFirst : port + 1;
  }

  PRNetAddr bound;
  if (PR_GetSockName(aFd->lower, &bound) != PR_SUCCESS) {
    return PR_FAILURE;
  }
  port = PortOf(bound);
  if (nr_transport_addr_set_port(&wanted, port) || !Declare(data, &wanted)) {
    PR_SetError(PR_UNKNOWN_ERROR, 0);
    return PR_FAILURE;
  }
  data->mOwnPort = port;
  StealthOwnPortsOfThisProcess().Add(data->mSelf.ip_version, port);
  return PR_SUCCESS;
}

PRStatus PR_CALLBACK AddressGetSockName(PRFileDesc* aFd, PRNetAddr* aAddr) {
  AddressLayerData* data = DataOf(aFd);
  if (data->mDeclared) {
    *aAddr = data->mSelfAddr;
    return PR_SUCCESS;
  }
  return aFd->lower->methods->getsockname(aFd->lower, aAddr);
}

PRInt32 PR_CALLBACK AddressSendTo(PRFileDesc* aFd, const void* aBuf, PRInt32 aAmount, PRIntn aFlags,
                                  const PRNetAddr* aAddr, PRIntervalTime aTimeout) {
  AddressLayerData* data = DataOf(aFd);
  nr_transport_addr peer;
  PRNetAddr loopback;
  if (data->mDeclared && !nr_praddr_to_transport_addr(aAddr, &peer, IPPROTO_UDP, 0) &&
      RewriteOwnPeer(nr_stealth_own_peer_to_kernel, data, &peer) &&
      PR_SetNetAddr(PR_IpAddrLoopback, aAddr->raw.family, PortOf(*aAddr), &loopback) == PR_SUCCESS) {
    aAddr = &loopback;
  }
  return aFd->lower->methods->sendto(aFd->lower, aBuf, aAmount, aFlags, aAddr, aTimeout);
}

PRInt32 PR_CALLBACK AddressRecvFrom(PRFileDesc* aFd, void* aBuf, PRInt32 aAmount, PRIntn aFlags, PRNetAddr* aAddr,
                                    PRIntervalTime aTimeout) {
  AddressLayerData* data = DataOf(aFd);
  const PRInt32 read = aFd->lower->methods->recvfrom(aFd->lower, aBuf, aAmount, aFlags, aAddr, aTimeout);
  nr_transport_addr peer;
  if (read >= 0 && aAddr && data->mDeclared && !nr_praddr_to_transport_addr(aAddr, &peer, IPPROTO_UDP, 0) &&
      RewriteOwnPeer(nr_stealth_own_peer_from_kernel, data, &peer)) {
    const uint16_t port = PortOf(*aAddr);
    *aAddr = data->mSelfAddr;
    if (aAddr->raw.family == PR_AF_INET6) {
      aAddr->ipv6.port = PR_htons(port);
    } else {
      aAddr->inet.port = PR_htons(port);
    }
  }
  return read;
}

PRStatus PR_CALLBACK AddressClose(PRFileDesc* aFd) {
  PRFileDesc* layer = PR_PopIOLayer(aFd, gAddressIdentity);
  if (layer) {
    AddressLayerData* data = DataOf(layer);
    if (data->mOwnPort) {
      StealthOwnPortsOfThisProcess().Remove(data->mSelf.ip_version, data->mOwnPort);
    }
    delete data;
    layer->secret = nullptr;
    layer->dtor(layer);
  }
  return aFd->methods->close(aFd);
}

/* Puts a layer with `aData` over the socket; `aData` is the layer's from here, deleted when it cannot be pushed. */
bool PushAddressData(PRFileDesc* aFd, AddressLayerData* aData) {
  static const bool sMade = [] {
    gAddressIdentity = PR_GetUniqueIdentity("StealthAddress");
    gAddressMethods = *PR_GetDefaultIOMethods();
    gAddressMethods.bind = AddressBind;
    gAddressMethods.getsockname = AddressGetSockName;
    gAddressMethods.sendto = AddressSendTo;
    gAddressMethods.recvfrom = AddressRecvFrom;
    gAddressMethods.close = AddressClose;
    return gAddressIdentity != PR_INVALID_IO_LAYER;
  }();
  PRFileDesc* layer = sMade && aFd ? PR_CreateIOLayerStub(gAddressIdentity, &gAddressMethods) : nullptr;
  if (!layer) {
    delete aData;
    return false;
  }
  layer->secret = reinterpret_cast<PRFilePrivate*>(aData);
  if (PR_PushIOLayer(aFd, PR_TOP_IO_LAYER, layer) != PR_SUCCESS) {
    delete aData;
    layer->secret = nullptr;
    layer->dtor(layer);
    return false;
  }
  return true;
}

/* The wildcard of the family of `aAddr` on its port, same protocol. False when the port cannot be read or the address set.
 * An address of no IP family or of another protocol is left as it is, so that Mozilla's create, which converts neither
 * (nr_transport_addr_to_praddr), fails on it with its own answer. */
bool WildcardOnThePortOf(const nr_transport_addr* aAddr, nr_transport_addr* aWildcard) {
  const bool v4 = aAddr->ip_version == NR_IPV4;
  if ((!v4 && aAddr->ip_version != NR_IPV6) ||
      (aAddr->protocol != IPPROTO_TCP && aAddr->protocol != IPPROTO_UDP)) {
    return !nr_transport_addr_copy(aWildcard, aAddr);
  }
  PRNetAddr naddr;
  uint16_t port = 0;
  return !nr_transport_addr_get_port(aAddr, &port) &&
         PR_SetNetAddr(PR_IpAddrAny, v4 ? PR_AF_INET : PR_AF_INET6, port, &naddr) == PR_SUCCESS &&
         !nr_praddr_to_transport_addr(&naddr, aWildcard, aAddr->protocol, 0);
}

}  // namespace

int StealthNrSocket::create(nr_transport_addr* addr) {
  const bool declared = !nr_stealth_addr_is_wildcard_ip(addr) && !nr_transport_addr_is_loopback(addr);
  nr_transport_addr wildcard;
  if (declared && !WildcardOnThePortOf(addr, &wildcard)) {
    return R_INTERNAL;
  }

  // Mozilla's create answers R_INTERNAL for a failed bind and logs it, neither of which changes the NSPR error of this
  // thread: the error read here is the bind's. Cleared first, so that a later step that fails without one is not taken
  // for a busy port.
  PR_SetError(0, 0);
  int r = NrSocket::create(declared ? &wildcard : addr);
  if (r == R_INTERNAL && (PR_GetError() == PR_ADDRESS_IN_USE_ERROR || PR_GetError() == PR_NO_ACCESS_RIGHTS_ERROR)) {
    return R_ALREADY;
  }
  const bool udp = addr->protocol == IPPROTO_UDP;
  // Tests only (StealthFailNextSocketAttachForTests): the last step of create fails, before the port is one of ours.
  if (!r && udp && StealthTakeFailNextSocketAttachForTests()) {
    NrSocket::close();
    return R_INTERNAL;
  }
  if (r || !declared) {
    return r;
  }

  // The declared address with the port the socket holds. Same thread as every reader of my_addr_, and nothing has run on
  // it since the create above.
  uint16_t port = 0;
  if ((r = nr_transport_addr_get_port(&my_addr_, &port)) || (r = nr_transport_addr_copy(&my_addr_, addr)) ||
      (r = nr_transport_addr_set_port(&my_addr_, port))) {
    NrSocket::close();
    return r;
  }
  if (udp) {
    // The socket is bound already: the layer only rewrites what travels on it (the port stays registered by this object).
    AddressLayerData* data = new AddressLayerData();
    if (!Declare(data, &my_addr_)) {
      delete data;
      NrSocket::close();
      return R_INTERNAL;
    }
    if (!PushAddressData(fd_, data)) {
      NrSocket::close();
      return R_INTERNAL;
    }
    mOwnPort = port;
    StealthOwnPortsOfThisProcess().Add(my_addr_.ip_version, mOwnPort);
  }
  return 0;
}

void StealthNrSocket::close() {
  if (mOwnPort) {
    StealthOwnPortsOfThisProcess().Remove(my_addr_.ip_version, mOwnPort);
    mOwnPort = 0;
  }
  NrSocket::close();
}

bool StealthPushAddressLayer(PRFileDesc* aFd, int64_t aContext) {
  AddressLayerData* data = new AddressLayerData();
  data->mContext = aContext;
  return PushAddressData(aFd, data);
}

}  // namespace mozilla
