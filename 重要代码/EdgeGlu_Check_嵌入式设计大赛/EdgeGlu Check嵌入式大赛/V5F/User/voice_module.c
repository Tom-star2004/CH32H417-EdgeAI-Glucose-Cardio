#include "voice_module.h"

#include "board_config.h"
#include "debug.h"

#define VOICE_FRAME_LEN  5U
#define VOICE_FRAME_HEAD0 0xAAU
#define VOICE_FRAME_HEAD1 0x55U
#define VOICE_FRAME_TYPE  0xFFU
#define VOICE_FRAME_TAIL  0xFBU
#define VOICE_UART_WAIT_MAX 100000UL
#define VOICE_TX_QUEUE_SIZE 8U
#define VOICE_TX_GAP_MS 3500U

static uint8_t s_rx_frame[VOICE_FRAME_LEN];
static uint8_t s_rx_pos = 0U;
static volatile uint8_t s_tx_queue[VOICE_TX_QUEUE_SIZE];
static volatile uint8_t s_tx_head = 0U;
static volatile uint8_t s_tx_tail = 0U;
static uint32_t s_tx_next_ms = 0U;

static uint8_t voice_time_due(uint32_t now, uint32_t due)
{
    return ((int32_t)(now - due) >= 0) ? 1U : 0U;
}

static uint8_t voice_cmd_valid(uint8_t cmd)
{
    return ((cmd == (uint8_t)VOICE_CMD_INIT_DONE) ||
            (cmd == (uint8_t)VOICE_CMD_GLUCOSE_LOW) ||
            (cmd == (uint8_t)VOICE_CMD_GLUCOSE_HIGH) ||
            (cmd == (uint8_t)VOICE_CMD_REPORT_APP) ||
            (cmd == (uint8_t)VOICE_CMD_GLUCOSE_NORMAL) ||
            (cmd == (uint8_t)VOICE_CMD_CARDIO_NORMAL) ||
            (cmd == (uint8_t)VOICE_CMD_CARDIO_ABNORMAL)) ? 1U : 0U;
}

static uint8_t voice_uart_wait_flag(uint16_t flag)
{
    uint32_t timeout = VOICE_UART_WAIT_MAX;

    while (USART_GetFlagStatus(USART2, flag) == RESET)
    {
        if (timeout == 0UL)
        {
            return 0U;
        }
        timeout--;
    }

    return 1U;
}

static void voice_module_send_frame(uint8_t cmd)
{
    const uint8_t frame[VOICE_FRAME_LEN] = {
        VOICE_FRAME_HEAD0,
        VOICE_FRAME_HEAD1,
        VOICE_FRAME_TYPE,
        cmd,
        VOICE_FRAME_TAIL
    };
    uint8_t i;

    for (i = 0U; i < VOICE_FRAME_LEN; i++)
    {
        if (voice_uart_wait_flag(USART_FLAG_TXE) == 0U)
        {
            printf("[VOICE-TX] timeout before byte %u cmd=0x%02X\r\n",
                   (unsigned)i,
                   (unsigned)cmd);
            return;
        }
        USART_SendData(USART2, frame[i]);
    }

    if (voice_uart_wait_flag(USART_FLAG_TC) == 0U)
    {
        printf("[VOICE-TX] complete timeout cmd=0x%02X\r\n", (unsigned)cmd);
    }
}

void voice_module_init(void)
{
    s_rx_pos = 0U;
    s_tx_head = 0U;
    s_tx_tail = 0U;
    s_tx_next_ms = 0U;
    voice_module_send(VOICE_CMD_INIT_DONE);
}

void voice_module_send(voice_cmd_t cmd)
{
    uint8_t cmd_byte = (uint8_t)cmd;
    uint8_t next;

    if (voice_cmd_valid(cmd_byte) == 0U)
    {
        return;
    }

    next = (uint8_t)((s_tx_head + 1U) % VOICE_TX_QUEUE_SIZE);
    if (next == s_tx_tail)
    {
        printf("[VOICE-TX] queue full, drop cmd=0x%02X\r\n", (unsigned)cmd_byte);
        return;
    }

    s_tx_queue[s_tx_head] = cmd_byte;
    s_tx_head = next;
}

void voice_module_process(void)
{
    uint8_t cmd;
    uint32_t now;

    if (s_tx_head == s_tx_tail)
    {
        return;
    }

    now = board_millis();
    if ((s_tx_next_ms != 0U) && (voice_time_due(now, s_tx_next_ms) == 0U))
    {
        return;
    }

    cmd = s_tx_queue[s_tx_tail];
    s_tx_tail = (uint8_t)((s_tx_tail + 1U) % VOICE_TX_QUEUE_SIZE);
    voice_module_send_frame(cmd);
    s_tx_next_ms = board_millis() + VOICE_TX_GAP_MS;
}

void voice_module_rx_byte(uint8_t data)
{
    if ((s_rx_pos == 0U) && (data != VOICE_FRAME_HEAD0))
    {
        return;
    }

    if ((s_rx_pos == 1U) && (data != VOICE_FRAME_HEAD1))
    {
        s_rx_pos = (data == VOICE_FRAME_HEAD0) ? 1U : 0U;
        return;
    }

    s_rx_frame[s_rx_pos++] = data;

    if (s_rx_pos < VOICE_FRAME_LEN)
    {
        return;
    }

    if ((s_rx_frame[0] == VOICE_FRAME_HEAD0) &&
        (s_rx_frame[1] == VOICE_FRAME_HEAD1) &&
        (s_rx_frame[2] == VOICE_FRAME_TYPE) &&
        (s_rx_frame[4] == VOICE_FRAME_TAIL) &&
        (voice_cmd_valid(s_rx_frame[3]) != 0U))
    {
        printf("[VOICE-RX] cmd=0x%02X\r\n", s_rx_frame[3]);
    }

    s_rx_pos = 0U;
}
