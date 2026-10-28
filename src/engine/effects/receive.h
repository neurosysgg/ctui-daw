#ifndef DAW_RECEIVE_H
#define DAW_RECEIVE_H

#include "engine/device.h"

/* daw.receive (session 91; FL's routes, Bitwig's Audio Receiver): another
 * track's audio summed into this chain -- its sidechain input, keyed as
 * any device's (a track post FX or post mixer), at a gain. What an FL
 * insert routed to two buses becomes: one its parent, the other a
 * Receive at the start of the second one's chain. Its input not routed
 * (or the gain at -70 dB, silence), io is left as it is; the gain glides
 * as an effect's knobs do. */

enum { RECEIVE_GAIN, RECEIVE_PARAMS };

extern const DAW_DEVICE_TYPE daw_receive_type;

#endif
