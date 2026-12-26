/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef mozilla_net_StealthPcUdpProxy_h
#define mozilla_net_StealthPcUdpProxy_h

#include <functional>

#include "mozilla/Mutex.h"
#include "mozilla/RefPtr.h"
#include "nsString.h"
#include "nsTArray.h"

class nsIPrincipal;
class nsIProxyInfo;
class nsIUDPSocket;
struct PRFileDesc;

namespace mozilla::dom {
class UDPSocketChild;
}

namespace mozilla::net {

class LoadInfoArgs;
class nsProxyInfo;
class WebrtcProxyConfig;

// Is this proxy SOCKS5 ("socks" or "socks5")? The type alone, not whether it carries UDP. aProxyInfo is not null.
bool StealthIsSocks5(nsProxyInfo* aProxyInfo);

// A SOCKS5 proxy: what Firefox learns when it opens a SOCKS5 connection (nsSOCKSIOLayer.cpp) and what the lookup of a
// PeerConnection answers. It is also the identity of a pool of UDP associations (nsSOCKSUDPIOLayer).
struct PcUdpSocks5Info {
  nsCString mHost;
  int32_t mPort = 0;
  nsCString mUser;
  nsCString mPass;
  bool operator==(const PcUdpSocks5Info& aOther) const {
    return mPort == aOther.mPort && mHost == aOther.mHost && mUser == aOther.mUser && mPass == aOther.mPass;
  }
  // The identity as one string: two proxies are equal exactly when their strings are (every field is length-prefixed). In
  // memory only, it holds the credentials: never logged.
  nsCString ToString() const {
    nsCString out;
    out.AppendLiteral("socks5:");
    for (const nsCString* field : {&mHost, &mUser, &mPass}) {
      out.AppendInt(static_cast<uint64_t>(field->Length()));
      out.Append(':');
      out.Append(*field);
      out.Append('|');
    }
    out.AppendInt(mPort);
    return out;
  }
};

/**
 * The proxy the UDP of one PeerConnection leaves by: what Firefox itself answers when asked which proxy the document of
 * the PeerConnection uses (nsIProtocolProxyService with the proxy filters, so per browser context, bypass list and
 * credentials included), asked once when the PeerConnection is configured. Any thread.
 *
 *   Resolving  the lookup is not done yet
 *   Direct     no proxy: UDP goes out as it does on a machine with none
 *   Socks5     the proxy that carries UDP by UDP ASSOCIATE (nsSOCKSUDPIOLayer)
 *   Blocked    a proxy that carries no UDP (HTTP, HTTPS, SOCKS4): UDP goes nowhere, as behind a router that drops it
 */
class PcUdpProxy final {
 public:
  NS_INLINE_DECL_THREADSAFE_REFCOUNTING(PcUdpProxy)

  enum class Kind : uint8_t { Resolving, Direct, Socks5, Blocked };

  using Socks5Info = PcUdpSocks5Info;

  // Any thread: start the lookup for the document of aLoadInfo (it is made on the main thread).
  static already_AddRefed<PcUdpProxy> Lookup(const LoadInfoArgs& aLoadInfo);

  // Any thread: the lookup for the browser context aUserContextId, for a socket the parent makes for a content process: there is no
  // document here, so the question is asked on the main thread with a null principal of that context. A question that cannot be put
  // is Blocked.
  static already_AddRefed<PcUdpProxy> LookupForContext(uint32_t aUserContextId);

  // An answer that is already known (the proxy of a test, a PeerConnection that has none).
  static already_AddRefed<PcUdpProxy> Known(Kind aKind, const PcUdpSocks5Info& aInfo = PcUdpSocks5Info());

  Kind GetKind(Socks5Info* aInfo = nullptr);

  // What the answer of the lookup means, as a pure function of it (the callback of Lookup calls it): a lookup that failed is a proxy that
  // is not known, so nothing goes out (Blocked); an answer with no proxy info is no proxy (Direct); a SOCKS5 proxy whose UDP the session
  // measured coherent is Socks5 (aInfo, if given, is filled with it); any other proxy carries no UDP (Blocked). Any thread.
  static Kind KindFor(nsresult aStatus, nsIProxyInfo* aProxyInfo, Socks5Info* aInfo = nullptr);

  // Any thread: aCallback runs, once, as soon as the kind is not Resolving (at once if it already is not), on the thread
  // that learned it or on the caller's.
  void WhenKnown(std::function<void()>&& aCallback);

 private:
  PcUdpProxy() = default;
  ~PcUdpProxy() = default;

  void Resolved(Kind aKind, const Socks5Info& aInfo);
  void DoLookup(const LoadInfoArgs& aLoadInfo);

  Mutex mMutex{"PcUdpProxy"};
  Kind mKind = Kind::Resolving;
  Socks5Info mInfo;
  nsTArray<std::function<void()>> mWaiting;
};

/**
 * NrSocketProxyConfig::NrSocketProxyConfig: the proxy the UDP of this PeerConnection leaves by (what Firefox answers for its
 * document), asked when the config is made, before the ICE gather asks for the first socket. Only the parent has a proxy of its own
 * here (a PeerConnection of its chrome): the sockets of a content PeerConnection are born in the parent, for the context the content
 * named (UDPSocketParent), and the content config keeps aProxy null. Read back by NrSocketProxyConfig::UdpProxy.
 * The road Juggler declared for the browser context of the document (StealthPcUdpRoad.h) is the answer, known at once; with none declared
 * the lookup is started and the kind is Resolving until it answers (WhenKnown).
 */
void StealthPcUdpProxyLookup(RefPtr<PcUdpProxy>& aProxy, const WebrtcProxyConfig& aConfig);

/**
 * The same, as the expression of NrSocketProxyConfig's constructor that makes its Private: aPrivate is the new Private (mStealthUdpProxy is its
 * member), the lookup is started on it and it is handed back, for mPrivate to own.
 */
template <typename PrivateT>
PrivateT* StealthPcUdpProxyOf(const WebrtcProxyConfig& aConfig, PrivateT* aPrivate) {
  StealthPcUdpProxyLookup(aPrivate->mStealthUdpProxy, aConfig);
  return aPrivate;
}

/**
 * The content side of a socket of a PeerConnection, which the parent makes (UDPSocketChild). Note (NrSocketBase::CreateSocket, socket
 * thread) keeps the userContextId of the PeerConnection, or nothing when there is no proxy config. Send (UDPSocketChild::Bind, on the
 * IO thread while the socket thread waits for it in NrUdpSocketIpc::create) takes it and gives it to the parent before the Bind, on a
 * socket with the STUN filter only. With nothing to give the parent has no road for the socket, and nothing leaves by it.
 */
void StealthPcSocketContextNote(const WebrtcProxyConfig* aConfig);
void StealthPcSocketContextSend(dom::UDPSocketChild* aChild, const nsACString& aFilterName);

/**
 * A socket the parent makes for a PeerConnection of a content process (UDPSocketParent): on the socket NSPR just opened, before the
 * options and the bind, the layer of the declared address (nr_stealth_address_layer.h) and, under it, the SOCKS5 UDP layer with the
 * road of the context. aContext is the userContextId the content named; negative when it named none, and then nothing leaves. The
 * road is the one Juggler declared for the context (StealthPcUdpRoad.h), else the lookup for the context; the socket holds its
 * datagrams until the road is known. True when a layer cannot be pushed: the socket must not be used.
 */
bool StealthPcSocketLayersFailed(PRFileDesc* aFd, int64_t aContext);

/**
 * UDPSocketParent::BindInternal, before InitWithAddress: aSocket is a socket of a PeerConnection when its principal is null (the
 * PBackground channel takes none other with a null principal). It gets the context the content named, -1 when it named none, and
 * InitWithAddress gives it the two layers above.
 */
void StealthUdpSocketOfContent(nsIUDPSocket* aSocket, nsIPrincipal* aPrincipal, int64_t aContext);

}  // namespace mozilla::net

#endif  // mozilla_net_StealthPcUdpProxy_h
