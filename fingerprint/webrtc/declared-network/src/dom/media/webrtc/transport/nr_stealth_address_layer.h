/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network): the declared address of a PeerConnection's UDP socket, as an NSPR
 * I/O layer. Only <stdint.h> here: netwerk includes this header, and it does not build nICEr. */

#ifndef nr_stealth_address_layer_h__
#define nr_stealth_address_layer_h__

#include <stdint.h>

struct PRFileDesc;

namespace mozilla {

/* R3 (nr_stealth_network.h) on a UDP socket that is not bound yet, whoever owns it. `aContext` is the browser context of
 * the PeerConnection the socket belongs to, -1 when it was never said.
 *
 * The layer takes the bind: the wildcard and the loopback go down as they are; the declared address (the declared IPv4, or
 * the IPv6 of the exit of the context) is bound as the wildcard of its family on the same port, and a port another socket
 * holds is replaced by the next one; any other address is refused (PR_ADDRESS_NOT_AVAILABLE_ERROR), so that no socket is
 * ever bound to an address of the host. Once bound to the declared address, the socket reports it with its port, and a
 * datagram to or from another socket of this browser at that address travels on the loopback.
 *
 * A layer already on the socket stays under this one. False when the layer cannot be pushed: the socket must not be
 * bound. Any thread; sendto and recvfrom run on the socket thread. */
bool StealthPushAddressLayer(PRFileDesc* aFd, int64_t aContext);

}  // namespace mozilla

#endif  // nr_stealth_address_layer_h__
