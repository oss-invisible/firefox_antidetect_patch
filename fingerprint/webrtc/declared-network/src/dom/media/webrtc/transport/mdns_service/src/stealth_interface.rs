/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The multicast interface of the responder's socket (MDNSService::start).
//
// The responder joins the group on the interfaces it is given and speaks through the first of them: a query it sends
// would otherwise leave on the default multicast route and never come back to its own socket, which is how it answers a
// name it registered (on Linux a join on 127.0.0.1 hears nothing without it). IP_MULTICAST_IF and the joins of the group
// are independent options of the socket, so it is set as the list goes into the join loop, which takes it whole and
// untouched.

use std::net::{Ipv4Addr, UdpSocket};

pub fn stealth_speak_through_first(socket: &UdpSocket, addrs: Vec<Ipv4Addr>) -> Vec<Ipv4Addr> {
    if let Some(addr) = addrs.first() {
        if let Err(err) = socket2::SockRef::from(socket).set_multicast_if_v4(addr) {
            warn!("Could not send multicast through interface: {:?}: {}", addr, err);
        }
    }
    addrs
}
