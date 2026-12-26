/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

/* STEALTH-HOOK(fingerprint/webrtc/declared-network)
 *
 * The definitions nICEr is built with: USE_RFC_3489_BACKWARDS_COMPATIBLE and USE_STUN_PEDANTIC. The source is
 * third_party/nICEr/nicer.gyp, target `nicer`, the `defines` list (lines 118-131) and, again, the `OS == "win"` condition
 * (lines 175-185).
 *
 * Why: our units call the nICEr library, so they must read its headers as the library is compiled:
 * USE_RFC_3489_BACKWARDS_COMPATIBLE adds declarations to stun.h, and where a definition of the library changes a structure,
 * a unit without it reads the fields that follow at another offset.
 *
 * Use: every unit of ours that includes a header of nICEr includes this one first, before every header of nICEr. Never in
 * a file of Mozilla, and never in a file compiled by the `nicer` target.
 */

#ifndef nr_stealth_nicer_config_h__
#define nr_stealth_nicer_config_h__

#if defined(_STUN_H) || defined(_stun_msg_h) || defined(_stun_build_h) || \
    defined(_stun_client_ctx_h)
#  error "nr_stealth_nicer_config.h must be included before every header of nICEr: one that depends on these definitions is already included"
#endif

#ifndef USE_RFC_3489_BACKWARDS_COMPATIBLE
#  define USE_RFC_3489_BACKWARDS_COMPATIBLE
#endif

#ifndef USE_STUN_PEDANTIC
#  define USE_STUN_PEDANTIC
#endif

#endif  // nr_stealth_nicer_config_h__
