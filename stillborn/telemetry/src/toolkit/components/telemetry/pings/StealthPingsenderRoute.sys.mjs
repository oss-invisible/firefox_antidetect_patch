/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

import {
  PINGSENDER_ROUTE_ENV,
  useCallbacksFrom,
} from "resource://gre/modules/StealthPingsender.sys.mjs";

const { newProxyInfoFor, proxyAuthCallbacks, proxyForHost, proxyInfoForChannel } =
  ChromeUtils.importESModule("resource://gre/modules/juggler/SessionRoute.js");

// Mozilla's own variable (nsIOService.cpp): set, a parent process starts no
// socket process. The task's first request initialises nsHttpHandler, which
// launches one (nsHttpHandler.cpp, `LaunchSocketProcess`), though the task's
// HTTP stays in the task itself. On Linux that child has a file-system broker,
// and a broker thread that ends while the task exits crashes it: the task runs
// its static destructors on exit. Set here, in the task's own environment, so
// the browser keeps its socket process.
const NO_SOCKET_PROCESS_ENV = "MOZ_DISABLE_SOCKET_PROCESS";

// The proxy record taken by takeSessionRoute(), read by pingAuthFor(). One
// task process takes the road exactly once (the environment variable is
// emptied on the first call, so a second call throws), so this is set at most
// once. Null means the default road.
let sessionProxy = null;

/**
 * Take the road of the session that started this task, and return its proxy
 * record (or null for the default road).
 *
 * The browser hands it over in `PINGSENDER_ROUTE_ENV` (StealthPingsender.sys.mjs):
 * its prefs.js, read here so this empty profile carries the session's network
 * prefs, and the proxy record that governed the session's own requests, which
 * a channel filter applies here with the very functions the browser's filter
 * uses (SessionRoute.js). B266.
 *
 * ⛔ IT REFUSES WHEN THE ROAD IS MISSING, it does not fall back. Without it the
 * ping would leave by this profile's defaults, which is the host's road: the
 * exact leak this task replaced `pingsender[.exe]` to close.
 *
 * The two proxy infos of the record are built here, once, before the filter exists: a
 * record the engine cannot answer for refuses the task (a filter that threw per
 * channel would be skipped by necko and the ping would leave DIRECT).
 */
export function takeSessionRoute() {
  Services.env.set(NO_SOCKET_PROCESS_ENV, "1");
  const raw = Services.env.get(PINGSENDER_ROUTE_ENV);
  if (!raw) {
    throw new Error(
      `pingsender: ${PINGSENDER_ROUTE_ENV} is not set, so the session's road is unknown; not sending`
    );
  }
  // Read once, then out of the environment: the processes this task starts
  // (a content process) have no use for a proxy password.
  Services.env.set(PINGSENDER_ROUTE_ENV, "");
  const { proxy, prefs } = JSON.parse(raw);

  const prefsFile = Cc["@mozilla.org/file/local;1"].createInstance(Ci.nsIFile);
  prefsFile.initWithPath(prefs);
  Services.prefs.readUserPrefsFromFile(prefsFile);

  // Both proxy infos of the record (the one of a page, the one of the DoH service channel) are built before the filter is registered,
  // so that a throw refuses the task; the filter only asks for them (proxyInfoForChannel), the rule the browser's filter uses.
  if (proxy) {
    newProxyInfoFor(proxy);
    newProxyInfoFor(proxy, true);
  }

  Cc["@mozilla.org/network/protocol-proxy-service;1"]
    .getService(Ci.nsIProtocolProxyService)
    .registerChannelFilter(
      {
        QueryInterface: ChromeUtils.generateQI([
          Ci.nsIProtocolProxyChannelFilter,
        ]),
        applyFilter(channel, defaultProxyInfo, callback) {
          callback.onProxyFilterResult(
            proxyForHost(proxy, channel.URI.host)
              ? proxyInfoForChannel(proxy, channel)
              : defaultProxyInfo
          );
        },
      },
      0
    );
  sessionProxy = proxy;
  // From here a ping of this task carries the callbacks of its host's road:
  // sendStandalonePing asks for them (attachRoute) between open() and send.
  useCallbacksFrom(pingAuthFor);
  return proxy;
}

/**
 * The notification callbacks that answer an HTTP proxy's 407 for a ping sent
 * to `hostname`, or null when the ping takes the default road (no proxy, or
 * the host matches the record's bypass list). What sendStandalonePing attaches
 * to the channel of a ping (StealthPingsender.attachRoute).
 */
export function pingAuthFor(hostname) {
  const record = proxyForHost(sessionProxy, hostname);
  return record ? proxyAuthCallbacks(record) : null;
}
