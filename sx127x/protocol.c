#include <errno.h>
#include <stdatomic.h>
#include <string.h>

#include "checksum/crc16_ccitt.h"
#include "protocol.h"

/* Local node identifier, stored atomically for concurrent access */
static atomic_uchar nodeID;


/* Set the local node identifier */
void id_set(uint8_t id)
{
    atomic_store(&nodeID, id);
}


/* Encode a protocol message into a byte frame with a CRC-16 checksum */
int code_mess(const p_message *message, uint8_t *frame, size_t frame_capacity)
{
    /* Validate the payload size */
    if (message->payload_size > PROTOCOL_PAYLOAD_MAX) {
        return -EMSGSIZE;
    }

    /* Compute the body and total frame sizes, including the CRC */
    size_t body_size = PROTOCOL_HEADER_SIZE + message->payload_size;
    size_t frame_size = body_size + PROTOCOL_CRC_SIZE;

    /* Check whether the output buffer can hold the entire frame */
    if (frame_capacity < frame_size) {
        return -ENOBUFS;
    }

    /* Serialize the protocol header */
    frame[0] = message->senderID;
    frame[1] = message->receiverID;
    frame[2] = message->msgType;
    frame[3] = message->remainingHop;
    memcpy(&frame[4], message->repID, sizeof(message->repID));
    frame[PROTOCOL_HEADER_SIZE - 1] = message->payload_size;

    /* Append the payload after the header */
    memcpy(&frame[PROTOCOL_HEADER_SIZE], message->payload, message->payload_size);

    /* Compute the CRC-16/CCITT-FALSE over the header and payload */
    uint16_t crc = crc16_ccitt_false_calc(frame, body_size);

    /* Append the CRC to the frame in big-endian byte order */
    frame[body_size] = (uint8_t)(crc >> 8);
    frame[body_size + 1] = (uint8_t)crc;

    return (int)frame_size;
}



/* Decode a received byte frame and verify its integrity using CRC-16 */
int decode_mess(const uint8_t *frame, size_t frame_size, p_message *message)
{
    /* Check whether the frame contains at least the header and CRC */
    if (frame_size < PROTOCOL_HEADER_SIZE + PROTOCOL_CRC_SIZE) {
        return -EMSGSIZE;
    }

    /* Extract the payload size and validate the expected frame length */
    uint8_t payload_size = frame[PROTOCOL_HEADER_SIZE - 1];
    size_t body_size = PROTOCOL_HEADER_SIZE + payload_size;
    if (payload_size > PROTOCOL_PAYLOAD_MAX ||
        frame_size != body_size + PROTOCOL_CRC_SIZE) {
        return -EMSGSIZE;
    }

    /* Extract the received CRC and reject corrupted frames */
    uint16_t received_crc = ((uint16_t)frame[body_size] << 8) | frame[body_size + 1];
    if (received_crc != crc16_ccitt_false_calc(frame, body_size)) {
        return -EBADMSG;
    }

    /* Reconstruct the protocol header fields */
    *message = (p_message){
        .senderID = frame[0],
        .receiverID = frame[1],
        .msgType = frame[2],
        .remainingHop = frame[3],
        .payload_size = payload_size,
    };

    /* Extract the repeater history and payload */
    memcpy(message->repID, &frame[4], sizeof(message->repID));
    memcpy(message->payload, &frame[PROTOCOL_HEADER_SIZE], payload_size);

    return 0;
}


/* Encode and transmit a protocol message through the network device */
static int send_message(netdev_t *dev, const p_message *message, uint8_t *frame,
                        int *encoded_size)
{
    /* Encode the message and propagate encoding errors */
    int frame_size = code_mess(message, frame, PROTOCOL_FRAME_MAX);
    if (frame_size < 0) {
        return frame_size;
    }

    /* Prepare the I/O list required by the RIOT network device driver */
    iolist_t iolist = {
        .iol_base = frame,
        .iol_len = (size_t)frame_size,
    };

    /* Store the encoded frame size and initiate transmission */
    *encoded_size = frame_size;
    return dev->driver->send(dev, &iolist);
}


/* Create and transmit a new message to a destination node */
int sender(netdev_t *dev, const uint8_t *payload, size_t payload_size,
           uint8_t receiverID)
{
    /* Validate the payload size and pointer */
    if (payload_size > PROTOCOL_PAYLOAD_MAX) {
        return -EMSGSIZE;
    }
    if (payload_size && !payload) {
        return -EINVAL;
    }

    /* Initialize the message with the local node ID and maximum hop count */
    p_message message = {
        .senderID = atomic_load(&nodeID),
        .receiverID = receiverID,
        .remainingHop = PROTOCOL_REPEATER_COUNT,
        .payload_size = (uint8_t)payload_size,
        .msgType = 0x10,
    };

    /* Copy the application payload into the protocol message */
    if (payload_size) {
        memcpy(message.payload, payload, payload_size);
    }

    /* Allocate the frame buffer and transmit the message */
    uint8_t frame[PROTOCOL_FRAME_MAX];
    int encoded_size;
    return send_message(dev, &message, frame, &encoded_size);
}


/* Forward a received message if the local node is eligible to repeat it */
int repeater(netdev_t *dev, const p_message *message,
             uint8_t forwarded_frame[PROTOCOL_FRAME_MAX])
{
    /* Retrieve and validate the local node identifier */
    uint8_t local_id = atomic_load(&nodeID);
    if (local_id == 0 || local_id == UINT8_MAX) {
        return -EINVAL;
    }

    /*
     * Do not forward the message if:
     * - The local node is the sender or the intended receiver.
     * - The remaining hop count has reached zero.
     * - The remaining hop count exceeds the protocol limit.
     * - The local node is already in the repeater history.
     */
    if (message->receiverID == local_id || message->senderID == local_id ||
        message->remainingHop == 0 ||
        message->remainingHop > PROTOCOL_REPEATER_COUNT ||
        memchr(message->repID, local_id, sizeof(message->repID))) {
        return 0;
    }

    /* Determine the next repeater slot based on the number of consumed hops */
    size_t index = PROTOCOL_REPEATER_COUNT - message->remainingHop;

    /* Reject forwarding if the expected repeater slot is already occupied */
    if (message->repID[index] != 0) {
        return 0;
    }

    /* Copy the original message to preserve its contents */
    p_message forwarded = *message;

    /* Update the repeater history and decrement the remaining hop count */
    forwarded.repID[index] = local_id;
    forwarded.remainingHop--;

    /* Encode the updated message, recompute its CRC, and transmit it */
    int encoded_size;
    int result = send_message(dev, &forwarded, forwarded_frame, &encoded_size);

    /* Return the encoded frame size or propagate the transmission error */
    return result < 0 ? result : encoded_size;
}