#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#include "net/netdev.h"

#define PROTOCOL_REPEATER_COUNT  (5U)
#define PROTOCOL_PAYLOAD_MAX     (30U)
#define PROTOCOL_HEADER_SIZE     (5U + PROTOCOL_REPEATER_COUNT)
#define PROTOCOL_CRC_SIZE        (2U)
#define PROTOCOL_FRAME_MAX       (PROTOCOL_HEADER_SIZE + PROTOCOL_PAYLOAD_MAX + \
                                  PROTOCOL_CRC_SIZE)

typedef struct p_message {
    uint8_t senderID;
    uint8_t receiverID;
    uint8_t msgType;
    uint8_t remainingHop;
    uint8_t repID[PROTOCOL_REPEATER_COUNT];
    uint8_t payload_size;
    uint8_t payload[PROTOCOL_PAYLOAD_MAX];
} p_message;

/* Sets the local ID used by sender() and repeater(). */
void id_set(uint8_t id);

/* Returns the encoded byte count or a negative errno value. */
int code_mess(const p_message *message, uint8_t *frame, size_t frame_capacity);

/* Decodes a complete frame. Returns 0 or a negative errno value. */
int decode_mess(const uint8_t *frame, size_t frame_size, p_message *message);

/* Builds a frame using the local ID and returns the radio driver's send result. */
int sender(netdev_t *dev, const uint8_t *payload, size_t payload_size, uint8_t receiverID);

/* Forwards a decoded message without modifying it. Configure a local ID
 * from 1 to 254 first. Returns 0 if skipped, a negative error on failure,
 * or the encoded size on success, with the sent frame in forwarded_frame.
 */
int repeater(netdev_t *dev, const p_message *message, uint8_t forwarded_frame[PROTOCOL_FRAME_MAX]);

#endif
