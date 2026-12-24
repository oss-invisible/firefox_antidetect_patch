# network/proxy

Category: other
Prefs: network.proxy.type (Mozilla's own pref; its default is 0 here)
Test: netwerk/test/unit/test_stealth_system_proxy_is_off.js (xpcshell)

## What it does

The engine does not read the host's proxy settings. Mozilla's default of `network.proxy.type` is 5 (system): the proxy service then
creates the system settings object (on Windows, the WinINet Internet Settings key and its change watcher) and asks it for every
channel, even when Juggler gives the proxy. The default here is 0 (direct): the object is never created, and a lookup answers no
proxy before any host read. Juggler's channel filter is not touched. A profile or `extra_prefs` can still set another type.

## Hooks in Mozilla files

- `modules/libpref/init/StaticPrefList.yaml`, the value line of `network.proxy.type` (`value: 0  # STEALTH-HOOK(network/proxy)`):
  the default is born there. The file has one owner, fingerprint/webgpu/adapter-declaration, so its hunk is carried by that folder.

## Red without the hook

`test_stealth_system_proxy_is_off.js` puts a counting object in place of the system proxy settings and resolves a channel. With
Mozilla's default the service creates that object.
