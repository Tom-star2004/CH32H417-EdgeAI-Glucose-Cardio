#include "onenet.h"

extern void app_background_service(void);
__attribute__((weak)) void app_display_service(void);
extern uint32_t board_millis(void);

#define ONENET_UART_WAIT_MAX 100000UL
#define ONENET_BG_SERVICE_INTERVAL_MS 50UL

static volatile uint8_t s_onenet_ready = 0U;
static uint8_t s_onenet_skip_logged = 0U;

void app_display_service(void)
{
    app_background_service();
}

static uint8_t onenet_uart_wait_flag(uint16_t flag)
{
    uint32_t timeout = ONENET_UART_WAIT_MAX;

    while (USART_GetFlagStatus(USART3, flag) == RESET)
    {
        if (timeout == 0UL)
        {
            return 0U;
        }
        timeout--;
    }

    return 1U;
}

static void onenet_wait_ms(uint16_t delay_ms)
{
    uint32_t start_ms = board_millis();
    uint32_t last_bg_ms = start_ms;

    while ((uint32_t)(board_millis() - start_ms) < (uint32_t)delay_ms)
    {
        uint32_t now_ms;

        app_display_service();
        now_ms = board_millis();
        if ((uint32_t)(now_ms - last_bg_ms) >= ONENET_BG_SERVICE_INTERVAL_MS)
        {
            app_background_service();
            last_bg_ms = now_ms;
        }
        Delay_Ms(1);
    }
}

char string1[] = "AT+RST\r\n";
char string2[] = "AT+CWMODE=1\r\n";
char string3[] = "AT+CWDHCP=1,1\r\n";
char string4[] = "AT+CWJAP=\"" WIFI_SSID "\",\"" WIFI_PASS "\"\r\n";
char string5[] =
"AT+MQTTUSERCFG=0,1,\"" ONENET_DEV_ID "\",\"" ONENET_PRO_ID "\","
"\"" ONENET_AUTH_INFO "\",0,0,\"\"\r\n";
char string6[] = "AT+MQTTCONN=0,\"mqtts.heclouds.com\",1883,1\r\n";
char string7[] = "AT+MQTTSUB=0,\"$sys/" ONENET_PRO_ID "/" ONENET_DEV_ID "/thing/property/set\",1\r\n";

void esp_init()
{
    ESP_SendString(string1);  Delay_Ms(2500);
    ESP_SendString(string2);  Delay_Ms(500);
    ESP_SendString(string3);  Delay_Ms(500);
    ESP_SendString(string4);  Delay_Ms(6000);
    ESP_SendString(string5);  Delay_Ms(500);
   // ESP_SendString(string6);  Delay_Ms(1500);
   // ESP_SendString(string7);  Delay_Ms(1200);


}


void ESP_SendString(char *str)
{
    while (*str)
    {
        if (onenet_uart_wait_flag(USART_FLAG_TXE) == 0U)
        {
            printf("[ONENET] USART3 TXE timeout\r\n");
            return;
        }
        USART_SendData(USART3, (uint8_t)*str++);
        Delay_Us(80);
    }

    if (onenet_uart_wait_flag(USART_FLAG_TC) == 0U)
    {
        printf("[ONENET] USART3 TC timeout\r\n");
    }
}

static void onenet_discard_uart3_rx(void)
{
    while (USART_GetFlagStatus(USART3, USART_FLAG_RXNE) != RESET)
    {
        (void)USART_ReceiveData(USART3);
    }
}

static void onenet_send_cmd_simple(const char *tag, const char *cmd, uint16_t delay_ms)
{
    printf("[ONENET-TX:%s]\r\n", tag);
    ESP_SendString((char *)cmd);
    ESP_SendString("\r\n");
    onenet_wait_ms(delay_ms);
    onenet_discard_uart3_rx();
}

static void onenet_post_payload_escaped(const char *payload)
{
    char topic[128];
    char cmd[512];

    if (s_onenet_ready == 0U)
    {
        if (s_onenet_skip_logged == 0U)
        {
            printf("[ONENET] upload skipped: MQTT not connected\r\n");
            s_onenet_skip_logged = 1U;
        }
        return;
    }

    sprintf(topic, ONENET_TOPIC_PROP_POST, ONENET_PRO_ID, ONENET_DEV_ID);
    sprintf(cmd, "AT+MQTTPUB=0,\"%s\",\"%s\",0,0\r\n", topic, payload);
    ESP_SendString(cmd);
    onenet_wait_ms(1000);
}

static void onenet_publish_raw(const char *topic, const char *payload, uint16_t delay_ms)
{
    char cmd[220];
    unsigned int payload_len;

    if (s_onenet_ready == 0U)
    {
        if (s_onenet_skip_logged == 0U)
        {
            printf("[ONENET] upload skipped: MQTT not connected\r\n");
            s_onenet_skip_logged = 1U;
        }
        return;
    }

    if (topic == NULL || payload == NULL)
    {
        return;
    }

    payload_len = (unsigned int)strlen(payload);
    sprintf(cmd, "AT+MQTTPUBRAW=0,\"%s\",%u,0,0\r\n", topic, payload_len);
    ESP_SendString(cmd);
    onenet_wait_ms(150);
    ESP_SendString((char *)payload);
    onenet_wait_ms(delay_ms);
}

void OneNET_Init(void)
{
    char cmd[512];

    s_onenet_ready = 0U;
    s_onenet_skip_logged = 0U;

    USART_ITConfig(USART3, USART_IT_RXNE, DISABLE);
    onenet_discard_uart3_rx();

    onenet_send_cmd_simple("RST", "AT+RST", 2000);
    onenet_send_cmd_simple("CWMODE", "AT+CWMODE=1", 500);
    onenet_send_cmd_simple("CWDHCP", "AT+CWDHCP=1,1", 500);

    sprintf(cmd, "AT+CWJAP=\"%s\",\"%s\"", WIFI_SSID, WIFI_PASS);
    onenet_send_cmd_simple("CWJAP", cmd, 5000);

    sprintf(cmd, "AT+MQTTUSERCFG=0,1,\"%s\",\"%s\",\"%s\",0,0,\"\"",
            ONENET_DEV_ID, ONENET_PRO_ID, ONENET_AUTH_INFO);
    onenet_send_cmd_simple("MQTTUSERCFG", cmd, 1000);

    sprintf(cmd, "AT+MQTTCONN=0,\"%s\",%d,1", ONENET_BROKER, ONENET_PORT);
    onenet_send_cmd_simple("MQTTCONN", cmd, 4000);

    sprintf(cmd, "AT+MQTTSUB=0,\"$sys/%s/%s/thing/property/set\",1",
            ONENET_PRO_ID, ONENET_DEV_ID);
    printf("[ONENET-TX:MQTTSUB]\r\n");
    ESP_SendString(cmd);
    ESP_SendString("\r\n");
    USART_ITConfig(USART3, USART_IT_RXNE, ENABLE);
    s_onenet_ready = 1U;
    s_onenet_skip_logged = 0U;
    onenet_wait_ms(500);
    printf("[ONENET] init command sequence done, upload enabled\r\n");
}

void OneNET_PostProperty(const char* msg_id, const char* prop_name, int value)
{
    char payload[128];

    sprintf(payload, "{\\\"id\\\":\\\"%s\\\"\\,\\\"params\\\":{\\\"%s\\\":{\\\"value\\\":%d}}}",
            msg_id, prop_name, value);
    onenet_post_payload_escaped(payload);
}

void OneNET_PostProperty_Float_RAW(const char* msg_id, const char* prop_name, float value)
{
    char payload[200];

    sprintf(payload, "{\\\"id\\\":\\\"%s\\\"\\,\\\"params\\\":{\\\"%s\\\":{\\\"value\\\":%.2f}}}",
            msg_id, prop_name, value);

    printf("[FLOAT-PUB] payload=%s\r\n", payload);
    onenet_post_payload_escaped(payload);
}

void OneNET_PostProperty_String(const char* msg_id, const char* prop_name, const char *value)
{
    char payload[260];

    if (value == NULL)
    {
        value = "";
    }

    sprintf(payload, "{\\\"id\\\":\\\"%s\\\"\\,\\\"params\\\":{\\\"%s\\\":{\\\"value\\\":\\\"%s\\\"}}}",
            msg_id, prop_name, value);
    onenet_post_payload_escaped(payload);
}

void OneNET_PostAllProperties(const char* msg_id,
                              float glucose, float temp,
                              int hr, int spo2, int cardio)
{
    char payload[400];

    sprintf(payload,
            "{\\\"id\\\":\\\"%s\\\"\\,\\\"params\\\":{"
            "\\\"blood_sugar\\\":{\\\"value\\\":%.2f}\\,"
            "\\\"temp\\\":{\\\"value\\\":%.2f}\\,"
            "\\\"heart_rate\\\":{\\\"value\\\":%d}\\,"
            "\\\"spO2\\\":{\\\"value\\\":%d}\\,"
            "\\\"cardio_state\\\":{\\\"value\\\":%d}}}",
            msg_id, glucose, temp, hr, spo2, cardio);
    onenet_post_payload_escaped(payload);
}

void OneNET_PostSetReply(const char *msg_id, int code, const char *msg)
{
    char topic[128];
    char payload[220];

    if (msg_id == NULL || msg_id[0] == '\0')
    {
        msg_id = "0";
    }
    if (msg == NULL)
    {
        msg = "";
    }

    sprintf(topic, ONENET_TOPIC_PROP_SET_REPLY, ONENET_PRO_ID, ONENET_DEV_ID);
    sprintf(payload, "{\"id\":\"%s\",\"code\":%d,\"msg\":\"%s\"}",
            msg_id, code, msg);
    onenet_publish_raw(topic, payload, 500);
}
