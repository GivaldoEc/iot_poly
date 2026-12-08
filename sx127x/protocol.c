#include <errno.h>
#include <stdatomic.h>
#include <string.h>

#include "checksum/crc16_ccitt.h"
#include "protocol.h"

static atomic_uchar nodeID;

void id_set(uint8_t id)
{
    atomic_store(&nodeID, id);
}

int code_mess(const p_message *message, uint8_t *frame, size_t frame_capacity)
{
    if (message->payload_size > PROTOCOL_PAYLOAD_MAX) {
        return -EMSGSIZE;
    }

    size_t body_size = PROTOCOL_HEADER_SIZE + message->payload_size;
    size_t frame_size = body_size + PROTOCOL_CRC_SIZE;
    if (frame_capacity < frame_size) {
        return -ENOBUFS;
    }

    frame[0] = message->senderID;
    frame[1] = message->receiverID;
    frame[2] = message->msgType;
    frame[3] = message->remainingHop;
    memcpy(&frame[4], message->repID, sizeof(message->repID));
    frame[PROTOCOL_HEADER_SIZE - 1] = message->payload_size;
    memcpy(&frame[PROTOCOL_HEADER_SIZE], message->payload, message->payload_size);

    uint16_t crc = crc16_ccitt_false_calc(frame, body_size);
    frame[body_size] = (uint8_t)(crc >> 8);
    frame[body_size + 1] = (uint8_t)crc;

    return (int)frame_size;
}

int decode_mess(const uint8_t *frame, size_t frame_size, p_message *message)
{
    if (frame_size < PROTOCOL_HEADER_SIZE + PROTOCOL_CRC_SIZE) {
        return -EMSGSIZE;
    }

    uint8_t payload_size = frame[PROTOCOL_HEADER_SIZE - 1];
    size_t body_size = PROTOCOL_HEADER_SIZE + payload_size;
    if (payload_size > PROTOCOL_PAYLOAD_MAX ||
        frame_size != body_size + PROTOCOL_CRC_SIZE) {
        return -EMSGSIZE;
    }

    uint16_t received_crc = ((uint16_t)frame[body_size] << 8) | frame[body_size + 1];
    if (received_crc != crc16_ccitt_false_calc(frame, body_size)) {
        return -EBADMSG;
    }

    *message = (p_message){
        .senderID = frame[0],
        .receiverID = frame[1],
        .msgType = frame[2],
        .remainingHop = frame[3],
        .payload_size = payload_size,
    };
    memcpy(message->repID, &frame[4], sizeof(message->repID));
    memcpy(message->payload, &frame[PROTOCOL_HEADER_SIZE], payload_size);
    return 0;
}

static int send_message(netdev_t *dev, const p_message *message, uint8_t *frame,
                        int *encoded_size)
{
    int frame_size = code_mess(message, frame, PROTOCOL_FRAME_MAX);
    if (frame_size < 0) {
        return frame_size;
    }

    iolist_t iolist = {
        .iol_base = frame,
        .iol_len = (size_t)frame_size,
    };

    *encoded_size = frame_size;
    return dev->driver->send(dev, &iolist);
}

int sender(netdev_t *dev, const uint8_t *payload, size_t payload_size,
           uint8_t receiverID)
{
    if (payload_size > PROTOCOL_PAYLOAD_MAX) {
        return -EMSGSIZE;
    }
    if (payload_size && !payload) {
        return -EINVAL;
    }

    p_message message = {
        .senderID = atomic_load(&nodeID),
        .receiverID = receiverID,
        .remainingHop = PROTOCOL_REPEATER_COUNT,
        .payload_size = (uint8_t)payload_size,
        .msgType = 0x10,
    };
    if (payload_size) {
        memcpy(message.payload, payload, payload_size);
    }

    uint8_t frame[PROTOCOL_FRAME_MAX];
    int encoded_size;
    return send_message(dev, &message, frame, &encoded_size);
}

int repeater(netdev_t *dev, const p_message *message,
             uint8_t forwarded_frame[PROTOCOL_FRAME_MAX])
{
    uint8_t local_id = atomic_load(&nodeID);
    if (local_id == 0 || local_id == UINT8_MAX) {
        return -EINVAL;
    }
    if (message->receiverID == local_id || message->senderID == local_id ||
        message->remainingHop == 0 ||
        message->remainingHop > PROTOCOL_REPEATER_COUNT ||
        memchr(message->repID, local_id, sizeof(message->repID))) {
        return 0;
    }

    size_t index = PROTOCOL_REPEATER_COUNT - message->remainingHop;
    if (message->repID[index] != 0) {
        return 0;
    }

    p_message forwarded = *message;
    forwarded.repID[index] = local_id;
    forwarded.remainingHop--;
    int encoded_size;
    int result = send_message(dev, &forwarded, forwarded_frame, &encoded_size);
    return result < 0 ? result : encoded_size;
}
