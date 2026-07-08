#ifndef VOICE_MODULE_H
#define VOICE_MODULE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_CMD_INIT_DONE = 0x58U,
    VOICE_CMD_GLUCOSE_LOW = 0x5EU,
    VOICE_CMD_GLUCOSE_HIGH = 0x5FU,
    VOICE_CMD_REPORT_APP = 0x60U,
    VOICE_CMD_GLUCOSE_NORMAL = 0x61U,
    VOICE_CMD_CARDIO_NORMAL = 0x62U,
    VOICE_CMD_CARDIO_ABNORMAL = 0x63U
} voice_cmd_t;

void voice_module_init(void);
void voice_module_send(voice_cmd_t cmd);
void voice_module_process(void);
void voice_module_rx_byte(uint8_t data);

#ifdef __cplusplus
}
#endif

#endif /* VOICE_MODULE_H */
