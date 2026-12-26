/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "StealthPcUdpProxy.h"

#include "StealthPcUdpRoad.h"
#include "mozilla/Atomics.h"
#include "mozilla/LoadInfo.h"
#include "mozilla/Maybe.h"
#include "mozilla/NullPrincipal.h"
#include "mozilla/OriginAttributes.h"
#include "mozilla/dom/network/UDPSocketChild.h"
#include "mozilla/dom/network/UDPSocketParent.h"
#include "mozilla/ipc/BackgroundUtils.h"
#include "mozilla/net/NeckoChannelParams.h"
#include "mozilla/net/ProxyConfigLookup.h"
#include "mozilla/net/StealthDocumentChannel.h"
#include "mozilla/net/WebrtcProxyConfig.h"
#include "nsIContentPolicy.h"
#include "nsILoadInfo.h"
#include "nsIProtocolProxyService.h"
#include "nsIProxyInfo.h"
#include "nsISocketFilter.h"
#include "nsIURI.h"
#include "nsNetUtil.h"
#include "nsProxyInfo.h"
#include "nsSOCKSUDPIOLayer.h"
#include "nsThreadUtils.h"
#include "nsUDPSocket.h"
#include "nsXULAppAPI.h"
#ifdef MOZ_WEBRTC
#  include "transport/nr_stealth_address_layer.h"
#endif

namespace mozilla::net {

// These pointers are declared in nsProtocolProxyService.cpp; the type of an nsProxyInfo is compared by pointer (as nsProxyInfo.cpp does).
extern const char kProxyType_SOCKS[];
extern const char kProxyType_SOCKS5[];

// static
already_AddRefed<PcUdpProxy> PcUdpProxy::Known(Kind aKind, const Socks5Info& aInfo) {
  RefPtr<PcUdpProxy> proxy = new PcUdpProxy();
  proxy->mKind = aKind;
  proxy->mInfo = aInfo;
  return proxy.forget();
}

// static
already_AddRefed<PcUdpProxy> PcUdpProxy::Lookup(const LoadInfoArgs& aLoadInfo) {
  RefPtr<PcUdpProxy> proxy = new PcUdpProxy();
  // The lookup is made on the main thread; the arguments are copied into the runnable.
  (void)NS_DispatchToMainThread(NS_NewRunnableFunction(
      "PcUdpProxy::Lookup", [proxy, args = aLoadInfo]() { proxy->DoLookup(args); }));
  return proxy.forget();
}

// static
already_AddRefed<PcUdpProxy> PcUdpProxy::LookupForContext(uint32_t aUserContextId) {
  RefPtr<PcUdpProxy> proxy = new PcUdpProxy();
  // A principal and a load info are made on the main thread. The proxy filters are asked as for a document of the context: what they
  // read of it is the context (OriginAttributes), and there is no document here.
  (void)NS_DispatchToMainThread(NS_NewRunnableFunction("PcUdpProxy::LookupForContext", [proxy, aUserContextId]() {
    OriginAttributes attrs;
    attrs.mUserContextId = aUserContextId;
    nsCOMPtr<nsIPrincipal> principal = NullPrincipal::Create(attrs);
    Result<RefPtr<LoadInfo>, nsresult> loadInfo =
        LoadInfo::Create(principal, principal, nullptr, nsILoadInfo::SEC_ALLOW_CROSS_ORIGIN_SEC_CONTEXT_IS_NULL,
                         nsIContentPolicy::TYPE_PROXIED_WEBRTC_MEDIA);
    LoadInfoArgs args;
    const RefPtr<LoadInfo> info = loadInfo.unwrapOr(nullptr);
    if (!info || NS_FAILED(mozilla::ipc::LoadInfoToLoadInfoArgs(info, &args))) {
      proxy->Resolved(Kind::Blocked, Socks5Info());
      return;
    }
    proxy->DoLookup(args);
  }));
  return proxy.forget();
}

void PcUdpProxy::DoLookup(const LoadInfoArgs& aLoadInfo) {
  MOZ_ASSERT(NS_IsMainThread());
  // The question is "which proxy does this browser context use for the internet?", not "for the address of this page": the
  // UDP of a PeerConnection goes to STUN and TURN servers on the internet whatever the page is. A page on the loopback, a
  // file:, a data: or a sandboxed srcdoc has no proxy of its own address (Necko answers "none" for them, or runs no filter),
  // and that answer must not become "this PeerConnection has no proxy" while the context has one. So the lookup asks about a
  // public https address, with the load info of the document: the proxy filters then see the context of the page.
  nsCOMPtr<nsIURI> uri;
  nsresult rv = NS_NewURI(getter_AddRefs(uri), "https://stun.invalid/"_ns);
  if (NS_FAILED(rv)) {
    Resolved(Kind::Blocked, Socks5Info());
    return;
  }
  RefPtr<PcUdpProxy> self = this;
  // The load info of the document is the one of this lookup alone: Create takes it (StealthDocumentChannel.h).
  StealthSetLookupLoadInfo(Some(aLoadInfo));
  rv = ProxyConfigLookup::Create(
      [self](nsIProxyInfo* aProxyInfo, nsresult aStatus) {
        Socks5Info info;
        const Kind kind = KindFor(aStatus, aProxyInfo, &info);
        self->Resolved(kind, info);
      },
      uri, nsIProtocolProxyService::RESOLVE_PREFER_SOCKS_PROXY, false, nullptr);
  if (NS_FAILED(rv)) {
    // The lookup could not be made: the proxy is not known, so nothing goes out (see above).
    Resolved(Kind::Blocked, Socks5Info());
  }
}

// static
PcUdpProxy::Kind PcUdpProxy::KindFor(nsresult aStatus, nsIProxyInfo* aProxyInfo, Socks5Info* aInfo) {
  Socks5Info scratch;
  Socks5Info& info = aInfo ? *aInfo : scratch;
  info = Socks5Info();
  // A failed lookup is a proxy that is not known: nothing goes out. A lookup that answers with no proxy info is a
  // PeerConnection with no proxy.
  Kind kind = NS_SUCCEEDED(aStatus) ? Kind::Direct : Kind::Blocked;
  if (NS_SUCCEEDED(aStatus) && aProxyInfo) {
    nsAutoCString type;
    aProxyInfo->GetType(type);
    uint32_t flags = 0;
    aProxyInfo->GetFlags(&flags);
    if (type.EqualsLiteral("socks") && (flags & nsIProxyInfo::CARRIES_COHERENT_UDP)) {
      // SOCKS5 whose UDP the session measured coherent: the road of the PeerConnection's UDP.
      kind = Kind::Socks5;
      aProxyInfo->GetHost(info.mHost);
      aProxyInfo->GetPort(&info.mPort);
      aProxyInfo->GetUsername(info.mUser);
      aProxyInfo->GetPassword(info.mPass);
    } else if (!type.EqualsLiteral("direct")) {
      kind = Kind::Blocked;
    }
  }
  return kind;
}

void PcUdpProxy::Resolved(Kind aKind, const Socks5Info& aInfo) {
  nsTArray<std::function<void()>> waiting;
  {
    MutexAutoLock lock(mMutex);
    if (mKind != Kind::Resolving) {
      return;
    }
    mKind = aKind;
    mInfo = aInfo;
    waiting = std::move(mWaiting);
  }
  for (auto& callback : waiting) {
    callback();
  }
}

PcUdpProxy::Kind PcUdpProxy::GetKind(Socks5Info* aInfo) {
  MutexAutoLock lock(mMutex);
  if (aInfo && mKind == Kind::Socks5) {
    *aInfo = mInfo;
  }
  return mKind;
}

void PcUdpProxy::WhenKnown(std::function<void()>&& aCallback) {
  {
    MutexAutoLock lock(mMutex);
    if (mKind == Kind::Resolving) {
      mWaiting.AppendElement(std::move(aCallback));
      return;
    }
  }
  aCallback();
}

void StealthPcUdpProxyLookup(RefPtr<PcUdpProxy>& aProxy, const WebrtcProxyConfig& aConfig) {
  if (XRE_IsParentProcess()) {
    // The road Juggler declared for the browser context of the document (StealthPcUdpRoad.h): the kind is known when the PeerConnection is
    // born. A road that was not declared (a proxy that does not come as a record) is asked, and the socket holds its datagrams until
    // the answer (nsSOCKSUDPIOLayer).
    aProxy = StealthPcUdpRoadOf(aConfig.loadInfoArgs().originAttributes().mUserContextId);
    if (!aProxy) {
      aProxy = PcUdpProxy::Lookup(aConfig.loadInfoArgs());
    }
  }
}

// The context of the PeerConnection of the socket the content process is asking for, -1 when none. One at a time: the socket thread
// writes it and then waits for the IO thread to read it (NrUdpSocketIpc::create), so no other socket is noted in between.
static Atomic<int64_t> sStealthPcSocketContext(-1);

void StealthPcSocketContextNote(const WebrtcProxyConfig* aConfig) {
  sStealthPcSocketContext =
      aConfig ? int64_t(aConfig->loadInfoArgs().originAttributes().mUserContextId) : int64_t(-1);
}

void StealthPcSocketContextSend(dom::UDPSocketChild* aChild, const nsACString& aFilterName) {
  if (!aFilterName.EqualsLiteral(NS_NETWORK_SOCKET_FILTER_HANDLER_STUN_SUFFIX)) {
    return;
  }
  const int64_t context = sStealthPcSocketContext.exchange(-1);
  if (context >= 0) {
    (void)aChild->SendStealthContext(static_cast<uint32_t>(context));
  }
}

bool StealthPcSocketLayersFailed(PRFileDesc* aFd, int64_t aContext) {
#ifdef MOZ_WEBRTC
  if (!StealthPushAddressLayer(aFd, aContext)) {
    return true;
  }
  RefPtr<PcUdpProxy> road;
  if (aContext < 0) {
    // The content never said the context of the socket: there is no road for it.
    road = PcUdpProxy::Known(PcUdpProxy::Kind::Blocked);
  } else {
    const uint32_t context = static_cast<uint32_t>(aContext);
    road = StealthPcUdpRoadOf(context);
    if (!road) {
      road = PcUdpProxy::LookupForContext(context);
    }
  }
  return NS_FAILED(nsSOCKSUDPIOLayerPushOnUnbornSocket(aFd, road));
#else
  return true;  // no WebRTC, no PeerConnection: such a socket does not exist
#endif
}

void StealthUdpSocketOfContent(nsIUDPSocket* aSocket, nsIPrincipal* aPrincipal, int64_t aContext) {
  if (!aPrincipal) {
    // It fails only on a socket already bound, and this one is not.
    (void)aSocket->SetStealthPcContext(aContext);
  }
}

// Call before InitWithAddress (UDPSocketParent): the socket is a PeerConnection's, of the context aContext (-1: none named).
NS_IMETHODIMP nsUDPSocket::SetStealthPcContext(int64_t aContext) {
  NS_ENSURE_TRUE(mFD == nullptr, NS_ERROR_ALREADY_INITIALIZED);
  mStealthPcContext = Some(aContext);
  return NS_OK;
}

// A SOCKS5 proxy: "socks" is SOCKS5 in Firefox's PAC and proxy-service strings, "socks5" is the same said out loud. Whether it carries
// UDP is another question (the flag CARRIES_COHERENT_UDP); this is only the type.
bool StealthIsSocks5(nsProxyInfo* aProxyInfo) {
  return aProxyInfo->Type() == kProxyType_SOCKS || aProxyInfo->Type() == kProxyType_SOCKS5;
}

// The SOCKS5 proxy the datagrams of this socket go by (UDP ASSOCIATE), as the connection that owns it learned it: the SOCKS5 UDP layer
// is put on the socket when it is opened (nsSOCKSUDPIOLayer.h, StealthSocksUdpLayerOn). Call before InitWithAddress. A proxy that is
// not SOCKS5 is ignored by the layer. No proxy: the socket is a plain one.
NS_IMETHODIMP nsUDPSocket::SetSocksProxy(nsIProxyInfo* aProxyInfo) {
  NS_ENSURE_TRUE(mFD == nullptr, NS_ERROR_ALREADY_INITIALIZED);
  mSocksProxy = aProxyInfo;
  return NS_OK;
}

}  // namespace mozilla::net

namespace mozilla::dom {

// The content process names the browser context of the PeerConnection socket it is about to bind (UDPSocketChild::Bind).
mozilla::ipc::IPCResult UDPSocketParent::RecvStealthContext(const uint32_t& aContext) {
  mStealthContext = aContext;
  return IPC_OK();
}

}  // namespace mozilla::dom
