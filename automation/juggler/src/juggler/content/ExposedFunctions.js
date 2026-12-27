/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

"use strict";

// THE FUNCTIONS A CLIENT EXPOSES TO A PAGE.
//
// The function the page sees is made here, on the privileged side, and exported to the page: to the page it is a
// native function (`toString` says so, and it leaves no frame in a stack). No JavaScript of ours runs in the page's
// world. The promise a call returns and the errors it raises are made with the page's ORIGINAL constructors, which
// the Xray gives, never with what the page has put in their place.
//
// Arguments are read here as Playwright's `serializeAsCallArgument` reads them - the same properties in the same
// order, so the page's own getters, `toJSON` and proxy traps run as they would for Playwright - but with the
// builtins of this side: a builtin the page redefined is not called with our objects, and receives nothing.
//
// What leaves is the shape the client reads (`parse_value`); what comes back is the shape its `serialize_argument`
// writes, made into objects of the page.

class ExposedFunctions {
  // The typed arrays the protocol names, with the letters it names them by.
  static typedArrays = [
    ['i8', 'Int8Array'], ['ui8', 'Uint8Array'], ['ui8c', 'Uint8ClampedArray'], ['i16', 'Int16Array'],
    ['ui16', 'Uint16Array'], ['i32', 'Int32Array'], ['ui32', 'Uint32Array'], ['f32', 'Float32Array'],
    ['f64', 'Float64Array'], ['bi64', 'BigInt64Array'], ['bui64', 'BigUint64Array'],
  ];

  constructor(context, emit) {
    this._context = context;
    this._global = context._contextGlobal;  // the world the functions live in
    this._window = context._domWindow;      // where its DOM classes are
    this._emit = emit;
    this._names = new Map();  // name -> the token of the function now under it
    this._calls = new Map();  // seq -> the page's {resolve, reject}
    this._lastSeq = 0;
    this._disposed = false;
  }

  add(name) {
    const token = Symbol(name);
    this._names.set(name, token);
    // The `length` of an exported function is the number of formal parameters of this one, and a rest parameter is one
    // of them (ExportHelpers.cpp takes its arity), so none is declared and the arguments are read from `arguments`.
    // A method, so the exported function is no constructor and has no `prototype`.
    const self = this;
    const {call} = {
      call() {
        return self._call(name, token, [...arguments]);
      },
    };
    // Exported on an object of its own, which gives the function its name, then ASSIGNED on the global, as
    // Playwright does: the property has the descriptor of an assignment.
    const holder = Cu.createObjectIn(this._global);
    const exported = Cu.exportFunction(call, holder, {defineAs: name, allowCrossOriginArguments: true});
    try {
      Cu.waiveXrays(this._global)[name] = Cu.waiveXrays(exported);
    } catch (e) {}
  }

  remove(name) {
    if (!this._names.delete(name))
      return;
    try {
      delete Cu.waiveXrays(this._global)[name];
    } catch (e) {}
  }

  dispose() {
    this._disposed = true;
    this._calls.clear();
  }

  // The client's answer to a call: a value, or the error the call rejects with.
  deliver(seq, result, error) {
    const call = this._calls.get(seq);
    if (!call)
      return;  // answered already, or its document is gone
    this._calls.delete(seq);
    try {
      if (error) {
        // The page's own Error with the name and message of the client's, and no stack of ours.
        const rejection = new this._global.Error(error.message);
        this._define(rejection, 'name', error.name);
        call.reject(rejection);
        return;
      }
      let value;
      try {
        value = this._build(result, new Map());
      } catch (e) {
        call.reject(this._asPageError(e));
        return;
      }
      call.resolve(value);
    } catch (e) {}  // the document is on its way out: nobody is waiting
  }

  _call(name, token, args) {
    const global = this._global;
    if (this._names.get(name) !== token)
      throw new global.Error(`binding "${name}" has been removed`);
    let wired;
    try {
      wired = args.map(arg => this._serialize(Cu.waiveXrays(arg), {visited: new Map(), lastId: 0}) || {v: 'null'});
    } catch (e) {
      throw this._asPageError(e);
    }
    // Built through the Xray, the promise is the page's and the executor runs here, as Firefox's own actors build
    // the promises they give a page. An exported executor would be refused the resolving functions of this side.
    // The document is gone: nobody will answer, and nothing is said of the call.
    if (this._disposed)
      return new global.Promise(() => {});
    const seq = ++this._lastSeq;
    const promise = new global.Promise((resolve, reject) => {
      this._calls.set(seq, {resolve, reject});
    });
    this._emit({executionContextId: this._context._id, name, seq, args: wired, address: this._address()});
    return promise;
  }

  _address() {
    try {
      return String(this._window?.location.href || '');
    } catch (e) {
      return '';
    }
  }

  // What reaching into the page threw goes back as it is when it is the page's own. An error of this side (a
  // builtin applied to the page's object) becomes the page's, of the same kind.
  _asPageError(error) {
    if (!(error instanceof Error))
      return error;
    const kinds = ['TypeError', 'RangeError', 'InternalError', 'SyntaxError', 'ReferenceError'];
    return new this._global[kinds.includes(error.name) ? error.name : 'Error'](error.message);
  }

  // Another origin's object (a window, a location): the page reads nothing of it, so nothing is read here either.
  _isForeign(value) {
    return Cu.isRemoteProxy(value) ||
        !Cu.getObjectPrincipal(this._global).subsumesConsideringDomain(Cu.getObjectPrincipal(value));
  }

  // `value instanceof realm[name]`: the walk of instanceof, from the constructor the page cannot replace.
  _isA(value, realm, name) {
    const prototype = Cu.waiveXrays(realm[name].prototype);
    for (let current = Object.getPrototypeOf(value); current; current = Object.getPrototypeOf(current)) {
      if (current === prototype)
        return true;
    }
    return false;
  }

  // As Playwright's `isDate`, `isRegExp`, ...: the instance check, then the tag, and no throw.
  _is(value, realm, name) {
    try {
      return this._isA(value, realm, name) || Object.prototype.toString.call(value) === `[object ${name}]`;
    } catch (e) {
      return false;
    }
  }

  _isError(value) {
    try {
      return this._isA(value, this._global, 'Error') || (!!value && Object.getPrototypeOf(value)?.name === 'Error');
    } catch (e) {
      return false;
    }
  }

  // `serialize`: a DOM object is named, everything else is read. `undefined` for a function, which has no value.
  _serialize(value, visitor) {
    if (value && typeof value === 'object' && this._window && !this._isForeign(value)) {
      for (const name of ['Window', 'Document', 'Node']) {
        if (this._isA(value, this._window, name))
          return {s: `ref: <${name}>`};
      }
    }
    return this._inner(value, visitor);
  }

  _inner(value, visitor) {
    switch (typeof value) {
      case 'symbol':
      case 'undefined':
        return {v: 'undefined'};
      case 'boolean':
        return {b: value};
      case 'string':
        return {s: value};
      case 'bigint':
        return {bi: String(value)};
      case 'number':
        if (Object.is(value, -0))
          return {v: '-0'};
        return Number.isFinite(value) ? {n: value} : {v: String(value)};
    }
    if (value === null)
      return {v: 'null'};
    if (this._isForeign(value)) {
      if (typeof value === 'function')
        return undefined;
      const seen = visitor.visited.get(value);
      if (seen)
        return {ref: seen};
      visitor.visited.set(value, ++visitor.lastId);
      return {o: [], id: visitor.lastId};
    }
    if (this._isError(value)) {
      // The reads of Playwright, in its order.
      const first = value.stack;
      const stack = first?.startsWith(value.name + ': ' + value.message) ?
          value.stack : `${value.name}: ${value.message}\n${value.stack}`;
      return {e: {n: String(value.name), m: String(value.message), s: String(stack)}};
    }
    if (this._is(value, this._global, 'Date')) {
      // What Playwright's server makes of it: `new Date(<what toJSON said>)`, the epoch for an invalid date.
      const json = value.toJSON();
      const time = new Date(json === null ? 0 : json).getTime();
      return {d: new Date(Number.isNaN(time) ? 0 : time).toJSON()};
    }
    if (this._window && this._is(value, this._window, 'URL'))
      return {u: String(value.toJSON())};
    if (this._is(value, this._global, 'RegExp'))
      return {r: {p: String(value.source), f: String(value.flags)}};
    for (const [k, name] of ExposedFunctions.typedArrays) {
      if (this._is(value, this._global, name))
        return {ta: {b: this._base64(value), k}};
    }
    if (this._is(value, this._global, 'ArrayBuffer'))
      return {ab: {b: this._base64(Cu.waiveXrays(new this._global.Uint8Array(value)))}};
    const seen = visitor.visited.get(value);
    if (seen)
      return {ref: seen};
    if (Array.isArray(value)) {
      const id = ++visitor.lastId;
      visitor.visited.set(value, id);
      const a = [];
      for (let i = 0; i < value.length; ++i)
        a.push(this._serialize(value[i], visitor) || {v: 'null'});
      return {a, id};
    }
    if (typeof value !== 'object')
      return undefined;  // a function
    const id = ++visitor.lastId;
    visitor.visited.set(value, id);
    const o = [];
    for (const name of Object.keys(value)) {
      let item;
      try {
        item = value[name];
      } catch (e) {
        continue;
      }
      // A key `__proto__` is read like the others and left out, as Playwright's server drops it: what it holds is
      // numbered apart, so that nothing kept can point at what was dropped.
      const dropped = name === '__proto__';
      const apart = dropped ? {visited: new Map(visitor.visited), lastId: visitor.lastId} : visitor;
      // Playwright's injected script gives a `toJSON` method as an empty object with id 0, outside the numbering.
      const wired = name === 'toJSON' && typeof item === 'function' ?
          {o: [], id: 0} : this._serialize(item, apart) || {v: 'undefined'};
      if (!dropped)
        o.push({k: name, v: wired});
    }
    let wrapper;
    try {
      if (o.length === 0 && value.toJSON && typeof value.toJSON === 'function')
        wrapper = {value: value.toJSON()};
    } catch (e) {}
    if (wrapper)
      return this._inner(wrapper.value, visitor);
    return {o, id};
  }

  // The bytes of a typed array, read with the getters of this side: nothing the page put on the prototype is called.
  _base64(array) {
    const prototype = Object.getPrototypeOf(Uint8Array.prototype);
    const read = name => Object.getOwnPropertyDescriptor(prototype, name).get.call(array);
    const bytes = Cu.waiveXrays(new this._global.Uint8Array(read('buffer'), read('byteOffset'), read('byteLength')));
    let binary = '';
    for (let i = 0; i < bytes.length; i++)
      binary += String.fromCharCode(bytes[i]);
    return btoa(binary);
  }

  _bytes(base64) {
    const binary = atob(base64);
    const buffer = new this._global.ArrayBuffer(binary.length);
    const view = Cu.waiveXrays(new this._global.Uint8Array(buffer));
    for (let i = 0; i < binary.length; i++)
      view[i] = binary.charCodeAt(i);
    return buffer;
  }

  // The value of an answer, made of the page's own objects: what Playwright's `parseEvaluationResultValue` makes.
  _build(spec, refs) {
    const global = this._global;
    if (spec === null || typeof spec !== 'object')
      return spec;
    if ('ref' in spec)
      return refs.get(spec.ref);
    if ('v' in spec)
      return {null: null, NaN, Infinity, '-Infinity': -Infinity, '-0': -0}[spec.v];  // "undefined" is not there
    if ('d' in spec)
      return new global.Date(spec.d);
    if ('u' in spec)
      return new this._window.URL(spec.u);
    if ('bi' in spec)
      return BigInt(spec.bi);
    if ('r' in spec)
      return new global.RegExp(spec.r.p, spec.r.f);
    if ('e' in spec) {
      const error = new global.Error(spec.e.m);
      this._define(error, 'name', spec.e.n);
      this._define(error, 'stack', spec.e.s);
      return error;
    }
    if ('ta' in spec) {
      const [, name] = ExposedFunctions.typedArrays.find(([k]) => k === spec.ta.k);
      return new global[name](this._bytes(spec.ta.b));
    }
    if ('ab' in spec)
      return this._bytes(spec.ab.b);
    if ('a' in spec) {
      const array = new global.Array();
      refs.set(spec.id, array);
      spec.a.forEach((item, index) => this._define(array, index, this._build(item, refs)));
      return array;
    }
    if ('o' in spec) {
      const object = new global.Object();
      refs.set(spec.id, object);
      for (const {k, v} of spec.o) {
        if (k !== '__proto__')
          this._define(object, k, this._build(v, refs));
      }
      return object;
    }
    return spec;
  }

  // Defined, never assigned: an assignment would run a setter the page put on a prototype.
  _define(target, key, value) {
    Object.defineProperty(Cu.waiveXrays(target), key, {value, writable: true, enumerable: true, configurable: true});
  }
}

// Export to the global, where Runtime.js reads it.
globalThis.ExposedFunctions = ExposedFunctions;
