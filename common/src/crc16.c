#include "crc16.h"

uint16_t crc16_ccitt_update(uint16_t crc, const uint8_t *data, size_t len) {
    if ((data == NULL) || (len == 0U)) {
        return crc;
    }

    for (size_t i = 0U; i < len; ++i) {
        crc = (uint16_t)((unsigned int)crc ^ ((unsigned int)data[i] << 8U));
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            if ((crc & 0x8000U) != 0U) {
                crc = (uint16_t)(((unsigned int)crc << 1U) ^ 0x1021U);
            } else {
                crc = (uint16_t)((unsigned int)crc << 1U);
            }
        }
    }
    return crc;
}

uint16_t crc16_ccitt(const uint8_t *data, size_t len) {
    return crc16_ccitt_update(CRC16_CCITT_INIT, data, len);
}
