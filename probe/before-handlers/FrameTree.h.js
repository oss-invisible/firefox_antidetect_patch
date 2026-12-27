/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

"use strict";
const Ci = Components.interfaces;
const Cr = Components.results;
const Cu = Components.utils;

const {Helper} = ChromeUtils.importESModule('resource://gre/modules/juggler/Helper.js');
let traceFrameTree = () => {};
try {
  const traceFrameTreeModule = ChromeUtils.importESModule('resource://gre/modules/juggler/Trace.js');
  if (traceFrameTreeModule && typeof traceFrameTreeModule.trace === 'function')
    traceFrameTree = (...args) => { try { traceFrameTreeModule.trace(...args); } catch (e) {} };
} catch (e) {}

const helper = new Helper();

let restoredDocuments = 0;

const WORLD_KINDS = new Set(['isolated', 'caller']);

function flatChainOf(node) {
  const chain = [];
  for (let n = node; n; n = n.openOrClosedAssignedSlot || n.parentNode || (n.nodeType === 11 ? n.host : null))
    chain.push(n);
  return chain;
}

const chainOf = ({target, path}) => [...new Set([...path.filter(node => node.nodeType), ...flatChainOf(target)])];

const weakly = nodes => nodes.map(node => new WeakRef(node));

const lookAt = (press, top) => ({top, stayed: press.chain.filter(ref => ref.deref()?.isConnected)});

function reporterOf(docShell) {
  try {
    return { browsingContextId: docShell.browsingContext.id, childId: Services.appinfo.uniqueProcessID };
  } catch (e) {
    return undefined;
  }
}

function closedShadowRootOf(element) {
  const root = element.openOrClosedShadowRoot;
  return root && !root.isUAWidget() ? root : null;
}

function closedShadowRootsOf(doc, add) {
  for (const root of doc.getConnectedShadowRoots()) {
    if (root.mode === 'closed' && !root.isUAWidget())
      add(root);
  }
}

const CLOSED_SHADOW_ROOTS_SOURCE = `((closedRootOf, closedRootsOf) => {
  const openOrClosedShadowRoot = element => element.shadowRoot ?? closedRootOf(element);
  const closedShadowRoots = () => {
    const hosts = new Map();
    closedRootsOf(document, root => hosts.set(root.host, root));
    return hosts;
  };
  for (const [name, value] of Object.entries({openOrClosedShadowRoot, closedShadowRoots}))
    Object.defineProperty(globalThis, name, {configurable: true, writable: true, value});
})`;

function installClosedShadowRoots(sandbox) {
  Cu.evalInSandbox(CLOSED_SHADOW_ROOTS_SOURCE, sandbox)(Cu.exportFunction(closedShadowRootOf, sandbox),
    Cu.exportFunction(closedShadowRootsOf, sandbox));
}

export class FrameTree {
  constructor(rootBrowsingContext) {
    helper.decorateAsEventEmitter(this);

    this._rootBrowsingContext = rootBrowsingContext;

    this._isolatedWorlds = new Map();
    this._docShellSettings = {};

    this._webSocketEventService = Cc[
      "@mozilla.org/websocketevent/service;1"
    ].getService(Ci.nsIWebSocketEventService);

    this._runtime = new Runtime(false /* isWorker */);
    this._workers = new Map();
    this._cached = false;
    this._parkedWorkerIds = new Map();     // nsIWorkerDebugger.id -> our worker id
    this._frameIdToFrame = new Map();
    this._pageReady = false;
    for (const browsingContext of helper.collectAllBrowsingContexts(rootBrowsingContext)) {
      if (this._belongsHere(browsingContext))
        this._createFrame(browsingContext);
    }
    this._mainFrame = this.frameForBrowsingContext(rootBrowsingContext);

    const webProgress = rootBrowsingContext.docShell.QueryInterface(Ci.nsIInterfaceRequestor)
                                .getInterface(Ci.nsIWebProgress);
    this.QueryInterface = ChromeUtils.generateQI([
      Ci.nsIWebProgressListener,
      Ci.nsIWebProgressListener2,
      Ci.nsISupportsWeakReference,
    ]);

    this._wdm = Cc["@mozilla.org/dom/workers/workerdebuggermanager;1"].getService(Ci.nsIWorkerDebuggerManager);
    this._wdmListener = {
      QueryInterface: ChromeUtils.generateQI([Ci.nsIWorkerDebuggerManagerListener]),
      onRegister: this._onWorkerCreated.bind(this),
      onUnregister: this._onWorkerDestroyed.bind(this),
    };
    this._wdm.addListener(this._wdmListener);
    for (const workerDebugger of this._wdm.getWorkerDebuggerEnumerator())
      this._onWorkerCreated(workerDebugger);

    const flags = Ci.nsIWebProgress.NOTIFY_STATE_DOCUMENT |
                  Ci.nsIWebProgress.NOTIFY_LOCATION;
    this._eventListeners = [
      helper.addObserver((subject, topic, loadIdentifier) => {
        const frame = this.frameForDocShell(subject.QueryInterface(Ci.nsIDocShell));
        if (!frame)
          return;
        frame._pendingNavigationId = helper.toProtocolNavigationId(loadIdentifier);
        traceFrameTree('frame-tree', 'NavigationStarted', {frameId: frame._frameId, pendingNavigationId: frame._pendingNavigationId});
        this.emit(FrameTree.Events.NavigationStarted, frame);
      }, 'juggler-navigation-started-renderer'),
      helper.addObserver((subject, topic, payload) => {
        this._onNavigationFailed(subject.QueryInterface(Ci.nsIDocShell), payload);
      }, 'juggler-navigation-failed-renderer'),
      helper.addObserver(this._onDOMWindowCreated.bind(this), 'content-document-global-created'),
      helper.addObserver(this._onDOMWindowCreated.bind(this), 'juggler-dom-window-reused'),
      helper.addObserver((browsingContext, topic, why) => {
        this._onBrowsingContextAttached(browsingContext);
      }, 'browsing-context-attached'),
      helper.addObserver((browsingContext, topic, why) => {
        this._onBrowsingContextDetached(browsingContext);
      }, 'browsing-context-discarded'),
      helper.addObserver((browsingContext, topic, zone) => {
        this.frameForBrowsingContext(browsingContext)?.setDeclaredTimezone(zone);
      }, 'stealth-declared-timezone'),
      helper.addObserver((browsingContext, topic, tag) => {
        this.frameForBrowsingContext(browsingContext)?.setDeclaredLocale(tag);
      }, 'stealth-declared-language'),
      helper.addObserver((subject, topic, eventInfo) => {
        const [type, jugglerEventId, pixels, browserId] = eventInfo.split(' ');
        if (type === 'wheel' && +browserId !== this._rootBrowsingContext.browserId) {
          this._settle();
          return;
        }
        const id = +(jugglerEventId ?? '0');
        this.emit(FrameTree.Events.InputEvent, type === 'wheel' ? { type, jugglerEventId: id, pixels: +pixels }
            : pixels === 'refused' ? { type, jugglerEventId: id, refused: +browserId } : { type, jugglerEventId: id });
        this._settle();
      }, 'juggler-mouse-event-hit-renderer'),
      helper.addProgressListener(webProgress, this, flags),
    ];

    this._inputEventListeners = [];
    this._pointerLanding = new Map();
    this._heard = [];
    this._settleDue = false;
    this._firstFrameWatch = null;
  }

  pointerLanding(type) {
    this._settle();
    return this._pointerLanding.get(type) || null;
  }

  _installMainFrameInputListeners(docShell) {
    helper.removeListeners(this._inputEventListeners);
    const chromeEventHandler = docShell.chromeEventHandler;
    const emitInputEvent = (event) => this.emit(FrameTree.Events.InputEvent, { type: event.type, jugglerEventId: 0 });
    const hearPointerDown = (event) => {
      if (event.isTrusted) {
        this._heard.push({type: 'pointerdown', target: event.composedTarget || event.target, path: event.composedPath(),
                          button: event.button});
      }
    };
    const hear = (event) => {
      if (!event.isTrusted)
        return;
      this._heard.push({type: event.type, target: event.composedTarget || event.target, path: event.composedPath(),
                        button: event.button, x: event.clientX, y: event.clientY});
      if (!this._settleDue) {
        this._settleDue = true;
        Services.tm.dispatchToMainThread(() => {
          this._settleDue = false;
          this._settle();
        });
      }
    };
    const afterThePage = {capture: true, mozSystemGroup: true};
    this._inputEventListeners = [
      helper.addEventListener(chromeEventHandler, 'dragstart', emitInputEvent, afterThePage),
      helper.addEventListener(chromeEventHandler, 'pointerdown', hearPointerDown, {capture: true}),
      ...['mousemove', 'mousedown', 'mouseup', 'click', 'auxclick', 'contextmenu'].map(
          type => helper.addEventListener(chromeEventHandler, type, hear, afterThePage)),
    ];
  }

  _settle() {
    for (const heard of this._heard.splice(0)) {
      const {type, target} = heard;
      const document = target && target.ownerDocument ? target.ownerDocument : target;
      if (type === 'click' || type === 'auxclick' || type === 'contextmenu')
        this._recordClick(heard, document);
      else
        this._recordLanding(heard, document);
    }
  }

  _recordLanding(heard, document) {
    const {type, target, button} = heard;
    let chain = weakly(chainOf(heard));
    const press = type === 'mousedown' ? this._pointerLanding.get('pointerdown') : null;
    if (press && press.document.deref() === document && press.button === button)
      chain = [...chain, ...press.chain];
    if (type === 'pointerdown') {
      this._pointerLanding.set(type, {chain, document: new WeakRef(document), button});
      return;
    }
    if (type !== 'mousemove')
      this._pointerLanding.delete('pointerdown');
    const seen = (this._pointerLanding.get(type)?.seen || 0) + 1;
    const record = {target: new WeakRef(target), document: new WeakRef(document), chain, seen};
    this._pointerLanding.set(type, record);
    if (type === 'mouseup' && this._firstFrameWatch) {
      this._firstFrameWatch.disconnect();
      this._firstFrameWatch = null;
      const down = this._pointerLanding.get('mousedown');
      if (down && down.document.deref() === document)
        down.atFirstFrame = lookAt(down, chain);
    }
    if (type === 'mousedown') {
      record.releases = this._pointerLanding.get('mouseup')?.seen || 0;
      this._watchFirstFrame(record, heard.x, heard.y);
    }
  }

  _recordClick(heard, document) {
    const previous = this._pointerLanding.get('click');
    const seen = (previous?.seen || 0) + 1;
    const recent = [...(previous?.recent || []).slice(-3),
                    {seen, document: new WeakRef(document), chain: weakly(chainOf(heard))}];
    this._pointerLanding.set('click', {seen, recent});
  }

  _watchFirstFrame(press, x, y) {
    this._firstFrameWatch?.disconnect();
    this._firstFrameWatch = null;
    const document = press.document.deref();
    const window = document?.defaultView;
    const root = document?.documentElement;
    if (!window || !root)
      return;
    const watch = new window.IntersectionObserver(() => {
      watch.disconnect();
      this._firstFrameWatch = null;
      const top = window.windowUtils.nodesFromRect(x, y, 0, 0, 0, 0, false, false, false)[0];
      press.atFirstFrame = lookAt(press, weakly(top ? flatChainOf(top) : []));
    });
    watch.observe(root);
    this._firstFrameWatch = watch;
  }

  workers() {
    return [...this._workers.values()];
  }

  runtime() {
    return this._runtime;
  }

  setInitScripts(scripts) {
    for (const world of this._isolatedWorlds.values())
      world._scriptsToEvaluateOnNewDocument = [];

    for (let { worldName, worldKind, script } of scripts) {
      worldName = worldName || '';
      const existing = this._isolatedWorlds.has(worldName);
      const world = this._ensureWorld(worldName, worldKind);
      world._scriptsToEvaluateOnNewDocument.push(script);
      if (worldName && !existing) {
        for (const frame of this.frames()) {
          if (frame.domWindow())
            frame._createIsolatedContext(worldName);
        }
      }
    }
  }

  _ensureWorld(worldName, kind) {
    worldName = worldName || '';
    if (kind !== undefined && (!worldName || !WORLD_KINDS.has(kind)))
      throw new Error(`worldKind "${kind}" needs a worldName and one of: ${[...WORLD_KINDS].join(', ')}`);
    let world = this._isolatedWorlds.get(worldName);
    if (!world) {
      world = new IsolatedWorld(worldName, worldName ? (kind || 'isolated') : null);
      this._isolatedWorlds.set(worldName, world);
    } else if (kind !== undefined && kind !== world._kind) {
      throw new Error(`world "${worldName}" is already a ${world._kind} world`);
    }
    return world;
  }

  _frameForWorker(workerDebugger) {
    if (workerDebugger.type !== Ci.nsIWorkerDebugger.TYPE_DEDICATED)
      return null;
    if (!workerDebugger.window)
      return null;
    return this.frameForDocShell(workerDebugger.window.docShell);
  }

  _onDOMWindowCreated(window) {
    const frame = this.frameForDocShell(window.docShell);
    if (!frame)
      return;
    helper.applyDocShellSettings(window.docShell, this._docShellSettings);
    if (this._announceIfLocal(frame))
      return;
    frame._onGlobalCreated();
  }

  setDocShellSettings(settings) {
    Object.assign(this._docShellSettings, settings);
    for (const frame of this.frames())
      helper.applyDocShellSettings(frame.docShell(), settings);
  }

  _onWorkerCreated(workerDebugger) {
    if (workerDebugger.isInitialized)
      return;
    const frame = this._frameForWorker(workerDebugger);
    if (!frame)
      return;
    const parked = this._parkedWorkerIds.get(_debuggerId(workerDebugger));
    this._parkedWorkerIds.delete(_debuggerId(workerDebugger));
    const worker = new Worker(frame, workerDebugger, parked);
    this._workers.set(workerDebugger, worker);
    this.emit(FrameTree.Events.WorkerCreated, worker);
  }

  _onWorkerDestroyed(workerDebugger) {
    const worker = this._workers.get(workerDebugger);
    if (!worker)
      return;
    worker.dispose();
    this._workers.delete(workerDebugger);
    const debuggerId = _debuggerId(workerDebugger);
    if (this._cached && debuggerId)
      this._parkedWorkerIds.set(debuggerId, worker.id());
    this.emit(FrameTree.Events.WorkerDestroyed, worker);
  }

  enterCache() {
    this._cached = true;
    this._parkedWorkerIds.clear();
  }

  leaveCache() {
    this._cached = false;
  }

  isPageReady() {
    return this._pageReady;
  }

  forcePageReady() {
    if (this._pageReady)
      return false;
    this._pageReady = true;
    this.emit(FrameTree.Events.PageReady);
    return true;
  }

  applyCrossProcessState(initScripts, bindings) {
    this.setInitScripts(initScripts);
    for (const { worldName, name, script } of bindings)
      this.addBinding(worldName, name, script);
  }

  addBinding(worldName, name, script) {
    worldName = worldName || '';
    const world = this._ensureWorld(worldName);
    if (world._bindings.has(name) && world._bindings.get(name) === script)
      return;
    world._bindings.set(name, script);
    for (const frame of this.frames()) {
      if (frame.domWindow())
        frame._addBinding(worldName, name, script);
    }
  }

  frameForBrowsingContext(browsingContext) {
    if (!browsingContext)
      return null;
    const frame = this._frameIdToFrame.get(helper.browsingContextToFrameId(browsingContext));
    return frame && frame._browsingContext.id === browsingContext.id ? frame : null;
  }

  frameForDocShell(docShell) {
    return docShell ? this.frameForBrowsingContext(docShell.browsingContext) : null;
  }

  frame(frameId) {
    const frame = this._frameIdToFrame.get(frameId);
    return frame && frame.docShell() ? frame : null;
  }

  browsingContextOf(frameId) {
    return helper.collectAllBrowsingContexts(this._rootBrowsingContext)
                 .find(browsingContext => helper.browsingContextToFrameId(browsingContext) === frameId);
  }

  frames() {
    let result = [];
    collect(this._mainFrame);
    return result;

    function collect(frame) {
      if (!frame.docShell())
        return;
      result.push(frame);
      for (const subframe of frame._children)
        collect(subframe);
    }
  }

  mainFrame() {
    return this._mainFrame;
  }

  _isPageMain(frame) {
    return !frame._browsingContext.parent;
  }

  _belongsHere(browsingContext) {
    return helper.belongsToFragment(browsingContext, this._rootBrowsingContext);
  }

  dispose() {
    const each = (items, what) => {
      for (const item of [...items]) {
        try {
          what(item);
        } catch (e) {
          if (e) dump(`[FrameTree] dispose: ${e.message}\n`);
        }
      }
    };
    const steps = [
      () => this._parkedWorkerIds.clear(),
      () => this._wdm.removeListener(this._wdmListener),
      () => each(this._frameIdToFrame.values(), frame => frame.dispose()),
      () => each(this._workers.values(), worker => worker.dispose()),
      () => {
        this._frameIdToFrame.clear();
        this._workers.clear();
        this._pointerLanding.clear();
        this._heard = [];
      },
      () => this._runtime.dispose(),
      () => this._firstFrameWatch?.disconnect(),
      () => helper.removeListeners(this._eventListeners),
      () => helper.removeListeners(this._inputEventListeners),
    ];
    each(steps, step => step());
  }

  onWindowEvent(event) {
    if (event.type !== 'DOMDocElementInserted' || !event.target.documentGlobal)
      return;

    const docShell = event.target.documentGlobal.docShell;
    const frame = this.frameForDocShell(docShell);
    if (!frame) {
      dump(`WARNING: ${event.type} for unknown frame ${helper.browsingContextToFrameId(docShell.browsingContext)}\n`);
      return;
    }
    const navigationId = frame._pendingNavigationId;
    const heldAbort = frame._suppressedAbort;
    frame._suppressedAbort = null;
    if (heldAbort && navigationId && heldAbort.navigationId !== navigationId) {
      traceFrameTree('frame-tree', 'held abort told: another navigation\'s document came', {frameId: frame._frameId, heldNavigationId: heldAbort.navigationId, navigationId});
      this.emit(FrameTree.Events.NavigationAborted, frame, heldAbort.navigationId, heldAbort.errorText, heldAbort.reporter);
    }
    if (navigationId) {
      docShell.QueryInterface(Ci.nsIWebNavigation);
      this._frameNavigationCommitted(frame, docShell.currentURI.spec);
    }

    this.emit(FrameTree.Events.DocumentInserted, frame, navigationId || undefined);

    if (navigationId && this._isPageMain(frame))
      this.forcePageReady();

    if (frame === this._mainFrame) {
      this._installMainFrameInputListeners(docShell);
    }
  }

  _frameNavigationCommitted(frame, url) {
    for (const subframe of frame._children)
      this._detachFrame(subframe);
    this._commit(frame, url);
  }

  _commit(frame, url) {
    const navigationId = frame._pendingNavigationId;
    traceFrameTree('frame-tree', '_commit', {frameId: frame._frameId, navigationId, url});
    frame._pendingNavigationId = null;
    frame._lastCommittedNavigationId = navigationId;
    frame._url = url;
    this.emit(FrameTree.Events.NavigationCommitted, frame);
  }

  onStateChange(progress, request, flag, status) {
    if (!(request instanceof Ci.nsIChannel))
      return;
    const channel = request.QueryInterface(Ci.nsIChannel);
    const docShell = progress.DOMWindow.docShell;
    const frame = this.frameForDocShell(docShell);
    if (!frame)
      return;

    if (!channel.isDocument) {
      return;
    }

    const isStop = flag & Ci.nsIWebProgressListener.STATE_STOP;
    if (isStop && frame._pendingNavigationId && status) {
      const navigationId = frame._pendingNavigationId;
      frame._pendingNavigationId = null;
      const errorText = helper.getNetworkErrorStatusText(status);
      const reporter = reporterOf(docShell);
      traceFrameTree('frame-tree', 'onStateChange abort', {frameId: frame._frameId, navigationId, status, errorText, bindingAborted: status === Cr.NS_BINDING_ABORTED, reporter});
      if (status === Cr.NS_BINDING_ABORTED) {
        if (docShell.isBeingDestroyed()) {
          traceFrameTree('frame-tree', 'abort not told: the docShell is being destroyed', {frameId: frame._frameId, navigationId});
          return;
        }
        Services.tm.dispatchToMainThread(() => {
          let swapped;
          try {
            swapped = docShell.isBeingDestroyed() || docShell.browsingContext.isInBFCache;
          } catch (e) {
            swapped = true;   // the docShell is gone: the swap's way
          }
          traceFrameTree('frame-tree', 'abort decided', {frameId: frame._frameId, navigationId, swapped, suppressed: swapped});
          if (!swapped) {
            this.emit(FrameTree.Events.NavigationAborted, frame, navigationId, errorText, reporter);
            return;
          }
          frame._suppressedAbort = { navigationId, errorText, reporter };
        });
        return;
      }
      this.emit(FrameTree.Events.NavigationAborted, frame, navigationId, errorText, reporter);
      if (this._isPageMain(frame) && status !== Cr.NS_BINDING_ABORTED)
        this.forcePageReady();
    }
  }

  _onNavigationFailed(docShell, payload) {
    const frame = this.frameForDocShell(docShell);
    if (!frame)
      return;
    const [loadIdentifier, status] = payload.split(' ');
    const navigationId = helper.toProtocolNavigationId(loadIdentifier);
    traceFrameTree('frame-tree', '_onNavigationFailed', {frameId: frame._frameId, navigationId, status: +status, pendingNavigationId: frame._pendingNavigationId});
    if (frame._pendingNavigationId !== navigationId)
      return;
    frame._pendingNavigationId = null;
    this.emit(FrameTree.Events.NavigationAborted, frame, navigationId,
              helper.getNetworkErrorStatusText(+status), reporterOf(docShell));
    if (this._isPageMain(frame))
      this.forcePageReady();
  }

  onLocationChange(progress, request, location, flags) {
    const docShell = progress.DOMWindow.docShell;
    const frame = this.frameForDocShell(docShell);
    const sameDocumentNavigation = !!(flags & Ci.nsIWebProgressListener.LOCATION_CHANGE_SAME_DOCUMENT);
    if (frame && sameDocumentNavigation) {
      frame._url = location.spec;
      this.emit(FrameTree.Events.SameDocumentNavigation, frame);
      return;
    }
  }

  announceRestoredDocument() {
    const frame = this._mainFrame;
    if (!frame || !this._frameIdToFrame.has(frame.id()))
      return;
    if (!this._isPageMain(frame))
      return;
    const url = frame.domWindow()?.location?.href;
    if (!url)
      return;
    frame._pendingNavigationId =
        helper.toProtocolNavigationId('bfcache-' + (++restoredDocuments));
    this.emit(FrameTree.Events.NavigationStarted, frame);
    this._commit(frame, url);
    this.emit(FrameTree.Events.DocumentRestored, frame);
    this.forcePageReady();
  }

  _onBrowsingContextAttached(browsingContext) {
    if (!this._belongsHere(browsingContext))
      return;
    this._createFrame(browsingContext);
  }

  _onBrowsingContextDetached(browsingContext) {
    const frame = this.frameForBrowsingContext(browsingContext);
    if (frame)
      this._detachFrame(frame);
  }

  _createFrame(browsingContext) {
    const parentFrame = this.frameForBrowsingContext(browsingContext.parent);
    if (!parentFrame && browsingContext !== this._rootBrowsingContext) {
      dump(`WARNING: found docShell with the same root, but no parent!\n`);
      return;
    }
    const frame = new Frame(this, this._runtime, browsingContext, parentFrame);
    this._frameIdToFrame.set(frame.id(), frame);
    if (browsingContext.docShell?.domWindow && browsingContext.docShell?.domWindow.location)
      frame._url = browsingContext.docShell.domWindow.location.href;
    this._announceIfLocal(frame);
    return frame;
  }

  _announceIfLocal(frame) {
    if (frame._announced || !frame.docShell())
      return false;
    frame._announced = true;
    this.emit(FrameTree.Events.FrameAttached, frame);
    if (frame.domWindow())
      frame._onGlobalObjectCleared();
    return true;
  }

  _detachFrame(frame) {
    for (const subframe of frame._children)
      this._detachFrame(subframe);
    if (frame === this._mainFrame) {
      return;
    }
    this._frameIdToFrame.delete(frame.id());
    if (frame._parentFrame)
      frame._parentFrame._children.delete(frame);
    frame._parentFrame = null;
    frame.dispose();
    if (frame._announced)
      this.emit(FrameTree.Events.FrameDetached, frame);
  }
}

FrameTree.Events = {
  FrameAttached: 'frameattached',
  FrameDetached: 'framedetached',
  WorkerCreated: 'workercreated',
  WorkerDestroyed: 'workerdestroyed',
  WebSocketCreated: 'websocketcreated',
  WebSocketOpened: 'websocketopened',
  WebSocketClosed: 'websocketclosed',
  WebSocketFrameReceived: 'websocketframereceived',
  WebSocketFrameSent: 'websocketframesent',
  NavigationStarted: 'navigationstarted',
  DocumentRestored: 'documentrestored',
  NavigationCommitted: 'navigationcommitted',
  NavigationAborted: 'navigationaborted',
  DocumentInserted: 'documentinserted',
  SameDocumentNavigation: 'samedocumentnavigation',
  PageReady: 'pageready',
  InputEvent: 'inputevent',
};

class IsolatedWorld {
  constructor(name, kind) {
    this._name = name;
    this._kind = kind;
    this._scriptsToEvaluateOnNewDocument = [];
    this._bindings = new Map();
  }
}

class Frame {
  constructor(frameTree, runtime, browsingContext, parentFrame) {
    this._frameTree = frameTree;
    this._runtime = runtime;
    this._browsingContext = browsingContext;
    this._children = new Set();
    this._frameId = helper.browsingContextToFrameId(browsingContext);
    this._parentFrame = null;
    this._announced = false;
    this._url = '';
    if (parentFrame) {
      this._parentFrame = parentFrame;
      parentFrame._children.add(this);
    }

    this._lastCommittedNavigationId = null;
    this._pendingNavigationId = null;

    this._textInputProcessor = null;

    this._worldNameToContext = new Map();

    this._webSocketListenerInnerWindowId = 0;
    this._webSocketInfos = new Map();

    const dispatchWebSocketFrameReceived = (webSocketSerialID, frame) => this._frameTree.emit(FrameTree.Events.WebSocketFrameReceived, {
      frameId: this._frameId,
      wsid: webSocketSerialID + '',
      opcode: frame.opCode,
      data: frame.opCode !== 1 ? btoa(frame.payload) : frame.payload,
    });
    this._webSocketListener = {
      QueryInterface: ChromeUtils.generateQI([Ci.nsIWebSocketEventListener, ]),

      webSocketCreated: (webSocketSerialID, uri, protocols) => {
        this._frameTree.emit(FrameTree.Events.WebSocketCreated, {
          frameId: this._frameId,
          wsid: webSocketSerialID + '',
          requestURL: uri,
        });
        this._webSocketInfos.set(webSocketSerialID, {
          opened: false,
          pendingIncomingFrames: [],
        });
      },

      webSocketOpened: (webSocketSerialID, effectiveURI, protocols, extensions, httpChannelId) => {
        this._frameTree.emit(FrameTree.Events.WebSocketOpened, {
          frameId: this._frameId,
          requestId: httpChannelId + '',
          wsid: webSocketSerialID + '',
          effectiveURL: effectiveURI,
        });
        const info = this._webSocketInfos.get(webSocketSerialID);
        info.opened = true;
        for (const frame of info.pendingIncomingFrames)
          dispatchWebSocketFrameReceived(webSocketSerialID, frame);
      },

      webSocketMessageAvailable: (webSocketSerialID, data, messageType) => {
      },

      webSocketClosed: (webSocketSerialID, httpChannelId, wasClean, code, reason) => {
        this._webSocketInfos.delete(webSocketSerialID);
        let error = '';
        if (!wasClean) {
          const keys = Object.keys(Ci.nsIWebSocketChannel);
          for (const key of keys) {
            if (Ci.nsIWebSocketChannel[key] === code)
              error = key;
          }
        }
        this._frameTree.emit(FrameTree.Events.WebSocketClosed, {
          frameId: this._frameId,
          wsid: webSocketSerialID + '',
          error,
        });
      },

      frameReceived: (webSocketSerialID, httpChannelId, frame) => {
        if (frame.opCode !== 1 && frame.opCode !== 2)
          return;
        const info = this._webSocketInfos.get(webSocketSerialID);
        if (info.opened)
          dispatchWebSocketFrameReceived(webSocketSerialID, frame);
        else
          info.pendingIncomingFrames.push(frame);
      },

      frameSent: (webSocketSerialID, httpChannelId, frame) => {
        if (frame.opCode !== 1 && frame.opCode !== 2)
          return;
        this._frameTree.emit(FrameTree.Events.WebSocketFrameSent, {
          frameId: this._frameId,
          wsid: webSocketSerialID + '',
          opcode: frame.opCode,
          data: frame.opCode !== 1 ? btoa(frame.payload) : frame.payload,
        });
      },
    };
  }

  _createGlobal(kind) {
    const dw = this.domWindow();
    if (kind === 'main')
      return dw;
    const options = {
      sandboxPrototype: dw,
      wantComponents: false,
      wantExportHelpers: false,
    };
    if (kind === 'caller')
      return Cu.Sandbox(dw, { ...options, wantXrays: false, hybridXrays: true });
    return Cu.Sandbox([dw], { ...options, wantXrays: true });
  }

  _createWorldContext(name, kind) {
    const global = this._createGlobal(kind);
    const world = this._runtime.createExecutionContext(this.domWindow(), global, {
      frameId: this.id(),
      name,
    }, () => this._ensureSerializationSandbox(), kind === 'isolated' ? () => installClosedShadowRoots(global) : undefined);
    this._worldNameToContext.set(name, world);
    return world;
  }

  _createIsolatedContext(name) {
    const declared = this._frameTree._isolatedWorlds.get(name);
    return this._createWorldContext(name, declared ? declared._kind : 'isolated');
  }

  _ensureSerializationSandbox() {
    if (!this._serializationSandbox)
      this._serializationSandbox = this._createGlobal('isolated');
    return this._serializationSandbox;
  }

  _declaredSandboxes() {
    const sandboxes = new Set();
    for (const [name, context] of this._worldNameToContext) {
      if (name)
        sandboxes.add(context.contextGlobal());
    }
    if (this._serializationSandbox)
      sandboxes.add(this._serializationSandbox);
    return sandboxes;
  }

  setDeclaredTimezone(zone) {
    for (const sandbox of this._declaredSandboxes())
      Cu.setSandboxTimezoneOverride(sandbox, zone || null);
  }

  setDeclaredLocale(tag) {
    for (const sandbox of this._declaredSandboxes())
      Cu.setSandboxLocaleOverride(sandbox, tag || null);
  }

  unsafeObject(objectId) {
    for (const context of this._worldNameToContext.values()) {
      const result = context.unsafeObject(objectId);
      if (result)
        return result.object;
    }
    throw new Error('Cannot find object with id = ' + objectId);
  }

  _removeWebSocketListener() {
    const webSocketService = this._frameTree._webSocketEventService;
    if (this._webSocketListenerInnerWindowId && webSocketService.hasListenerFor(this._webSocketListenerInnerWindowId))
      webSocketService.removeListener(this._webSocketListenerInnerWindowId, this._webSocketListener);
    this._webSocketListenerInnerWindowId = 0;
  }

  dispose() {
    try {
      this._removeWebSocketListener();
    } catch (e) {
      if (e) dump(`[Frame] removing the WebSocket listener failed: ${e.message}\n`);
    }
    try {
      for (const context of this._worldNameToContext.values())
        this._runtime.destroyExecutionContext(context);
    } finally {
      this._worldNameToContext.clear();
      this._contextsOfGlobal = null;
      this._serializationSandbox = null;
      this._textInputProcessor = null;
    }
  }

  _addBinding(worldName, name, script) {
    let executionContext = this._worldNameToContext.get(worldName);
    if (worldName && !executionContext)
      executionContext = this._createIsolatedContext(worldName);
    if (executionContext)
      executionContext.addBinding(name, script);
  }

  _onGlobalObjectCleared() {
    const webSocketService = this._frameTree._webSocketEventService;
    this._removeWebSocketListener();

    const dw = this.domWindow();
    if (!dw || !dw.windowGlobalChild) {
      this._webSocketListenerInnerWindowId = 0;
      return;
    }
    this._webSocketListenerInnerWindowId = dw.windowGlobalChild.innerWindowId;
    webSocketService.addListener(this._webSocketListenerInnerWindowId, this._webSocketListener);

    for (const context of this._worldNameToContext.values())
      this._runtime.destroyExecutionContext(context);
    this._worldNameToContext.clear();
    this._serializationSandbox = null;

    if (this._browsingContext === this._frameTree._rootBrowsingContext && this._browsingContext.parent &&
        dw.document.isUncommittedInitialDocument) {
      this._contextsOfGlobal = null;
      this._commitInitialBlank();
      return;
    }

    this._createWorldContext('', 'main');
    const made = {innerWindowId: dw.windowGlobalChild.innerWindowId, document: dw.document, scriptsRun: 0};
    this._contextsOfGlobal = made;
    for (const [name, world] of this._frameTree._isolatedWorlds) {
      if (name)
        this._createIsolatedContext(name);
      const executionContext = this._worldNameToContext.get(name);
      this._addBindings(executionContext, world);
      this._runInitScripts(executionContext, world, made);
    }

    this._commitInitialBlank();
  }

  _onGlobalCreated() {
    const dw = this.domWindow();
    const made = this._contextsOfGlobal;
    if (!made || !dw || !dw.windowGlobalChild || !this._worldNameToContext.has('') ||
        made.innerWindowId !== dw.windowGlobalChild.innerWindowId || made.document !== dw.document ||
        made.scriptsRun !== 0) {
      this._onGlobalObjectCleared();
      return;
    }
    traceFrameTree('frame-tree', 'contexts kept for their window', {
      frameId: this._frameId,
      innerWindowId: made.innerWindowId,
      worlds: [...this._worldNameToContext.keys()],
    });
    for (const [name, world] of this._frameTree._isolatedWorlds) {
      let executionContext = this._worldNameToContext.get(name);
      if (!executionContext) {
        executionContext = this._createIsolatedContext(name);
        this._addBindings(executionContext, world);
      }
      this._runInitScripts(executionContext, world, made);
    }
    this._commitInitialBlank();
  }

  _addBindings(executionContext, world) {
    for (const [name, script] of world._bindings)
      executionContext.addBinding(name, script);
  }

  _runInitScripts(executionContext, world, made) {
    for (const script of world._scriptsToEvaluateOnNewDocument) {
      made.scriptsRun++;
      executionContext.evaluateScriptSafely(script);
    }
  }

  _commitInitialBlank() {
    const url = this.domWindow().location?.href;
    if (url === 'about:blank' && !this._url) {
      this._url = url;
      this._frameTree.emit(FrameTree.Events.NavigationCommitted, this);
    }
  }

  mainExecutionContext() {
    return this._worldNameToContext.get('');
  }

  textInputProcessor() {
    if (!this._textInputProcessor) {
      this._textInputProcessor = Cc["@mozilla.org/text-input-processor;1"].createInstance(Ci.nsITextInputProcessor);
    }
    this._textInputProcessor.beginInputTransactionForTests(this.docShell().DOMWindow);
    return this._textInputProcessor;
  }

  pendingNavigationId() {
    return this._pendingNavigationId;
  }

  lastCommittedNavigationId() {
    return this._lastCommittedNavigationId;
  }

  docShell() {
    return this._browsingContext.docShell;
  }

  domWindow() {
    return this.docShell()?.domWindow;
  }

  name() {
    const frameElement = this.domWindow()?.frameElement;
    let name = '';
    if (frameElement)
      name = frameElement.getAttribute('name') || frameElement.getAttribute('id') || '';
    return name;
  }

  parentFrame() {
    return this._parentFrame;
  }

  id() {
    return this._frameId;
  }

  url() {
    return this._url;
  }

}

function _debuggerId(workerDebugger) {
  try {
    return workerDebugger.id || '';
  } catch (e) {
    return '';
  }
}

class Worker {
  constructor(frame, workerDebugger, workerId) {
    this._frame = frame;
    this._workerId = workerId || helper.generateId();
    this._workerDebugger = workerDebugger;

    workerDebugger.initialize('resource://gre/modules/juggler/content/WorkerMain.js');

    this._channel = new SimpleChannel(`content::worker[${this._workerId}]`, 'worker-' + this._workerId);
    this._channel.setTransport({
      sendMessage: obj => workerDebugger.postMessage(JSON.stringify(obj)),
      dispose: () => {},
    });
    this._workerDebuggerListener = {
      QueryInterface: ChromeUtils.generateQI([Ci.nsIWorkerDebuggerListener]),
      onMessage: msg => void this._channel._onMessage(JSON.parse(msg)),
      onClose: () => void this._channel.dispose(),
      onError: (filename, lineno, message) => {
        dump(`WARNING: Error in worker: ${message} @${filename}:${lineno}\n`);
      },
    };
    workerDebugger.addListener(this._workerDebuggerListener);
  }

  channel() {
    return this._channel;
  }

  frame() {
    return this._frame;
  }

  id() {
    return this._workerId;
  }

  url() {
    return this._workerDebugger.url;
  }

  dispose() {
    this._channel.dispose();
    this._workerDebugger.removeListener(this._workerDebuggerListener);
  }
}

function channelId(channel) {
  if (channel instanceof Ci.nsIIdentChannel) {
    const identChannel = channel.QueryInterface(Ci.nsIIdentChannel);
    return String(identChannel.channelId);
  }
  return helper.generateId();
}


