/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network): the socket of a PeerConnection, R3. */

#ifndef nr_stealth_socket_h__
#define nr_stealth_socket_h__

#include <memory>

#include "nr_socket_prsock.h"
#include "nr_stealth_network.h"

namespace mozilla {

/* Mozilla's NrSocket, made by NrSocketBase::CreateSocket in its place (a PeerConnection of the parent process, and the
 * gtests). The address of a host candidate is declared, not the host's (R3): the kernel socket is bound to the wildcard of
 * its family and the socket reports the declared address with the port it holds; the address layer over it
 * (nr_stealth_address_layer.h) reaches another socket of this browser at a declared address on the loopback. Everything
 * else is Mozilla's own method, called. */
class StealthNrSocket : public NrSocket {
 public:
  /* `aConfig`: the proxy config of the PeerConnection, read by create for the UDP proxy (network/proxy-udp). */
  explicit StealthNrSocket(const std::shared_ptr<NrSocketProxyConfig>& aConfig = nullptr) { mProxyConfig = aConfig; }

  /* Mozilla's create, given the wildcard of a declared address's family with the same port; then my_addr_ is the declared
   * address with the bound port, and a declared UDP socket gets the address layer and is registered as one of ours, as the
   * last step. A bind the system refuses because the port is not available is R_ALREADY (the caller takes the next port),
   * not R_INTERNAL. */
  int create(nr_transport_addr* addr) override;
  /* The port registered by create is removed. */
  void close() override;

 protected:
  ~StealthNrSocket() override = default;

 private:
  uint16_t mOwnPort = 0;
};

}  // namespace mozilla

#endif  // nr_stealth_socket_h__
