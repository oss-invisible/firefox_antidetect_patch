# network/load-context

Category: build, spoof
Prefs: none read directly
Test: juggler/tests/a_request_the_browser_makes_for_a_page_carries_the_pages_origin_attributes.test.mjs, juggler/tests/a_request_made_for_a_page_leaves_by_the_road_of_its_context.test.mjs, netwerk/test/gtest/TestStealthContextRequest.cpp

## What it does

A request the browser makes on behalf of a page (report delivery, certificate status, link preview, background thumbnail, related origins list, decoded image) carries the origin attributes, the user agent, the road and the offline state of the context of that page, so that it leaves like the page's own requests and never outside its proxy.

## Hooks in Mozilla files

- `browser/components/genai/LinkPreview.sys.mjs` (_renderPreview, around actor.fetchPageData; the import of StealthPageDataInContext, already-hook): The page data of a link preview is fetched with the origin attributes of the page the link is on.
- `browser/components/genai/content/link-preview-card.mjs` (the card image in render; the import of StealthImageOfPage, already-hook): The image of a link preview card is asked for in the context of the page.
- `dom/base/nsGlobalWindowInner.cpp` (nsGlobalWindowInner::InitWasOffline; the includes, already-hook): A window takes its offline state from the context of its page, not only from the process.
- `dom/ipc/ContentChild.cpp` (the clipboard or decoded image fetch of ContentChild; the include, already-hook): An image the browser fetches for a page is fetched with the page's principal and origin attributes.
- `dom/reporting/ReportDeliver.cpp` (ReportDeliver::AttemptDelivery, where the user agent of a report is set; the include, already-hook): A report carries the user agent of the context of the page that made it.
- `dom/webauthn/WebAuthnRelatedOriginFetcher.sys.mjs` (_fetch, before the XHR is sent, and the request of the manager; the import, already-hook): The request for the related origins list leaves with the context of the page that asked.
- `dom/webauthn/moz.build` (MOZ_SRC_FILES of dom/webauthn, already-hook): Registers StealthRelatedOriginContext.sys.mjs, the context of a related origins request.
- `dom/workers/RuntimeService.cpp` (RuntimeService::UpdateAllWorkerOnlineStatus; the include, already-hook): A worker is told the offline state of its own context.
- `dom/workers/WorkerNavigator.cpp` (WorkerNavigator::GetUserAgent; the include, already-hook): A worker reads the user agent of the context of its page.
- `dom/workers/WorkerPrivate.cpp` (WorkerPrivate, where mOnLine is set; the include, already-hook): navigator.onLine of a worker follows the context of its page.
- `dom/xhr/XMLHttpRequestMainThread.cpp` (XMLHttpRequestMainThread::CreateChannel; the include, already-hook): A request the browser makes for a page carries the origin attributes it was given.
- `netwerk/protocol/http/HttpBaseChannel.cpp` (HttpBaseChannel::Init, the user agent of a load; the include, already-hook): A request of a page declares the user agent of the context of that page.
- `netwerk/protocol/http/moz.build` (EXPORTS.mozilla.net of netwerk/protocol/http, already-hook): Exports StealthContextRequest.h, the context a request made for a page carries.
- `netwerk/protocol/http/nsHttpChannel.cpp` (nsHttpChannel, the offline check of the load; the include, already-hook): A load of an offline context does not reach the network.
- `security/manager/ssl/nsNSSCallbacks.cpp` (OCSPRequest, where the channel is made; the include, already-hook): A certificate status request carries the origin attributes of the load it is for.
- `toolkit/components/thumbnails/BackgroundPageThumbs.sys.mjs` (the capture queue: browser element, start and failed load; the import, already-hook): A background page thumbnail is captured in the context of the page it is of.
- `toolkit/components/thumbnails/moz.build` (EXTRA_JS_MODULES of toolkit/components/thumbnails, already-hook): Registers StealthThumbnailContext.sys.mjs, the context of a thumbnail capture.

## Our own files

- `browser/components/genai/content/link-preview-card-stealth.mjs`
- `dom/base/StealthWindowOffline.h`
- `dom/ipc/StealthFetchDecodedImage.h`
- `dom/webauthn/StealthRelatedOriginContext.sys.mjs`
- `dom/workers/StealthWorkerOffline.h`
- `juggler/tests/a_request_born_outside_the_context_of_its_page_stays_off_the_network.test.mjs`
- `juggler/tests/a_request_made_for_a_page_leaves_by_the_road_of_its_context.test.mjs`
- `juggler/tests/a_request_the_browser_makes_for_a_page_carries_the_pages_origin_attributes.test.mjs`
- `juggler/tests/an_image_the_browser_draws_for_a_page_carries_the_pages_origin_attributes.test.mjs`
- `netwerk/protocol/http/StealthContextRequest.h`
- `netwerk/protocol/http/StealthLoadContext.h`
- `netwerk/test/gtest/TestStealthContextRequest.cpp`
- `toolkit/components/thumbnails/StealthThumbnailContext.sys.mjs`
