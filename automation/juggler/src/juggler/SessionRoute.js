/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/**
 * The session's road out, as one module that two PROCESSES load.
 *
 * The browser loads it for its channel filter (NetworkObserver.js), which sends
 * every request of the session through the proxy that `Browser.setBrowserProxy`
 * or `BrowserContext.setProxy` declared. The pingsender background task loads
 * it too: at exit the browser starts `firefox --backgroundtask pingsender` to
 * deliver the shutdown pings, and that process has to leave by the same road
 * (B266). It used to be `pingsender[.exe]`, a separate executable that took its
 * road from the HOST - WinINet's system settings on Windows, libcurl's
 * environment on Linux - and so sent the ping from the machine's own address
 * while the session was behind a proxy. WinINet cannot even express a SOCKS5
 * proxy or SOCKS credentials, so no amount of arguments could have fixed it
 * there.
 *
 * So what turns a proxy record into a road lives here, once, and both
 * processes read the same lines: there is no second translation in the
 * background task that could drift from the browser's.
 */

/**
 * The proxy types whose credentials belong INSIDE the nsIProxyInfo.
 *
 * ⛔ THIS IS NOT A STYLE CHOICE, IT IS WHAT GECKO IMPLEMENTS, and reading it as
 * one is what took HTTP proxies out for seven releases.
 * `nsProtocolProxyService::NewProxyInfoWithAuth`
 * (netwerk/base/nsProtocolProxyService.cpp) refuses outright:
 *
 *     // We have only implemented username/password for SOCKS proxies.
 *     if ((!aUsername.IsEmpty() || !aPassword.IsEmpty()) &&
 *         !aType.LowerCaseEqualsASCII(kProxyType_SOCKS) &&
 *         !aType.LowerCaseEqualsASCII(kProxyType_SOCKS4)) {
 *       return NS_ERROR_NOT_IMPLEMENTED;
 *     }
 *
 * The two families are not two spellings of one idea. SOCKS authenticates
 * inside its own handshake (RFC 1929), so the credentials have to travel with
 * the endpoint and there is nowhere else to put them. HTTP authenticates with a
 * 407 challenge (RFC 7235), which arrives on the channel and is answered by
 * `promptAuth` in NetworkObserver.js, where the AUTH_PROXY branch reads these
 * same credentials back out of the registry
 * (TargetRegistry.js). So handing HTTP credentials to
 * the endpoint is not merely unsupported: it is the wrong mechanism, and the
 * right one was already wired and already working.
 *
 * One request has no such channel: the DoH request. TRRServiceChannel has no
 * auth provider, so its 407 would never be answered; it sends the
 * Proxy-Authorization of the nsIProxyInfo up front instead. So an HTTP proxy
 * with credentials also carries that header (see proxyAuthorizationHeaderFor).
 */
const PROXY_TYPES_THAT_CARRY_THEIR_OWN_CREDENTIALS = new Set(['socks', 'socks4']);

const UINT32_MAX = Math.pow(2, 32) - 1;

// The nsIProxyInfo of each record, built once (see newProxyInfoFor).
const proxyInfoOfRecord = new WeakMap();
// The one of a SOCKS record that leaves the name to the proxy, built once as well (see newProxyInfoForTheName).
const proxyInfoWithTheNameOfRecord = new WeakMap();

/**
 * ONE expression of how a stored proxy record becomes an nsIProxyInfo.
 *
 * It is a function rather than a line inside the channel filter because two
 * callers need the same answer and only one of them used to ask. The filter
 * built the proxy info per channel; nothing built it when the proxy was SET. A
 * proxy this engine cannot express therefore reached the filter, threw there,
 * and the filter fell on to hand necko the DEFAULT proxy info, which is DIRECT.
 * The page then left over the host's own address, with no error raised
 * anywhere, which is the precise opposite of what asking for a proxy means.
 *
 * Throwing is the point of it. `setBrowserProxy` and `BrowserContext.setProxy`
 * call this while the command is still on the wire, so a proxy that cannot be
 * expressed refuses the command that asked for it instead of turning into a
 * silent leak one navigation later.
 */
export function newProxyInfoFor(proxy) {
  // Built once, when the proxy is SET (that call throws for a record that cannot
  // be expressed). The channel filter asks again for every request and gets the
  // same object: a filter that threw would end the request DIRECT, because
  // necko skips a filter that throws, and no request of a session behind a
  // proxy may take that road.
  let info = proxyInfoOfRecord.get(proxy);
  if (!info) {
    info = buildProxyInfo(proxy);
    proxyInfoOfRecord.set(proxy, info);
  }
  return info;
}

/**
 * The proxy types whose proxy can be handed a NAME to resolve: SOCKS5 (the address type of the request is a domain) and SOCKS4a. For
 * an http or https proxy the engine tunnels by the name itself (the CONNECT names the host), so nothing is asked of the proxy info.
 */
export function proxyLeavesNamesToTheExit(proxy) {
  return !!proxy && PROXY_TYPES_THAT_CARRY_THEIR_OWN_CREDENTIALS.has(proxy.type);
}

/**
 * The proxy info for the ONE request whose name must be resolved by the exit: the request for the DoH server of a context whose exit
 * has no IPv4. It is the proxy info of newProxyInfoFor with TRANSPARENT_PROXY_RESOLVES_HOST more (same endpoint, credentials, UDP
 * flag and failover), so that necko (DnsAndConnectSocket, nsSocketTransport) gives the name to the proxy and does not resolve it to
 * the IPv4 literal the exit refuses. Built once per record, like the other. A record that is not SOCKS gets the other one.
 */
export function newProxyInfoForTheName(proxy) {
  if (!proxyLeavesNamesToTheExit(proxy))
    return newProxyInfoFor(proxy);
  let info = proxyInfoWithTheNameOfRecord.get(proxy);
  if (!info) {
    info = buildProxyInfo(proxy, Ci.nsIProxyInfo.TRANSPARENT_PROXY_RESOLVES_HOST);
    proxyInfoWithTheNameOfRecord.set(proxy, info);
  }
  return info;
}

// The preemptive Proxy-Authorization of an http/https proxy with credentials:
// Basic over the UTF-8 bytes of user:pass. Empty for SOCKS (its credentials
// travel in the handshake) and for a proxy with no credentials.
function proxyAuthorizationHeaderFor(proxy) {
  if (PROXY_TYPES_THAT_CARRY_THEIR_OWN_CREDENTIALS.has(proxy.type))
    return '';
  if (!proxy.username && !proxy.password)
    return '';
  const bytes = new TextEncoder().encode((proxy.username || '') + ':' + (proxy.password || ''));
  return 'Basic ' + btoa(String.fromCharCode(...bytes));
}

// The connection isolation key of an http/https proxy with credentials: the
// SHA-256 of user NUL pass, in hex. The connection hash key of a tunnel has the
// proxy's host and port but not the Proxy-Authorization header, so without this
// two contexts behind one endpoint with two credentials would share a tunnel
// (and one's DoH names would leave under the other's credentials). The digest
// only: the credentials never reach the key, a log or a return value.
function connectionIsolationKeyFor(proxy) {
  if (PROXY_TYPES_THAT_CARRY_THEIR_OWN_CREDENTIALS.has(proxy.type))
    return '';
  if (!proxy.username && !proxy.password)
    return '';
  const bytes = new TextEncoder().encode((proxy.username || '') + '\0' + (proxy.password || ''));
  const hasher = Cc['@mozilla.org/security/hash;1'].createInstance(Ci.nsICryptoHash);
  hasher.init(Ci.nsICryptoHash.SHA256);
  hasher.update(bytes, bytes.length);
  return Array.from(hasher.finish(false), c => c.charCodeAt(0).toString(16).padStart(2, '0')).join('');
}

// The one flag the session sets: a SOCKS5 proxy whose road says the UDP of its exit is the one of its TCP (`exit.udp` is `whole`)
// carries the UDP of a PeerConnection and of HTTP/3 (the engine reads it, PcUdpProxy). `none` is no flag, and the engine treats
// the proxy as a router that drops UDP, never as a way out around it.
function udpFlagFor(proxy) {
  return proxy.type === 'socks' && proxy.road.exit.udp === 'whole' ? Ci.nsIProxyInfo.CARRIES_COHERENT_UDP : 0;
}

// An http or https proxy of the session gets a tunnel for every request, a plain-text http:// one too (ALWAYS_TUNNEL_VIA_PROXY, which
// necko turns into RESOLVE_ALWAYS_TUNNEL and the connection info into a CONNECT). The browser resolves the name itself (DoH) and asks the
// proxy for a tunnel to the address it chose, as it connects to the exit of a direct user; the site sees the bytes of the browser and not
// the absolute-URI GET of a proxy that resolves the name itself. A proxy that refuses the CONNECT to port 80 ends the request with the
// proxy's error, and nothing falls back to the absolute-URI GET. SOCKS tunnels by nature and takes no flag.
function tunnelFlagFor(proxy) {
  return proxy.type === 'http' || proxy.type === 'https' ? Ci.nsIProxyInfo.ALWAYS_TUNNEL_VIA_PROXY : 0;
}

// `extraFlags` is 0 for every request but the one newProxyInfoForTheName answers.
function buildProxyInfo(proxy, extraFlags = 0) {
  const carriesOwnCredentials = PROXY_TYPES_THAT_CARRY_THEIR_OWN_CREDENTIALS.has(proxy.type);
  const protocolProxyService = Cc['@mozilla.org/network/protocol-proxy-service;1'].getService();
  return protocolProxyService.newProxyInfoWithAuth(
      proxy.type,
      proxy.host,
      proxy.port,
      carriesOwnCredentials ? (proxy.username || '') : '',
      carriesOwnCredentials ? (proxy.password || '') : '',
      proxyAuthorizationHeaderFor(proxy), /* aProxyAuthorizationHeader */
      connectionIsolationKeyFor(proxy), /* aConnectionIsolationKey */
      udpFlagFor(proxy) | tunnelFlagFor(proxy) | extraFlags, /* aFlags: the browser resolves names itself (DoH) and connects to the IP; the UDP flag of a SOCKS5, the tunnel flag of an http/https proxy */
      UINT32_MAX, /* aFailoverTimeout */
      null, /* failover proxy */
  );
}

/**
 * Whether `road` is a road the engine accepts, and the throw that refuses the command that brought it when it is not: the same
 * rule as the reader of the roads pref (StealthRoadFrom, netwerk/base/StealthRoute.h), so the pref never carries an entry that
 * reader calls malformed. A road has at least one family (`exit.v4` or `exit.v6`); a road of a proxy (`proxied`) has a form that
 * reaches the exit, a name or an address `accepted`. The forms of the direct line count for nothing.
 */
function assertRoad(road, proxied) {
  if (!road || !road.forms || !road.exit)
    throw new Error('the road is missing');
  if (!road.exit.v4 && !road.exit.v6)
    throw new Error('a road with no family: the exit has neither IPv4 nor IPv6');
  if (proxied && road.forms.name !== 'accepted' && road.forms.address !== 'accepted')
    throw new Error('a road of a proxy with neither a name nor an address accepted: the proxy has no way to reach the exit');
}

/**
 * The ONE place where a road becomes what the engine runs on. From the road of a record it takes both the proxy info (the flags
 * of newProxyInfoFor come from `proxy.road`) and the roads pref (TrrPrefs.js, from the same `proxy.road`), so the two never say
 * different things.
 *
 * `browserProxy` is the proxy record of the browser or null, and `browserRoad` its road (the direct line when there is no proxy;
 * null before the first command has decided it). `contexts` is every context with a proxy of its own, live or ended, as
 * {userContextId, proxy}. A road that is refused (assertRoad), or a proxy that cannot be expressed, throws before any pref is
 * written; a pref that cannot be written throws with the prefs back as they were. The caller then restores what it stored.
 */
export function deriveRoad(browserProxy, browserRoad, contexts, prefs = Services.prefs) {
  // Loaded here and not on top: the pingsender background task loads this module and never derives a road.
  const { syncTrrPrefs } = ChromeUtils.importESModule('resource://gre/modules/juggler/TrrPrefs.js');
  if (browserRoad)
    assertRoad(browserRoad, !!browserProxy);
  if (browserProxy)
    newProxyInfoFor(browserProxy);
  const own = [...contexts].filter(context => context && context.proxy);
  for (const { proxy } of own) {
    assertRoad(proxy.road, true);
    newProxyInfoFor(proxy);
  }
  syncTrrPrefs(browserProxy, browserRoad, own, prefs);
}

/**
 * The record that applies to a request for `host`: `record` itself, or null
 * when one of its `bypass` suffixes matches and the request takes the default
 * road. The one place the bypass rule is written; the browser's filter and the
 * pingsender background task both ask it.
 */
export function proxyForHost(record, host) {
  if (!record || record.bypass.some(domainSuffix => host.endsWith(domainSuffix)))
    return null;
  return record;
}

/**
 * The callbacks that answer an HTTP proxy's 407 for a request that has no
 * page: the pingsender background task.
 *
 * In the browser the same answer comes from `promptAuth` in NetworkObserver.js,
 * which needs the page's network to exist. A ping has no page, so it gets this:
 * the record's credentials for a PROXY challenge, and nothing for anything
 * else. A SOCKS proxy never asks, because its credentials travel inside the
 * nsIProxyInfo (see above). A challenge that already failed once is refused
 * rather than retried with the same words.
 */
export function proxyAuthCallbacks(proxy) {
  const prompt = {
    QueryInterface: ChromeUtils.generateQI([Ci.nsIInterfaceRequestor, Ci.nsIAuthPrompt2]),
    getInterface(iid) {
      if (iid.equals(Ci.nsIAuthPrompt2))
        return prompt;
      throw Components.Exception('', Cr.NS_ERROR_NO_INTERFACE);
    },
    promptAuth(channel, level, authInfo) {
      if (!(authInfo.flags & Ci.nsIAuthInformation.AUTH_PROXY))
        return false;
      if (authInfo.flags & Ci.nsIAuthInformation.PREVIOUS_FAILED)
        return false;
      if (!proxy.username)
        return false;
      authInfo.username = proxy.username;
      authInfo.password = proxy.password || '';
      return true;
    },
    asyncPromptAuth(channel, callback, context, level, authInfo) {
      let cancelled = false;
      Promise.resolve().then(() => {
        if (cancelled)
          return;
        if (prompt.promptAuth(channel, level, authInfo))
          callback.onAuthAvailable(context, authInfo);
        else
          callback.onAuthCancelled(context, true);
      });
      return {
        QueryInterface: ChromeUtils.generateQI([Ci.nsICancelable]),
        cancel: () => {
          cancelled = true;
          callback.onAuthCancelled(context, false);
        },
      };
    },
  };
  return prompt;
}
