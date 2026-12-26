/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

"use strict";

// Stealthfox [B299] [B301]: the births of the events of one stroke (one type(), one mouse path, one click) of a
// client that sends every command at its own planned instant and does not wait for the replies, and the order in which
// the input of one page is delivered.
//
// Under load the engine's reply, and the delivery itself, come late. The client no longer waits, so what reaches the
// page must not slip with the engine: the events of a stroke are born where the client's own plan puts them, however
// late they are delivered. There is no shared clock with the client (it may be on another machine): the plan comes as
// offsets, `at` (ms from the start of the stroke) on each command, with the `stroke` they belong to and the session's
// drawn system `latency`.
//
//   - the FIRST event of a stroke fixes the anchor: it is born `latency` ms before its delivery, as today;
//   - the event i is born at anchor + at_i;
//   - delivered late (birth_i + latency has passed): it goes out at once and declares birth_i, so the page reads
//     the birth of the plan, the handler comes late and the time the page reads does not;
//   - delivered early: it waits until birth_i + latency, and is then born at birth_i whatever the timer did (a timer
//     that came late only moves the handler: the engine is given the instant birth_i, never a distance from "now");
//   - an event that would wait more than MAX_EARLY_WAIT_MS (a mistaken `at`) goes out at that deadline, born
//     `latency` ms before it, so a birth is never left in the future;
//   - a birth is never in the future, never before the previous birth of the page, and a new stroke never starts
//     before the last birth of the page;
//   - an event that found its document not yet taking the input of a user waits for it (held()): no birth of the
//     page lies before the instant the parent learned that it does, not even by `latency`, and the stroke moves as a
//     whole, so its events keep the distances of the plan. A birth is therefore read from the plan when it is needed,
//     not fixed when the command arrives.
//
// ORDER. An early event waits, so a later command could overtake it. Every input command of the page
// (tagged with a stroke or not: the keys, insertText, the mouse, the wheel) enters the page's gate on arrival, in the
// order of arrival, and passes it only after the one before it has passed: a keyup never overtakes its waiting keydown,
// a mousemove never the one before it, a new stroke never the tail of the previous one, an untagged insertText never a
// key that waits. The caller releases its ticket (release(), in a finally) as soon as it is past the gate, before it
// hands the event over and before any wait for an answer, so the gate holds nothing for a reply.
//
// Without `stroke` and `at` (a client that sends and waits) a command only keeps its place in the order; when nothing
// before it waits, mustWait() is false and it goes on in the turn it arrived, as before.
//
// The gate lives in the parent process, one instance per page: every input command passes it there, and every birth is
// decided there, the mouse's and the wheel's by the engine as it sends them, the keys' and insertText's by
// jugglerKeyBirth, right before they are sent to the content process (PageHandler._keyBirth). One order of births per
// window (StealthInputEventBirth.h) holds the two together. Only the current stroke is kept: a new stroke replaces it,
// and a ticket drops its predecessor when it is released, so the memory does not grow.

// The longest an event waits for its instant. An event is early by the jitter of the client's timer; a wait of seconds
// is a mistaken `at`, and the chain of inputs of the page must not stand still for it.
const MAX_EARLY_WAIT_MS = 10000;

export class StrokeBirth {
  /**
   * @param {{now: function(): number, sleep: function(number): Promise}} clock
   *   now(): a monotonic clock, in ms. sleep(ms): resolves after ms, on a timer of the chrome (never of a page).
   */
  constructor({now, sleep}) {
    this._now = now;
    this._sleep = sleep;
    this._stroke = undefined;
    this._plan = null;            // {anchor} of the current stroke, shared by its events: moving it moves them all
    this._floor = -Infinity;      // the instant the last wait for a document to take the input of a user ended
    this._last = -Infinity;       // the last birth planned for this page, whatever the stroke
    this._settled = -Infinity;    // the last birth of an event that waited at the gate and has passed it
    this._declared = -Infinity;   // the last birth of a stroke that has been declared to the engine
    this._tail = null;            // the last ticket entered
  }

  /**
   * A command arrives: it takes its place in the order of the page, and, when it carries `stroke` and a usable `at`,
   * its birth. Always a ticket. Call it before the first await of the command.
   */
  enter({stroke, at, latency} = {}) {
    const tagged = stroke !== undefined && stroke !== null && typeof at === 'number' && Number.isFinite(at);
    const systemLatency = typeof latency === 'number' && Number.isFinite(latency) && latency > 0 ? latency : 0;
    let plan = null;
    let offset = 0;
    if (tagged) {
      const planned = at > 0 ? at : 0;
      if (stroke !== this._stroke) {
        // A new stroke: the first event is born `latency` before its delivery, and never before the last birth.
        this._stroke = stroke;
        this._plan = {anchor: Math.max(this._now() - systemLatency, this._last, this._floor) - planned};
      }
      plan = this._plan;
      // Never before the previous birth of the page. (Never in the future either: an event that is early waits for
      // birth + latency in due(), and the engine holds a birth to the present.)
      offset = Math.max(plan.anchor + planned, this._last) - plan.anchor;
      this._last = plan.anchor + offset;
    }
    const ticket = new StrokeTicket(this, tagged, plan, offset, systemLatency, this._tail);
    this._tail = ticket;
    return ticket;
  }
}

class StrokeTicket {
  constructor(owner, tagged, plan, offset, systemLatency, previous) {
    this._owner = owner;
    this.tagged = tagged;
    this._plan = plan;
    this._offset = offset;
    this._systemLatency = systemLatency;
    this._previous = previous && !previous._released ? previous : null;
    this._released = false;
    this._resolveReleased = null;
    this._whenReleased = null;
  }

  get _birth() {
    return this._plan ? this._plan.anchor + this._offset : 0;
  }

  // The instant before which the command is not handed over; 0 when it has none.
  _dueAt() {
    if (this.tagged)
      return this._birth + this._systemLatency;
    const floor = this._owner._floor;
    return floor > -Infinity ? floor + this._systemLatency : 0;
  }

  // Moves the plan of the stroke forward when it would put this event before a wait that has ended, or before a birth
  // that the engine has already been given. (Not before the births of the events that are only past the gate: they are
  // still to be delivered, and each reads the plan when it is its turn.)
  _keepAfter() {
    if (!this.tagged)
      return;
    const low = Math.max(this._owner._floor, this._owner._declared);
    const early = low - this._birth;
    if (early > 0) {
      this._plan.anchor += early;
      this._owner._last = Math.max(this._owner._last, this._birth);
    }
  }

  // The instant the client's plan gives the event; null for a command with no stroke.
  born() {
    return this.tagged ? this._birth : null;
  }

  // Must the command wait before it is handed over: something before it has not passed the gate, or it is early.
  mustWait() {
    if (this._previous && !this._previous._released)
      return true;
    this._keepAfter();
    return this._dueAt() - this._owner._now() > 0;
  }

  // The command waited for its document to take the input of a user, and the parent learned at `open` that it does.
  held(open) {
    this._owner._floor = Math.max(this._owner._floor, open);
    this._keepAfter();
  }

  // Resolves once the command may be handed over: the ones before it have passed, and its instant has come.
  async due() {
    while (this._previous && !this._previous._released)
      await this._previous._releasePromise();
    this._previous = null;
    const owner = this._owner;
    this._keepAfter();
    const early = this._dueAt() - owner._now();
    if (early > 0) {
      const anchor = this._plan?.anchor;
      await owner._sleep(Math.min(early, MAX_EARLY_WAIT_MS));
      // A plan that was moved while this waited is not a mistaken `at`: the command is asked again before it goes out.
      if (this.tagged && this._plan.anchor === anchor && this._dueAt() > owner._now()) {
        // The deadline came before its instant: it goes out now and is born `latency` before now, never before the
        // last event that went out. A birth is not left in the future.
        const planned = this._birth;
        const birth = Math.max(owner._now() - this._systemLatency, owner._settled, owner._declared, owner._floor);
        this._offset = birth - this._plan.anchor;
        if (owner._last === planned)
          owner._last = birth;
      }
    }
    if (this.tagged)
      owner._settled = Math.max(owner._settled, this._birth);
  }

  // The birth to declare to the engine as the event goes out: an instant on the clock of the parent (ms since its
  // creation, ChromeUtils.now()), never a distance from "now", which a pause before the engine reads it would move. The
  // birth of the plan for a command of a stroke; `latency` before now for any other, 0 (none) with no latency.
  birthToDeclare(latency) {
    if (!this.tagged)
      return this.birthBefore(latency);
    this._keepAfter();
    this._owner._declared = Math.max(this._owner._declared, this._birth);
    return this._birth;
  }

  // The instant `latency` ms before now, never before the end of a wait; 0 (no birth) with no latency.
  birthBefore(latency) {
    return latency > 0 ? Math.max(this._owner._now() - latency, this._owner._floor) : 0;
  }

  // The command is past the gate: the next one may pass. Idempotent; the caller calls it in a finally.
  release() {
    if (this._released)
      return;
    this._released = true;
    this._previous = null;
    if (this._resolveReleased)
      this._resolveReleased();
  }

  _releasePromise() {
    if (!this._whenReleased)
      this._whenReleased = new Promise(resolve => { this._resolveReleased = resolve; });
    return this._whenReleased;
  }
}
