# automation/network-interception

Category: juggler
Prefs: none read directly
Test: wrapper:tests/test_service_worker_controller_e2e.py::test_a_request_its_service_worker_lets_through_reaches_the_route (a request the worker lets through reaches the route; also test_a_reloaded_page_is_controlled_by_its_service_worker, the path with mServiceWorkerResetBypass=false); wrapper `tests/test_service_worker.py`; node `juggler/tests/held_requests_end_with_their_request.test.mjs`

## What it does

The automation driver (Juggler) intercepts the requests it is told to. A request a service worker could answer is offered to the worker first: the driver calls `interceptAfterServiceWorkerResets()` to be called again if the worker lets the request through, and finally resumes it with `resetInterceptionWithURI(uri)`. The two methods are declared in `nsIInterceptedChannel`, the state (`mInterceptAfterServiceWorkerResets`, `mServiceWorkerResetBypass`) lives in `InterceptedHttpChannel`, and the logic is in `netwerk/protocol/http/StealthInterception.cpp`: `StealthOwnsInterception` and `StealthInterceptAgain` (called by one line in Mozilla's `ResetInterception`) are ours, and the two methods are defined there.

## Hooks in Mozilla files

- `netwerk/base/nsINetworkInterceptController.idl` (members, kept apart, one hook per line): `void resetInterceptionWithURI(in nsIURI aURI);` after `resetInterception`, and `void interceptAfterServiceWorkerResets();` after `synthesizeStatus`. Declarations only; the implementations are in `StealthInterception.cpp`. The order of the slots of the interface changes only inside one build.
- `netwerk/protocol/http/InterceptedHttpChannel.cpp` (anchor, one line): in Mozilla's `ResetInterception`, directly after the `INTERCEPTED_LOG` line, `if (StealthOwnsInterception()) return StealthInterceptAgain(aBypass);`. `StealthOwnsInterception` (ours, `StealthInterception.cpp`) tells whether the driver asked to be called again; `StealthInterceptAgain` spends the flag, keeps the bypass in `mServiceWorkerResetBypass` and gives the channel back to the interceptors (`ChannelIntercepted`), or returns `NS_ERROR_DOM_INVALID_STATE_ERR` with no controller. Mozilla's signature and body are untouched (0 Mozilla lines rewritten), and Mozilla's debug line is printed on both roads.
- `netwerk/protocol/http/InterceptedHttpChannel.h` (members, four lines kept apart): `bool StealthOwnsInterception();` and `nsresult StealthInterceptAgain(bool aBypass);` after the `friend`, `bool mServiceWorkerResetBypass{true};` after `mStatusHost`, `bool mInterceptAfterServiceWorkerResets{false};` after `mInterceptionReset`.

The two interface methods:

- `resetInterceptionWithURI(in nsIURI aURI)`: as `resetInterception`, but updates the URI.
- `interceptAfterServiceWorkerResets()`: after `resetInterception` is called, this request is intercepted again.

## Test

`test_a_request_its_service_worker_lets_through_reaches_the_route` fails without
the line in `ResetInterception`: the request the worker does not answer goes to
the network and the route handler never sees it. Without the declarations or
the `moz.build` line the file does not compile or link.
