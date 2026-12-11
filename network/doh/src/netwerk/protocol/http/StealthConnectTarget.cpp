/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(network/doh): see StealthConnectTarget.h.

#include "StealthConnectTarget.h"

#include <utility>

#include "Http2StreamTunnel.h"
#include "TRRService.h"
#include "mozilla/Components.h"
#include "mozilla/RefPtr.h"
#include "mozilla/net/DNS.h"
#include "nsAHttpTransaction.h"
#include "nsCOMPtr.h"
#include "nsHttp.h"
#include "nsHttpConnectionInfo.h"
#include "nsHttpConnectionMgr.h"
#include "nsHttpTransaction.h"
#include "SpeculativeTransaction.h"
#include "nsICancelable.h"
#include "nsIDNSListener.h"
#include "nsIDNSRecord.h"
#include "nsIDNSService.h"
#include "nsThreadUtils.h"

namespace mozilla::net {

bool StealthConnectIsLiteral(const nsACString& aHost) {
  NetAddr addr;
  return !aHost.IsEmpty() && NS_SUCCEEDED(addr.InitFromString(aHost));
}

bool StealthConnectNeedsTarget(nsHttpConnectionInfo* aCi) {
  return aCi && aCi->UsingHttpProxy() && aCi->UsingConnect() && !aCi->IsWildCard() && !aCi->IsHttp3() &&
         !StealthConnectIsLiteral(aCi->GetOrigin());
}

nsIDNSService::DNSFlags StealthConnectDnsFlags(uint32_t aCaps, bool aIPv4Disabled, bool aIPv6Disabled) {
  nsIDNSService::DNSFlags flags = nsIDNSService::RESOLVE_DEFAULT_FLAGS;
  if (aCaps & NS_HTTP_REFRESH_DNS) {
    flags = nsIDNSService::RESOLVE_BYPASS_CACHE;
  }
  if ((aCaps & NS_HTTP_DISABLE_IPV4) || aIPv4Disabled) {
    flags |= nsIDNSService::RESOLVE_DISABLE_IPV4;
  } else if ((aCaps & NS_HTTP_DISABLE_IPV6) || aIPv6Disabled) {
    flags |= nsIDNSService::RESOLVE_DISABLE_IPV6;
  }
  flags |= nsIDNSService::GetFlagsFromTRRMode(NS_HTTP_TRR_MODE_FROM_FLAGS(aCaps));
  flags |= nsIDNSService::RESOLVE_IGNORE_SOCKS_DNS;
  return flags;
}

nsCString StealthConnectAuthorityHost(const nsACString& aHost) {
  nsCString result;
  if (aHost.FindChar(':') == kNotFound || aHost.First() == '[') {
    result.Assign(aHost);
    return result;
  }
  const int32_t zone = aHost.FindChar('%');
  result.Assign('[');
  result.Append(Substring(aHost, 0, zone == kNotFound ? aHost.Length() : static_cast<uint32_t>(zone)));
  result.Append(']');
  return result;
}

nsCString StealthConnectTrrLiteral(bool aFound, const nsACString& aBootstrap) {
  // The pref is the address of the server: anything that is not one is no address, and the CONNECT names the server.
  return aFound && StealthConnectIsLiteral(aBootstrap) ? nsCString(aBootstrap) : nsCString();
}

void StealthConnectSettle(nsHttpConnectionInfo* aCi, const nsACString& aLiteral) {
  StealthConnectLiteral& target = aCi->StealthConnectLiteralOf();
  target.mHost = aLiteral;
  target.mState = StealthConnectState::kDone;
}

bool StealthConnectSettleTrrServer(nsHttpConnectionInfo* aCi) {
  nsAutoCString bootstrap;
  TRRService* service = TRRService::Get();
  const bool found = service && service->MaybeBootstrap(aCi->GetOrigin(), bootstrap);
  StealthConnectSettle(aCi, StealthConnectTrrLiteral(found, bootstrap));
  return !aCi->StealthConnectLiteralOf().mHost.IsEmpty();
}

namespace {

// The listener of one lookup of the origin. It lives while the DNS service holds it; its answer goes into the connection info and
// then to the function the caller gave.
class StealthConnectLookup final : public nsIDNSListener {
 public:
  NS_DECL_THREADSAFE_ISUPPORTS
  NS_DECL_NSIDNSLISTENER

  StealthConnectLookup(nsHttpConnectionInfo* aCi, std::function<void(nsresult)>&& aDone)
      : mCi(aCi), mDone(std::move(aDone)) {}

  nsresult Start(uint32_t aCaps) {
    nsresult rv;
    nsCOMPtr<nsIDNSService> dns = mozilla::components::DNS::Service(&rv);
    NS_ENSURE_SUCCESS(rv, rv);
    StealthConnectLiteral& target = mCi->StealthConnectLiteralOf();
    target.mState = StealthConnectState::kResolving;
    rv = dns->AsyncResolveNative(mCi->GetOrigin(), nsIDNSService::RESOLVE_TYPE_DEFAULT,
                                 StealthConnectDnsFlags(aCaps, mCi->GetIPv4Disabled(), mCi->GetIPv6Disabled()), nullptr,
                                 this, GetCurrentSerialEventTarget(), mCi->GetOriginAttributes(), getter_AddRefs(mRequest));
    if (NS_FAILED(rv)) {
      mRequest = nullptr;
      target.mState = StealthConnectState::kNone;
    }
    return rv;
  }

 private:
  ~StealthConnectLookup() = default;

  RefPtr<nsHttpConnectionInfo> mCi;
  std::function<void(nsresult)> mDone;
  nsCOMPtr<nsICancelable> mRequest;
};

NS_IMPL_ISUPPORTS(StealthConnectLookup, nsIDNSListener)

NS_IMETHODIMP
StealthConnectLookup::OnLookupComplete(nsICancelable* aRequest, nsIDNSRecord* aRec, nsresult aStatus) {
  RefPtr<StealthConnectLookup> keepAlive(this);
  mRequest = nullptr;

  nsresult rv = aStatus;
  nsAutoCString host;
  if (NS_SUCCEEDED(rv)) {
    nsCOMPtr<nsIDNSAddrRecord> addrRecord = do_QueryInterface(aRec);
    rv = addrRecord ? addrRecord->GetNextAddrAsString(host) : NS_ERROR_UNKNOWN_HOST;
  }
  // A record without an address is a name that does not resolve, whatever the service called it.
  if (NS_SUCCEEDED(rv) && !StealthConnectIsLiteral(host)) {
    rv = NS_ERROR_UNKNOWN_HOST;
  }

  StealthConnectLiteral& target = mCi->StealthConnectLiteralOf();
  if (NS_SUCCEEDED(rv)) {
    target.mHost = host;
    target.mState = StealthConnectState::kDone;
  } else {
    target.mHost.Truncate();
    target.mState = StealthConnectState::kNone;
  }

  std::function<void(nsresult)> done = std::move(mDone);
  mDone = nullptr;
  if (done) {
    done(rv);
  }
  return NS_OK;
}

}  // namespace

nsresult StealthConnectResolve(nsHttpConnectionInfo* aCi, uint32_t aCaps, std::function<void(nsresult)>&& aDone) {
  RefPtr<StealthConnectLookup> lookup = new StealthConnectLookup(aCi, std::move(aDone));
  return lookup->Start(aCaps);
}

size_t StealthConnectHold(StealthConnectLiteral& aTarget, ARefBase* aTrans) {
  aTarget.mWaiters.AppendElement(aTrans);
  return aTarget.mWaiters.Length();
}

void StealthConnectFinish(nsHttpConnectionInfo* aCi, nsresult aStatus, const std::function<nsresult(ARefBase*)>& aResume,
                          const std::function<void(ARefBase*, nsresult)>& aClose) {
  // The lists are taken first: a transaction that is resumed may reach the guard again, and none is answered twice.
  nsTArray<RefPtr<ARefBase>> waiters = std::move(aCi->StealthConnectLiteralOf().mWaiters);
  aCi->StealthConnectLiteralOf().mWaiters.Clear();
  nsTArray<std::function<void(nsresult)>> speculative = std::move(aCi->StealthConnectLiteralOf().mSpeculative);
  aCi->StealthConnectLiteralOf().mSpeculative.Clear();
  for (const RefPtr<ARefBase>& waiter : waiters) {
    if (NS_FAILED(aStatus)) {
      aClose(waiter, aStatus);
      continue;
    }
    nsresult rv = aResume(waiter);
    if (NS_FAILED(rv)) {
      aClose(waiter, rv);
    }
  }
  for (const std::function<void(nsresult)>& resume : speculative) {
    resume(aStatus);
  }
}

void StealthConnectCarryLiteral(const nsHttpConnectionInfo* aFrom, nsHttpConnectionInfo* aTo) {
  const StealthConnectLiteral& from = const_cast<nsHttpConnectionInfo*>(aFrom)->StealthConnectLiteralOf();
  if (from.mState == StealthConnectState::kDone) {
    StealthConnectSettle(aTo, from.mHost);
  }
}

// The end of a lookup, for the transactions and the speculative connections that wait on a connection info: a transaction is given to
// the manager again (a cancelled one is dropped at its first lines, nsHttpConnectionMgr.cpp:2029) and closed when the manager cannot
// take it; a lookup that failed closes them all with its error.
static void FinishForManager(nsHttpConnectionMgr* aMgr, nsHttpConnectionInfo* aCi, nsresult aStatus) {
  RefPtr<nsHttpConnectionMgr> mgr(aMgr);
  StealthConnectFinish(
      aCi, aStatus,
      [mgr](ARefBase* aTransaction) { return mgr->ProcessNewTransaction(static_cast<nsHttpTransaction*>(aTransaction)); },
      [](ARefBase* aTransaction, nsresult aError) { static_cast<nsHttpTransaction*>(aTransaction)->Close(aError); });
}

static void StartLookup(nsHttpConnectionMgr* aMgr, nsHttpConnectionInfo* aCi, uint32_t aCaps) {
  RefPtr<nsHttpConnectionMgr> mgr(aMgr);
  RefPtr<nsHttpConnectionInfo> keep(aCi);
  nsresult rv = StealthConnectResolve(aCi, aCaps, [mgr, keep](nsresult aStatus) { FinishForManager(mgr, keep, aStatus); });
  if (NS_FAILED(rv)) {
    FinishForManager(mgr, aCi, rv);
  }
}

bool StealthConnectTargetPending(nsHttpConnectionMgr* aMgr, nsHttpTransaction* aTrans) {
  nsHttpConnectionInfo* ci = aTrans->ConnectionInfo();
  // A cancelled transaction is dropped by the manager itself.
  if (!ci || NS_FAILED(aTrans->Status())) {
    return false;
  }
  StealthConnectLiteral& target = ci->StealthConnectLiteralOf();
  if (target.mState == StealthConnectState::kDone) {
    return false;
  }
  if (target.mState == StealthConnectState::kResolving) {
    // Another transaction on the same connection info: it waits for the same lookup and is given its answer with the first.
    StealthConnectHold(target, aTrans);
    return true;
  }
  if (!StealthConnectNeedsTarget(ci)) {
    return false;
  }
  if (ci->GetIsTrrServiceChannel()) {
    // The DoH server is not resolved by DoH (it would wait for itself): the pref, or its name as before.
    StealthConnectSettleTrrServer(ci);
    return false;
  }

  StealthConnectHold(target, aTrans);
  StartLookup(aMgr, ci, aTrans->Caps());
  return true;
}

bool StealthConnectHoldSpeculation(nsHttpConnectionInfo* aCi, uint32_t aCaps, std::function<void(nsresult)>&& aResume,
                                   const std::function<void(nsresult)>& aOnLookupEnd) {
  if (!StealthConnectNeedsTarget(aCi)) {
    return false;
  }
  StealthConnectLiteral& target = aCi->StealthConnectLiteralOf();
  if (target.mState == StealthConnectState::kDone) {
    return false;
  }
  if (aCi->GetIsTrrServiceChannel()) {
    // The DoH server is not resolved by DoH: its literal is the pref, or nothing, with no lookup.
    StealthConnectSettleTrrServer(aCi);
    return false;
  }
  target.mSpeculative.AppendElement(std::move(aResume));
  if (target.mState == StealthConnectState::kResolving) {
    return true;  // a lookup of the same connection info is on its way: this one is answered with it
  }
  std::function<void(nsresult)> onEnd = aOnLookupEnd;
  nsresult rv = StealthConnectResolve(aCi, aCaps, [onEnd](nsresult aStatus) { onEnd(aStatus); });
  if (NS_FAILED(rv)) {
    onEnd(rv);
  }
  return true;
}

bool StealthConnectSpeculationPending(nsHttpConnectionMgr* aMgr, SpeculativeTransaction* aTrans, bool aFetchHTTPSRR) {
  RefPtr<nsHttpConnectionMgr> mgr(aMgr);
  RefPtr<SpeculativeTransaction> trans(aTrans);
  RefPtr<nsHttpConnectionInfo> ci(aTrans->ConnectionInfo());
  return StealthConnectHoldSpeculation(
      ci, aTrans->Caps(),
      [mgr, trans, aFetchHTTPSRR](nsresult aStatus) {
        // The lookup failed: the speculative connection drops, as one that fails does. Otherwise it is made again, from the top.
        if (NS_SUCCEEDED(aStatus)) {
          mgr->DoSpeculativeConnection(trans, aFetchHTTPSRR);
        }
      },
      [mgr, ci](nsresult aStatus) { FinishForManager(mgr, ci, aStatus); });
}

const char* StealthConnectHostOf(nsHttpConnectionInfo* aCi, const char* aOrigin) {
  if (!aCi) {
    return aOrigin;
  }
  const StealthConnectLiteral& target = aCi->StealthConnectLiteralOf();
  if (target.mState != StealthConnectState::kDone || target.mHost.IsEmpty()) {
    return aOrigin;
  }
  return target.mHost.get();
}

const char* StealthConnectHost(nsAHttpTransaction* aTrans, const char* aOrigin) {
  return StealthConnectHostOf(aTrans->ConnectionInfo(), aOrigin);
}

nsCString StealthConnectAuthorityOf(nsHttpConnectionInfo* aCi, const nsACString& aOrigin) {
  const char* host = StealthConnectHostOf(aCi, nullptr);
  if (!host) {
    return nsCString(aOrigin);
  }
  return StealthConnectAuthorityHost(nsDependentCString(host));
}

nsCString StealthConnectHost(Http2StreamTunnel* aStream, const nsACString& aOrigin) {
  return StealthConnectAuthorityOf(aStream->ConnectionInfo(), aOrigin);
}

}  // namespace mozilla::net
