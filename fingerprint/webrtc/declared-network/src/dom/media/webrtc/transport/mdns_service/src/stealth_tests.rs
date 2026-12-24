/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// STEALTH-HOOK(fingerprint/webrtc/declared-network)
//
// The responder started on the loopback, as the parent starts it (the declared address is not the host's, so the loopback is the
// interface given): its join of our group and the multicast interface it sets on its socket (MDNSService::start) are what bring a
// query it sends back to its own socket, which answers it for a name it registered. Without them the query leaves on the default
// multicast route and the name is not resolved (on Linux a join on 127.0.0.1 hears nothing without the interface).

use super::*;
use std::ffi::c_void;
use std::os::raw::c_char;
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread;
use std::time;
use uuid::Uuid;

static OWN_NAME_RESOLVED: AtomicBool = AtomicBool::new(false);

unsafe extern "C" fn own_name_resolved(_: *const c_void, _: *const c_char, _: *const c_char) -> () {
    OWN_NAME_RESOLVED.store(true, Ordering::SeqCst);
}

unsafe extern "C" fn own_name_timedout(_: *const c_void, _: *const c_char) -> () {}

#[test]
fn stealth_responder_on_the_loopback_hears_its_own_query() {
    let mut service = MDNSService::new();
    let addr = "127.0.0.1".parse().unwrap();
    service.start(vec![addr]).unwrap();

    let hostname = Uuid::new_v4().as_hyphenated().to_string() + ".local";
    service.register_hostname(&hostname, "192.168.44.9");
    let callback = Callback {
        data: 0 as *const c_void,
        resolved: own_name_resolved,
        timedout: own_name_timedout,
    };
    service.query_hostname(callback, &hostname);

    let start = time::Instant::now();
    while !OWN_NAME_RESOLVED.load(Ordering::SeqCst) && start.elapsed() < time::Duration::from_secs(3) {
        thread::sleep(time::Duration::from_millis(10));
    }
    service.stop();
    assert!(
        OWN_NAME_RESOLVED.load(Ordering::SeqCst),
        "the query of the responder did not come back to its own socket"
    );
}

// On the loopback stealth_speak_through_first sets it on the socket, joins our group there and hands an empty list to the join
// loop of MDNSService::start, so the mDNS group is never joined; an empty list sets nothing.
#[test]
fn stealth_the_first_interface_of_the_list_is_the_one_set_on_the_socket() {
    let loopback: std::net::Ipv4Addr = "127.0.0.1".parse().unwrap();

    let socket = std::net::UdpSocket::bind((loopback, 0)).unwrap();
    let given = stealth_interface::stealth_speak_through_first(&socket, vec![loopback]);
    assert!(given.is_empty());
    assert_eq!(socket2::SockRef::from(&socket).multicast_if_v4().unwrap(), loopback);
    // a second join of a group is refused: ours is joined, the mDNS one is not
    assert!(socket.join_multicast_v4(&stealth_interface::STEALTH_LOOPBACK_GROUP, &loopback).is_err());
    assert!(socket.join_multicast_v4(&std::net::Ipv4Addr::new(224, 0, 0, 251), &loopback).is_ok());

    // An empty list sets nothing: the socket keeps the default interface.
    let other = std::net::UdpSocket::bind((loopback, 0)).unwrap();
    assert!(stealth_interface::stealth_speak_through_first(&other, Vec::new()).is_empty());
    assert_ne!(socket2::SockRef::from(&other).multicast_if_v4().unwrap(), loopback);
}

// With an interface of the network the list is handed back as it came, its first interface is the one set on the socket, and the
// group is Mozilla's; on the loopback it is ours, on the same port.
#[test]
fn stealth_off_the_loopback_the_group_is_the_mdns_one() {
    let loopback: std::net::Ipv4Addr = "127.0.0.1".parse().unwrap();
    // the address of the host on its default route: connecting a UDP socket sends nothing
    let route = std::net::UdpSocket::bind("0.0.0.0:0").unwrap();
    route.connect("192.0.2.1:9").unwrap();
    let real = match route.local_addr().unwrap().ip() {
        std::net::IpAddr::V4(ip) => ip,
        ip => panic!("not an IPv4 address: {}", ip),
    };
    assert!(!real.is_loopback() && !real.is_unspecified());
    let mdns = std::net::SocketAddr::from(([224, 0, 0, 251], 5353));

    let socket = std::net::UdpSocket::bind("0.0.0.0:0").unwrap();
    let list = vec![real, loopback];
    assert_eq!(stealth_interface::stealth_speak_through_first(&socket, list.clone()), list);
    assert_eq!(socket2::SockRef::from(&socket).multicast_if_v4().unwrap(), real);
    assert_eq!(stealth_interface::stealth_group_of(&socket, mdns), mdns);

    let on_loopback = std::net::UdpSocket::bind((loopback, 0)).unwrap();
    stealth_interface::stealth_speak_through_first(&on_loopback, vec![loopback]);
    let ours = std::net::SocketAddr::from((stealth_interface::STEALTH_LOOPBACK_GROUP, 5353));
    assert_eq!(stealth_interface::stealth_group_of(&on_loopback, mdns), ours);
}

static OTHER_PROGRAM_NAME_RESOLVED: AtomicBool = AtomicBool::new(false);

unsafe extern "C" fn other_program_name_resolved(_: *const c_void, _: *const c_char, _: *const c_char) -> () {
    OTHER_PROGRAM_NAME_RESOLVED.store(true, Ordering::SeqCst);
}

// Another program of the host, in the mDNS group on the loopback, hears nothing of the responder while it registers a name and
// resolves it. Positive control, and the end of the listening: the packet the test sends to the group once the name is resolved,
// which arrives after whatever the responder had sent there.
#[test]
fn stealth_responder_on_the_loopback_sends_nothing_to_the_mdns_group() {
    let loopback: std::net::Ipv4Addr = "127.0.0.1".parse().unwrap();
    let mdns = std::net::Ipv4Addr::new(224, 0, 0, 251);

    let listener = socket2::Socket::new(socket2::Domain::IPV4, socket2::Type::DGRAM, None).unwrap();
    listener.set_reuse_address(true).unwrap();
    #[cfg(not(target_os = "windows"))]
    listener.set_reuse_port(true).unwrap();
    let any = std::net::SocketAddr::from(([0, 0, 0, 0], 5353));
    listener.bind(&socket2::SockAddr::from(any)).unwrap();
    let listener = std::net::UdpSocket::from(listener);
    listener.join_multicast_v4(&mdns, &loopback).unwrap();
    listener.set_read_timeout(Some(time::Duration::from_secs(3))).unwrap();

    let mut service = MDNSService::new();
    service.start(vec![loopback]).unwrap();
    let label = Uuid::new_v4().as_hyphenated().to_string();
    let hostname = label.clone() + ".local";
    service.register_hostname(&hostname, "192.168.44.9");
    let callback = Callback {
        data: 0 as *const c_void,
        resolved: other_program_name_resolved,
        timedout: own_name_timedout,
    };
    service.query_hostname(callback, &hostname);
    let start = time::Instant::now();
    while !OTHER_PROGRAM_NAME_RESOLVED.load(Ordering::SeqCst) && start.elapsed() < time::Duration::from_secs(3) {
        thread::sleep(time::Duration::from_millis(10));
    }
    service.stop();
    assert!(OTHER_PROGRAM_NAME_RESOLVED.load(Ordering::SeqCst), "the responder did not resolve its own name");

    let sentinel = Uuid::new_v4().as_hyphenated().to_string();
    let sender = std::net::UdpSocket::bind((loopback, 0)).unwrap();
    socket2::SockRef::from(&sender).set_multicast_if_v4(&loopback).unwrap();
    sender.set_multicast_loop_v4(true).unwrap();
    sender.send_to(sentinel.as_bytes(), (mdns, 5353)).unwrap();

    let mut buffer = [0u8; 9_000];
    let mut of_the_responder = 0;
    loop {
        let (amt, _) = listener
            .recv_from(&mut buffer)
            .expect("the listener did not hear the packet the test sent to the group");
        let datagram = &buffer[..amt];
        if datagram == sentinel.as_bytes() {
            break;
        }
        if datagram.windows(label.len()).any(|bytes| bytes == label.as_bytes()) {
            of_the_responder += 1;
        }
    }
    assert_eq!(of_the_responder, 0, "the responder sent its name to the mDNS group on the loopback");
}
