#ifndef EDGELINK_CRC16_H
#define EDGELINK_CRC16_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CRC16_CCITT_INIT 0xFFFFU

/**
 * Incremental CRC16-CCITT-FALSE (poly=0x1021, init=0xFFFF, no reflection, xorout=0x0000).
 */
uint16_t crc16_ccitt_update(uint16_t crc, const uint8_t *data, size_t len);

/**
 * One-shot CRC16-CCITT-FALSE.
 * Standard check vector: crc16_ccitt("123456789", 9) == 0x29B1.
 */
uint16_t crc16_ccitt(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* EDGELINK_CRC16_H */
