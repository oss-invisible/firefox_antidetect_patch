/* Any copyright is dedicated to the Public Domain.
   http://creativecommons.org/publicdomain/zero/1.0/ */

"use strict";

// The C++ network tap of Juggler (juggler/nettap), driven as its client drives it, on channels of this process. A channel here has
// no browsing context: its page is the browser 0 and its frame is empty, and without the pipe the records are written nowhere.
// Checked here is what the tap does to the channel and what it hands its client: the listener of the channel gets what the server
// sent; a challenge of a site and of a proxy is answered with and without a session (without one nothing is recorded, and the
// challenge must still reach the client); the client takes the bodies, one for each request of a redirect or of a retry with
// credentials, and is asked the text of the error of a request that fails.

const { HttpServer } = ChromeUtils.importESModule("resource://testing-common/httpd.sys.mjs");
const { NetUtil } = ChromeUtils.importESModule("resource://gre/modules/NetUtil.sys.mjs");
const BinaryOutputStream = Components.Constructor("@mozilla.org/binaryoutputstream;1", "nsIBinaryOutputStream",
                                                  "setOutputStream");

const BROWSER = 0;
// A load of the system principal that is no document is asked for no credentials of a site without it.
const SYSTEM_LOAD_AUTH = "network.auth.non-web-content-triggered-resources-http-auth-allow";
const CREDENTIALS = "Basic dXNlcjpwYXNz"; // user:pass
const HELLO = [0x68, 0x65, 0x6c, 0x6c, 0x6f];
const GZIPPED_HELLO = [
  0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00, 0x86, 0xa6, 0x10, 0x36,
  0x05, 0x00, 0x00, 0x00,
];

let tap;
let server;
let origin;
let bodiesDir;
let validations = 0;

const client = {
  QueryInterface: ChromeUtils.generateQI(["nsIJugglerNetTapClient"]),
  // One entry for each challenge answered: whether it was the one of a proxy.
  prompts: [],
  errors: [],
  // Calls that speak of a request of the JavaScript road: none here is one.
  scripted: 0,
  onRequest() {
    this.scripted++;
  },
  onResponse() {
    this.scripted++;
  },
  onServiceWorkerResponse() {
    this.scripted++;
  },
  onRedirect() {
    this.scripted++;
  },
  takeForInterception() {
    return false;
  },
  onHeldRecord() {},
  authPrompt() {
    const prompt = {
      QueryInterface: ChromeUtils.generateQI(["nsIAuthPrompt2", "nsIAuthPromptProvider"]),
      getAuthPrompt: () => prompt,
      promptAuth: () => false,
      asyncPromptAuth: (channel, callback, context, level, authInfo) => {
        this.prompts.push(!!(authInfo.flags & Ci.nsIAuthInformation.AUTH_PROXY));
        executeSoon(() => {
          authInfo.username = "user";
          authInfo.password = "pass";
          tap.expectAuthRetry(channel);
          callback.onAuthAvailable(context, authInfo);
        });
        return { QueryInterface: ChromeUtils.generateQI(["nsICancelable"]), cancel() {} };
      },
    };
    return prompt;
  },
  errorText(status) {
    this.errors.push(status);
    return "NS_BINDING_ABORTED";
  },
  bodiesReady() {},
};

// The request of url, as its listener saw it.
function load(url, { cancel = false, raw = false, cached = false } = {}) {
  const channel = NetUtil.newChannel({ uri: url, loadUsingSystemPrincipal: true }).QueryInterface(Ci.nsIHttpChannel);
  if (!cached) {
    channel.loadFlags |= Ci.nsIRequest.LOAD_BYPASS_CACHE;
  }
  if (raw) {
    channel.QueryInterface(Ci.nsIEncodedChannel).applyConversion = false;
  }
  return new Promise(resolve => {
    let data = "";
    channel.asyncOpen({
      QueryInterface: ChromeUtils.generateQI(["nsIStreamListener", "nsIRequestObserver"]),
      onStartRequest(request) {
        if (cancel) {
          request.cancel(Cr.NS_BINDING_ABORTED);
        }
      },
      onDataAvailable(request, stream, offset, count) {
        data += NetUtil.readInputStreamToString(stream, count);
      },
      onStopRequest(request, status) {
        const last = request.QueryInterface(Ci.nsIHttpChannel);
        // The tap ends its request after this call returns.
        executeSoon(() => resolve({ channel, last, status, bytes: Array.from(data, c => c.charCodeAt(0)), text: data }));
      },
    });
  });
}

function attach(maxBodyBytes = 1024 * 1024) {
  tap.attachSession(BROWSER, "session", bodiesDir, maxBodyBytes);
}

// The one body that waits, with the bytes of its copy.
async function takeBody() {
  const bodies = tap.takeFinishedBodies(BROWSER);
  Assert.equal(bodies.length, 1, "one finished body");
  const [body] = bodies;
  Assert.ok(!body.lost, "the body was not lost");
  Assert.equal(body.directory, bodiesDir);
  Assert.ok(await body.copy.finish(), "the copy is on disk");
  return { body, copied: Array.from(await IOUtils.read(body.path)) };
}

function challenge(request, response, header, status, challengeHeader) {
  if (request.hasHeader(header) && request.getHeader(header) === CREDENTIALS) {
    response.write("secret");
    return;
  }
  response.setStatusLine(request.httpVersion, status, "Unauthorized");
  response.setHeader(challengeHeader, 'Basic realm="juggler"', false);
  response.write("denied");
}

add_setup(function () {
  do_get_profile();
  const directory = do_get_tempdir();
  directory.append("nettap-bodies");
  directory.createUnique(Ci.nsIFile.DIRECTORY_TYPE, 0o700);
  bodiesDir = directory.path;

  server = new HttpServer();
  server.registerPathHandler("/hello", (request, response) => response.write("hello"));
  server.registerPathHandler("/gzip", (request, response) => {
    response.setHeader("Content-Encoding", "gzip", false);
    new BinaryOutputStream(response.bodyOutputStream).writeByteArray(GZIPPED_HELLO);
  });
  server.registerPathHandler("/header", (request, response) => {
    response.write(request.hasHeader("x-juggler-test") ? request.getHeader("x-juggler-test") : "none");
  });
  server.registerPathHandler("/redirect", (request, response) => {
    response.setStatusLine(request.httpVersion, 302, "Found");
    response.setHeader("Location", "/hello", false);
  });
  server.registerPathHandler("/validated", (request, response) => {
    response.setHeader("Cache-Control", "no-cache", false);
    response.setHeader("ETag", '"1"', false);
    if (request.hasHeader("If-None-Match")) {
      validations++;
      response.setStatusLine(request.httpVersion, 304, "Not Modified");
      return;
    }
    response.write("hello");
  });
  server.registerPathHandler("/site", (request, response) =>
    challenge(request, response, "Authorization", 401, "WWW-Authenticate")
  );
  server.registerPathHandler("/proxy", (request, response) =>
    challenge(request, response, "Proxy-Authorization", 407, "Proxy-Authenticate")
  );
  server.start(-1);
  server.identity.add("http", "proxied.invalid", 80);
  origin = `http://localhost:${server.identity.primaryPort}`;

  tap = Cc["@mozilla.org/juggler/nettap;1"].getService(Ci.nsIJugglerNetTap);
  tap.start(client, [], [], "");
  Services.prefs.setBoolPref(SYSTEM_LOAD_AUTH, true);

  registerCleanupFunction(async () => {
    tap.stop();
    Services.prefs.clearUserPref(SYSTEM_LOAD_AUTH);
    await new Promise(resolve => server.stop(resolve));
  });
});

function forgetCredentials() {
  Cc["@mozilla.org/network/http-auth-manager;1"].getService(Ci.nsIHttpAuthManager).clearAll();
  client.prompts = [];
}

add_task(async function test_a_challenge_of_a_site_without_a_session() {
  forgetCredentials();
  const { last, text } = await load(`${origin}/site`);
  Assert.equal(last.responseStatus, 200);
  Assert.equal(text, "secret");
  Assert.deepEqual(client.prompts, [false]);
  Assert.deepEqual(tap.takeFinishedBodies(BROWSER), []);
});

add_task(async function test_a_challenge_of_a_proxy_without_a_session() {
  forgetCredentials();
  Services.prefs.setIntPref("network.proxy.type", 1);
  Services.prefs.setStringPref("network.proxy.http", "localhost");
  Services.prefs.setIntPref("network.proxy.http_port", server.identity.primaryPort);
  try {
    const { last, text } = await load("http://proxied.invalid/proxy");
    Assert.equal(last.responseStatus, 200);
    Assert.equal(text, "secret");
    Assert.deepEqual(client.prompts, [true]);
  } finally {
    Services.prefs.clearUserPref("network.proxy.type");
    Services.prefs.clearUserPref("network.proxy.http");
    Services.prefs.clearUserPref("network.proxy.http_port");
  }
});

add_task(async function test_a_body() {
  attach();
  const { channel, text } = await load(`${origin}/hello`);
  Assert.equal(text, "hello");
  const { body, copied } = await takeBody();
  Assert.equal(body.requestId, String(channel.channelId));
  Assert.equal(body.size, 5);
  Assert.equal(body.contentEncoding, "");
  Assert.deepEqual(copied, HELLO);
  Assert.deepEqual(tap.takeFinishedBodies(BROWSER), [], "a body is taken once");
  Assert.ok(tap.detachSession(BROWSER), "a file was written");
});

add_task(async function test_a_body_left_compressed() {
  attach();
  const { bytes } = await load(`${origin}/gzip`, { raw: true });
  Assert.deepEqual(bytes, GZIPPED_HELLO);
  const { body, copied } = await takeBody();
  Assert.equal(body.contentEncoding, "gzip");
  Assert.deepEqual(copied, GZIPPED_HELLO);
  tap.detachSession(BROWSER);
});

add_task(async function test_a_body_over_the_limit() {
  attach(3);
  const { text } = await load(`${origin}/hello`);
  Assert.equal(text, "hello");
  const [body] = tap.takeFinishedBodies(BROWSER);
  Assert.equal(body.size, 5);
  Assert.equal(body.path, "");
  Assert.equal(body.copy, null);
  Assert.ok(!body.lost, "a body over the limit is not a lost one");
  Assert.ok(!tap.detachSession(BROWSER), "no file was written");
});

add_task(async function test_a_redirect() {
  attach();
  const { last, text } = await load(`${origin}/redirect`);
  Assert.equal(text, "hello");
  const { body, copied } = await takeBody();
  Assert.equal(body.requestId, `${last.channelId}-redirect1`);
  Assert.deepEqual(copied, HELLO);
  tap.detachSession(BROWSER);
});

add_task(async function test_a_challenge_of_a_site_with_a_session() {
  forgetCredentials();
  attach();
  const { channel, text } = await load(`${origin}/site`);
  Assert.equal(text, "secret");
  Assert.deepEqual(client.prompts, [false]);
  const { body } = await takeBody();
  Assert.equal(body.requestId, `${channel.channelId}-redirect1`, "the retry with the answer is a request of its own");
  Assert.equal(body.size, 6);
  tap.detachSession(BROWSER);
});

add_task(async function test_a_revalidated_answer() {
  attach();
  await load(`${origin}/validated`, { cached: true });
  await takeBody();
  const { last, text } = await load(`${origin}/validated`, { cached: true });
  Assert.equal(validations, 1, "the server answered 304");
  Assert.equal(last.responseStatus, 200);
  Assert.equal(text, "hello");
  const { copied } = await takeBody();
  Assert.deepEqual(copied, HELLO);
  tap.detachSession(BROWSER);
});

add_task(async function test_a_cancelled_request() {
  attach();
  const { status } = await load(`${origin}/hello`, { cancel: true });
  Assert.equal(status, Cr.NS_BINDING_ABORTED);
  Assert.deepEqual(client.errors, [Cr.NS_BINDING_ABORTED]);
  Assert.deepEqual(tap.takeFinishedBodies(BROWSER), []);
  tap.detachSession(BROWSER);
});

add_task(async function test_the_extra_headers_of_a_page() {
  attach();
  tap.setExtraHeaders(BROWSER, ["x-juggler-test", "1"]);
  Assert.equal((await load(`${origin}/header`)).text, "1");
  tap.detachSession(BROWSER);
  Assert.equal((await load(`${origin}/header`)).text, "none", "they go with the page");
});

add_task(function test_no_request_took_the_javascript_road() {
  Assert.equal(client.scripted, 0);
});
