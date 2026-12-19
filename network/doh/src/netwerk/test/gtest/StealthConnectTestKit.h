/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/doh)
//
// What the gtests of the connect target share: the Kit that holds the proxy infos and the connection infos a test makes, and the guard of
// a string pref. They were in the anonymous namespace of TestStealthConnectTarget.cpp; the tests of the route of a connection
// (TestStealthRouteOfAConnection.cpp) use them too.

#ifndef STEALTH_CONNECT_TEST_KIT_H_
#define STEALTH_CONNECT_TEST_KIT_H_

#include "gtest/gtest.h"

#include "mozilla/OriginAttributes.h"
#include "mozilla/Preferences.h"
#include "nsComponentManagerUtils.h"
#include "nsHttpConnectionInfo.h"
#include "nsIProtocolProxyService.h"
#include "nsNetCID.h"
#include "nsProxyInfo.h"
#include "nsServiceManagerUtils.h"
#include "nsString.h"
#include "nsTArray.h"

namespace stealth_connect_test {

using namespace mozilla;
using namespace mozilla::net;

// Holds what a test makes for as long as the test runs, so that the functions are given plain pointers.
struct Kit {
  nsTArray<RefPtr<nsProxyInfo>> mProxies;
  nsTArray<RefPtr<nsHttpConnectionInfo>> mConnections;

  // aFlags are the flags of the proxy info (nsIProxyInfo::TRANSPARENT_PROXY_RESOLVES_HOST, for one), 0 as the proxy of a session has them.
  nsProxyInfo* Proxy(const char* aType, const char* aHost = "gw.test", uint32_t aFlags = 0) {
    nsCOMPtr<nsIProtocolProxyService> ps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
    if (!ps) {
      return nullptr;
    }
    nsCOMPtr<nsIProxyInfo> info;
    nsresult rv = ps->NewProxyInfoWithAuth(nsDependentCString(aType), nsDependentCString(aHost), 8080, ""_ns, ""_ns, ""_ns, ""_ns, aFlags,
                                           UINT32_MAX, nullptr, getter_AddRefs(info));
    if (NS_FAILED(rv) || !info) {
      return nullptr;
    }
    mProxies.AppendElement(static_cast<nsProxyInfo*>(info.get()));
    return mProxies.LastElement();
  }

  // A MASQUE (HTTP/3) proxy, the type only NewMASQUEProxyInfo makes.
  nsProxyInfo* Masque() {
    nsCOMPtr<nsIProtocolProxyService> ps = do_GetService(NS_PROTOCOLPROXYSERVICE_CONTRACTID);
    if (!ps) {
      return nullptr;
    }
    nsCOMPtr<nsIProxyInfo> info;
    nsresult rv = ps->NewMASQUEProxyInfo("gw.test"_ns, 8443, "https://gw.test:8443/.well-known/masque/udp/{target_host}/{target_port}/"_ns,
                                         ""_ns, ""_ns, 0, UINT32_MAX, nullptr, getter_AddRefs(info));
    if (NS_FAILED(rv) || !info) {
      return nullptr;
    }
    mProxies.AppendElement(static_cast<nsProxyInfo*>(info.get()));
    return mProxies.LastElement();
  }

  // A connection to aOrigin of the user context aUserContextId: https:// (a tunnel through an HTTP or HTTPS proxy) by default; aTls
  // false: http:// on port 80 (the absolute URI, no tunnel).
  nsHttpConnectionInfo* ConnInContext(nsProxyInfo* aProxy, const char* aOrigin, uint32_t aUserContextId, bool aTls = true) {
    OriginAttributes attributes;
    attributes.mUserContextId = aUserContextId;
    mConnections.AppendElement(
        new nsHttpConnectionInfo(nsDependentCString(aOrigin), aTls ? 443 : 80, ""_ns, ""_ns, aProxy, attributes, aTls, false));
    return mConnections.LastElement();
  }

  // The connection info the DoH service channel has: a tunnel (https://) of the user context aUserContextId through aProxy, flagged as the one of
  // the TRR service (nsHttpConnectionInfo::GetIsTrrServiceChannel). The destination of a connection is read from that flag, not from its name.
  nsHttpConnectionInfo* TrrServerInContext(nsProxyInfo* aProxy, const char* aOrigin, uint32_t aUserContextId) {
    nsHttpConnectionInfo* plain = ConnInContext(aProxy, aOrigin, aUserContextId);
    RefPtr<nsHttpConnectionInfo> trr = plain->Mutate().SetIsTrrServiceChannel(true).Finalize();
    mConnections.AppendElement(trr);
    return mConnections.LastElement();
  }

  // A copy of aProxy whose resolve flags ask for a tunnel whatever the scheme (RESOLVE_ALWAYS_TUNNEL), as the proxy service gives them.
  nsProxyInfo* TunnelProxy(nsProxyInfo* aProxy) {
    if (!aProxy) {
      return nullptr;
    }
    RefPtr<nsProxyInfo> clone = aProxy->CloneProxyInfoWithNewResolveFlags(nsIProtocolProxyService::RESOLVE_ALWAYS_TUNNEL);
    if (!clone) {
      return nullptr;
    }
    mProxies.AppendElement(clone);
    return mProxies.LastElement();
  }

  // aTls: https:// (a tunnel through an HTTP or HTTPS proxy); false: http:// (the absolute URI, no tunnel).
  nsHttpConnectionInfo* Conn(nsProxyInfo* aProxy, const char* aOrigin, bool aTls = true) {
    mConnections.AppendElement(new nsHttpConnectionInfo(nsDependentCString(aOrigin), aTls ? 443 : 80, ""_ns, ""_ns, aProxy,
                                                        OriginAttributes(), aTls, false));
    return mConnections.LastElement();
  }
};

// A pref set for the length of a test and given back to what it was.
class PrefGuard {
 public:
  PrefGuard(const char* aName, const nsCString& aValue) : mName(aName) {
    mHad = NS_SUCCEEDED(Preferences::GetCString(aName, mOld));
    EXPECT_EQ(Preferences::SetCString(aName, aValue), NS_OK);
  }
  ~PrefGuard() {
    if (mHad) {
      Preferences::SetCString(mName, mOld);
    } else {
      Preferences::ClearUser(mName);
    }
  }

 private:
  const char* mName;
  bool mHad = false;
  nsCString mOld;
};

}  // namespace stealth_connect_test

#endif  // STEALTH_CONNECT_TEST_KIT_H_
