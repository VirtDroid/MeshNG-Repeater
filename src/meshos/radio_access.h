// MeshNG — read the coding rate and header-CRC flag of the last received frame.
//
// Two facts make this possible without touching upstream:
//   * upstream's variants/<board>/target.cpp defines `RADIO_CLASS radio = new Module(...)`
//     as a global object with external linkage;
//   * SX126x::readRegister() is public.
//
// CustomSX1262Wrapper keeps its PhysicalLayer* protected, so this goes through
// the concrete radio instead of subclassing the wrapper.  If upstream ever
// renames or hides that global, the build fails at link time with an undefined
// symbol - a loud failure, not a silent behaviour change.

#pragma once

#include <helpers/radiolib/CustomSX1262.h>

// Defined in upstream/variants/heltec_v4/target.cpp; declared here rather than
// patched into upstream's target.h.
extern CustomSX1262 radio;

namespace meshng {

// CR as announced by the LoRa header (5..8), or 0 when unavailable.
//
// Read straight from the SX126x register instead of calling
// SX126x::getLoRaRxHeaderInfo(): that helper does
//   SPIgetRegValue(0x0749, 6, 4) >> 4
// but SPIgetRegValue() only masks, it does not shift, so the extra ">> 4"
// turned every real value (1..4) into 0.  Register 0x0749 bits 4-6 hold the
// CR *index*: 1 = 4/5, 2 = 4/6, 3 = 4/7, 4 = 4/8, hence "+ 4".
inline int readRxCodingRate(bool* crc_ok = nullptr) {
  uint8_t v = 0;
  if (radio.readRegister(RADIOLIB_SX126X_REG_LORA_RX_CODING_RATE, &v, 1) != RADIOLIB_ERR_NONE) {
    if (crc_ok) *crc_ok = true;
    return 0;
  }
  int idx = (v >> 4) & 0x07;

  if (crc_ok) {
    uint8_t c = 0;
    if (radio.readRegister(RADIOLIB_SX126X_REG_FREQ_ERROR_RX_CRC, &c, 1) != RADIOLIB_ERR_NONE) {
      *crc_ok = true;
    } else {
      *crc_ok = ((c >> 4) & 0x01) != 0;
    }
  }

  if (idx < 1 || idx > 4) return 0;      // not a valid CR index
  return idx + 4;                        // 1->5 (4/5) ... 4->8 (4/8)
}

}  // namespace meshng
