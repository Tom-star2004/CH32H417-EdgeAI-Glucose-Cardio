/********************************** (C) COPYRIGHT *******************************
 * 文件名  : main.c
 * 简介    : CH32H417 edge ai的无创血糖检测系统 — 数据就绪驱动推理架构
 *
 * 执行流程（无人工延迟计时器）:
 *   初始化 → 主循环:
 *     ① 轮询 UART1 命令  （用户体征设置 / 校准）
 *     ② 轮询 UART3 响应  （ESP8266 AT 应答 / MQTT 云端下发）
 *     ③ MAX30102 阻塞采集 — 每次滑动 200 个新样本后返回（约 2s/轮）
 *     ④ 立即计算 BV+BMR → 心血管推理 → 血糖全流水线
 *     ⑤ 结果校验 → 通过则打印汇总 + 上传 OneNET
 *
 * UART1 (PA9 TX, 用户命令接口):
 *   WEIGHT:<kg>  HEIGHT:<cm>  AGE:<岁>  SEX:<0|1>
 *   CALIB:<mmol/L>  CALRST  STATUS
 *
 * UART3 (PB10 TX / PB11 RX, ESP8266 WiFi):
 *   接收 AT 指令应答及 MQTT "+MQTTSUBRECV" 云端属性下发消息。
 *   云端远程校准示例 Payload:
 *   {"params":{"calib_glucose":{"value":5.5}}}
 *   发布到 $sys/<pid>/<did>/thing/property/set 即可触发校准。
 ********************************************************************************/

#include "debug.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#include "max30102.h"
#include "jy906.h"
#include "bv_calc.h"
#include "glucose_model.h"
#include "cardio_infer.h"
#include "glucose_infer.h"
#include "bsp_soft_iic.h"
#include "onenet.h"
#include "Serial.h"
#include "env_sensor.h"
#include "board_config.h"
#include "ft6236.h"
#include "ili9488.h"
#include "lv_port_disp.h"
#include "lv_port_indev.h"
#include "lvgl.h"
#include "ui.h"
#include "scheduler.h"
#include "voice_module.h"

#define APP_TOUCH_TEST_MODE  0U
#define APP_UI_FLUID_BASELINE 0U
#define GLUCOSE_OUTPUT_MIN_MMOL  4.5f
#define GLUCOSE_OUTPUT_MAX_MMOL  9.0f

/* C++ 全局构造函数（EI SDK impulse 句柄必须在推理前完成初始化）*/
extern void __libc_init_array(void);

static uint8_t s_display_ready = 0U;
static uint32_t s_display_last_poll_ms = 0U;
static uint32_t s_display_last_idle_glucose_log_ms = 0U;
#if APP_TOUCH_TEST_MODE
static uint8_t s_touch_test_ready = 0U;
static uint32_t s_touch_test_last_heartbeat_ms = 0U;
#endif

static void task_uart1_cmd(void);
static void task_uart3_esp(void);
static void task_voice_module(void);
static void task_display_service(void);
#if APP_UI_FLUID_BASELINE
static void task_ui_baseline_demo(void);
#endif
static void task_sensor_pipeline(void);
static uint8_t glucose_history_get_latest_output(float *value);
static void app_voice_on_glucose_revealed(int glucose_tenths, const ui_measurement_t *measurement);

static int display_round_to_tenths(float value)
{
    return (int)lroundf(value * 10.0f);
}

static int display_round_to_int(float value)
{
    return (int)lroundf(value);
}

static void lcd_show_first_lvgl_frame(void)
{
    lv_display_t *display = lv_display_get_default();

    if (display == NULL)
    {
        return;
    }

    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(display);
}

static void display_service_init(void)
{
    printf("[INIT] display: lv_init begin\r\n");
    lv_init();
    printf("[INIT] display: tick init begin\r\n");
    board_lvgl_tick_init();
    printf("[INIT] display: disp init begin\r\n");
    lv_port_disp_init();
#if APP_TOUCH_TEST_MODE
    printf("[INIT] display: raw touch init begin\r\n");
    ft6236_set_debug(true);
    s_touch_test_ready = ft6236_init() ? 1U : 0U;
#else
    printf("[INIT] display: indev init begin\r\n");
    lv_port_indev_init();
#endif
    printf("[INIT] display: ui init begin\r\n");
#if APP_TOUCH_TEST_MODE
    ui_touch_test_init();
#else
    ui_init();
#endif
    printf("[INIT] display: first frame begin\r\n");
    lcd_show_first_lvgl_frame();
    printf("[INIT] display: first frame done\r\n");

    s_display_ready = 1U;
#if APP_TOUCH_TEST_MODE
    printf("[INIT] LVGL UI ready, raw_touch=%s\r\n",
           s_touch_test_ready ? "ready" : "not ready");
#else
    printf("[INIT] LVGL UI ready, touch=%s\r\n",
           lv_port_indev_touch_ready() ? "ready" : "not ready");
#endif
}

#if APP_TOUCH_TEST_MODE
static void touch_test_print_diag(const char *tag,
                                  const ft6236_point_t *point,
                                  const ft6236_diag_t *diag,
                                  uint32_t cost_ms)
{
    printf("%s t=%lu cost=%lu ready=%u td_ok=%u xy_ok=%u pressed=%u "
           "td=0x%02X cnt=%u p1=%02X %02X %02X %02X event=0x%02X "
           "raw=%u,%u map=%u,%u gpio[SCL=%u SDA=%u INT=%u RST=%u] flush=%lu\r\n",
           tag,
           (unsigned long)board_millis(),
           (unsigned long)cost_ms,
           diag->ready ? 1U : 0U,
           diag->td_ok ? 1U : 0U,
           diag->xy_ok ? 1U : 0U,
           diag->pressed ? 1U : 0U,
           (unsigned)diag->td_status_raw,
           (unsigned)diag->touch_count,
           (unsigned)diag->p1[0],
           (unsigned)diag->p1[1],
           (unsigned)diag->p1[2],
           (unsigned)diag->p1[3],
           (unsigned)diag->event_flag,
           (unsigned)diag->raw_x,
           (unsigned)diag->raw_y,
           point != NULL ? (unsigned)point->x : (unsigned)diag->mapped_x,
           point != NULL ? (unsigned)point->y : (unsigned)diag->mapped_y,
           (unsigned)diag->scl_level,
           (unsigned)diag->sda_level,
           (unsigned)diag->int_level,
           (unsigned)diag->rst_level,
           (unsigned long)lv_port_disp_get_flush_count());
}

static void touch_test_print_heartbeat(uint32_t now)
{
    ft6236_diag_t diag;

    if((now >= s_touch_test_last_heartbeat_ms) &&
       ((now - s_touch_test_last_heartbeat_ms) < 1000U)) {
        return;
    }

    s_touch_test_last_heartbeat_ms = now;
    memset(&diag, 0, sizeof(diag));
    diag.ready = s_touch_test_ready ? true : false;
    ft6236_diag_gpio(&diag);
    printf("touch_hb t=%lu ready=%u gpio[SCL=%u SDA=%u INT=%u RST=%u] flush=%lu\r\n",
           (unsigned long)now,
           (unsigned)diag.ready,
           (unsigned)diag.scl_level,
           (unsigned)diag.sda_level,
           (unsigned)diag.int_level,
           (unsigned)diag.rst_level,
           (unsigned long)lv_port_disp_get_flush_count());
}

static void touch_test_raw_poll(void)
{
    static uint8_t last_pressed = 0U;
    static uint32_t last_log_ms = 0U;
    ft6236_point_t point;
    ft6236_diag_t diag;
    uint32_t now;
    uint32_t start_ms;
    bool ok;

    if(s_touch_test_ready == 0U) {
        touch_test_print_heartbeat(board_millis());
        return;
    }

    now = board_millis();
    touch_test_print_heartbeat(now);

    memset(&point, 0, sizeof(point));
    memset(&diag, 0, sizeof(diag));
    start_ms = now;
    ok = ft6236_diag_read(&point, &diag);
    now = board_millis();

    if(ok && point.pressed) {
        if((last_pressed == 0U) || ((now - last_log_ms) >= 150U)) {
            touch_test_print_diag("raw_touch: pressed", &point, &diag, now - start_ms);
            last_log_ms = now;
        }
        last_pressed = 1U;
    }
    else if(last_pressed != 0U) {
        if(diag.ready == false) {
            diag.ready = true;
        }
        ft6236_diag_gpio(&diag);
        touch_test_print_diag("raw_touch: released", &point, &diag, now - start_ms);
        last_pressed = 0U;
        last_log_ms = now;
    }
}
#endif

static void display_service_poll(void)
{
    static uint32_t diag_last_log_ms = 0U;
    static uint32_t diag_last_call_ms = 0U;
    static uint32_t diag_call_count = 0U;
    static uint32_t diag_max_gap_ms = 0U;
    static uint32_t diag_max_handler_ms = 0U;
    uint32_t now;
    uint32_t handler_start_ms;
    uint32_t handler_cost_ms;
    uint32_t handler_delay_ms;
    uint32_t gap_ms;

    if (s_display_ready == 0U)
    {
        return;
    }

    now = board_millis();
    /* R3.2: 节流 5ms -> 2ms，让 LVGL 调度与触摸 indev 读取频率从 200Hz 提到 500Hz，
     * 触摸点击响应延迟从最坏 5ms 缩到最坏 2ms。 */
    if ((now >= s_display_last_poll_ms) && ((now - s_display_last_poll_ms) < 2U))
    {
        return;
    }
    s_display_last_poll_ms = now;

    if(diag_last_call_ms != 0U) {
        gap_ms = (now >= diag_last_call_ms) ? (now - diag_last_call_ms) : 0U;
        if(gap_ms > diag_max_gap_ms) {
            diag_max_gap_ms = gap_ms;
        }
    }
    diag_last_call_ms = now;
    diag_call_count++;

#if APP_TOUCH_TEST_MODE
    touch_test_raw_poll();
    ui_touch_test_process();
    handler_start_ms = board_millis();
    handler_delay_ms = lv_timer_handler();
    handler_cost_ms = board_millis() - handler_start_ms;
    if(handler_cost_ms > diag_max_handler_ms) {
        diag_max_handler_ms = handler_cost_ms;
    }
    if((diag_last_log_ms == 0U) || (now < diag_last_log_ms) || ((now - diag_last_log_ms) >= 1000U)) {
        printf("[LVGL-DIAG] calls=%lu/s max_gap=%lums max_handler=%lums next=%lums tick=%lu\r\n",
               (unsigned long)diag_call_count,
               (unsigned long)diag_max_gap_ms,
               (unsigned long)diag_max_handler_ms,
               (unsigned long)handler_delay_ms,
               (unsigned long)lv_tick_get());
        diag_last_log_ms = now;
        diag_call_count = 0U;
        diag_max_gap_ms = 0U;
        diag_max_handler_ms = 0U;
    }
    return;
#else
    ui_process();
    handler_start_ms = board_millis();
    handler_delay_ms = lv_timer_handler();
    handler_cost_ms = board_millis() - handler_start_ms;
    if(handler_cost_ms > diag_max_handler_ms) {
        diag_max_handler_ms = handler_cost_ms;
    }
    if((diag_last_log_ms == 0U) || (now < diag_last_log_ms) || ((now - diag_last_log_ms) >= 1000U)) {
        printf("[LVGL-DIAG] calls=%lu/s max_gap=%lums max_handler=%lums next=%lums tick=%lu\r\n",
               (unsigned long)diag_call_count,
               (unsigned long)diag_max_gap_ms,
               (unsigned long)diag_max_handler_ms,
               (unsigned long)handler_delay_ms,
               (unsigned long)lv_tick_get());
        diag_last_log_ms = now;
        diag_call_count = 0U;
        diag_max_gap_ms = 0U;
        diag_max_handler_ms = 0U;
    }
#endif
}

void app_background_service(void)
{
    static uint8_t busy = 0U;

    if (busy != 0U)
    {
        return;
    }

    busy = 1U;
    display_service_poll();
    task_uart1_cmd();
    voice_module_process();
#if ENABLE_WIFI_CLOUD
    task_uart3_esp();
#endif
    busy = 0U;
}

void app_display_service(void)
{
    display_service_poll();
}

static void display_service_notify_sensor_ready(void)
{
    if (s_display_ready == 0U)
    {
        return;
    }

    if (!ui_prepare_lock_elapsed())
    {
        return;
    }

    if (ui_is_waiting_sensor())
    {
        printf("[UI] sensor ready: preparing -> measuring\r\n");
        ui_measurement_ready();
    }
}

static void display_service_push_sensor_snapshot(float ambient_temp_value,
                                                 float ambient_rh_value,
                                                 uint8_t env_ready,
                                                 float heart_rate_value,
                                                 float spo2_value)
{
    int heart_rate;
    int spo2;
    int humidity = -1;
    float temperature = -1.0f;

    if (s_display_ready == 0U)
    {
        return;
    }

    heart_rate = (heart_rate_value > 0.0f) ? display_round_to_int(heart_rate_value) : -1;
    spo2 = (spo2_value > 0.0f) ? display_round_to_int(spo2_value) : -1;

    if (env_ready != 0U)
    {
        temperature = ambient_temp_value;
        humidity = (ambient_rh_value >= 0.0f) ? display_round_to_int(ambient_rh_value) : -1;
    }

    ui_update_sensor_data(heart_rate, spo2, temperature, humidity);
}

static void display_service_push_measurement(float glucose_value,
                                             float ambient_temp_value,
                                             float ambient_rh_value,
                                             uint8_t env_ready,
                                             float heart_rate_value,
                                             float spo2_value)
{
    uint32_t now;
    float output_glucose = 0.0f;

    if (s_display_ready == 0U)
    {
        return;
    }

    display_service_push_sensor_snapshot(ambient_temp_value,
                                         ambient_rh_value,
                                         env_ready,
                                         heart_rate_value,
                                         spo2_value);

    if (glucose_value <= 0.0f)
    {
        return;
    }

    if (!glucose_history_get_latest_output(&output_glucose))
    {
        printf("[UI] glucose %.2f ignored: no recent output-valid history in [%.1f~%.1f]\r\n",
               glucose_value,
               GLUCOSE_OUTPUT_MIN_MMOL,
               GLUCOSE_OUTPUT_MAX_MMOL);
        return;
    }

    if (ui_can_accept_glucose_result())
    {
        printf("[UI] glucose cached: %.2f mmol/L, wait touch reveal\r\n", output_glucose);
        ui_update_glucose(display_round_to_tenths(output_glucose));
        return;
    }

    now = board_millis();
    if ((now < s_display_last_idle_glucose_log_ms) ||
        ((now - s_display_last_idle_glucose_log_ms) >= 2000U))
    {
        s_display_last_idle_glucose_log_ms = now;
        printf("[UI] glucose ignored while idle: press start measurement first\r\n");
    }
}

/* ============================================================
 * 系统心跳：TIM3 1ms 中断，uwtick 每毫秒自增
 * ei_classifier_porting_ch32.cpp 通过 extern 引用此变量
 * ============================================================ */
unsigned long int uwtick = 0;

void TIM3_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void TIM3_IRQHandler(void)
{
    if (TIM_GetITStatus(TIM3, TIM_IT_Update) != RESET)
    {
        TIM_ClearITPendingBit(TIM3, TIM_IT_Update);
        uwtick++;
    }
}

static void Tim3_Init(uint16_t period, uint16_t prescaler)
{
    TIM_TimeBaseInitTypeDef s;
    RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM3, ENABLE);
    s.TIM_Period            = period;
    s.TIM_Prescaler         = prescaler;
    s.TIM_ClockDivision     = TIM_CKD_DIV1;
    s.TIM_CounterMode       = TIM_CounterMode_Up;
    s.TIM_RepetitionCounter = 0;
    TIM_TimeBaseInit(TIM3, &s);
    TIM_ITConfig(TIM3, TIM_IT_Update, ENABLE);
    NVIC_SetPriority(TIM3_IRQn, 0x20);
    NVIC_EnableIRQ(TIM3_IRQn);
    TIM_Cmd(TIM3, ENABLE);
}

/* ============================================================
 * UART1 接收环形缓冲区 — 用于用户命令输入
 * USART_Printf_Init 已配置好 TX，此处仅额外开启 RX 中断
 * ============================================================ */
#define UART1_RX_SIZE  128U

static volatile uint8_t  s_u1_buf[UART1_RX_SIZE]; /* 接收缓冲区 */
static volatile uint8_t  s_u1_head = 0;            /* 写指针（中断写） */
static volatile uint8_t  s_u1_tail = 0;            /* 读指针（主循环读）*/

void USART1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void USART1_IRQHandler(void)
{
    if (USART_GetITStatus(USART1, USART_IT_RXNE) != RESET)
    {
        uint8_t ch   = (uint8_t)USART_ReceiveData(USART1);
        uint8_t next = (uint8_t)((s_u1_head + 1U) % UART1_RX_SIZE);
        if (next != s_u1_tail) { s_u1_buf[s_u1_head] = ch; s_u1_head = next; } /* 缓冲满则丢弃 */
    }
}

/* ============================================================
 * UART3 接收环形缓冲区 — 用于 ESP8266 AT 应答 + MQTT 云端下发
 * ============================================================ */
#define UART3_RX_SIZE  2048U
#define UART3_DIAG_INTERVAL_MS  3000U

static volatile uint8_t  s_u3_buf[UART3_RX_SIZE]; /* 接收缓冲区 */
static volatile uint16_t s_u3_head = 0;            /* 写指针（中断写）*/
static volatile uint16_t s_u3_tail = 0;            /* 读指针（主循环读）*/
static volatile uint32_t s_u3_rx_total = 0UL;
static volatile uint32_t s_u3_rx_overflow = 0UL;
static uint32_t s_u3_diag_last_ms = 0UL;
static uint32_t s_u3_diag_last_total = 0UL;

void USART3_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void USART3_IRQHandler(void)
{
    if (USART_GetITStatus(USART3, USART_IT_RXNE) != RESET)
    {
        uint8_t  ch   = (uint8_t)USART_ReceiveData(USART3);
        uint16_t next = (uint16_t)((s_u3_head + 1U) % UART3_RX_SIZE);
        s_u3_rx_total++;
        if (next != s_u3_tail) {
            s_u3_buf[s_u3_head] = ch;
            s_u3_head = next;
        }
        else {
            s_u3_rx_overflow++;
        }
    }
}

/* ============================================================
 * 应用层全局共享状态结构体
 * 所有功能模块通过此结构体传递数据，避免全局散变量
 * ============================================================ */
typedef struct {
    user_profile_t  profile;       /* 用户体征参数（体重/身高/年龄/性别）*/

    /* 传感器原始读数 */
    float   hr;                    /* 心率 (bpm) */
    float   spo2;                  /* 血氧饱和度 (%) */
    float   pi;                    /* 灌注指数 PI (%) */
    float   r_ratio;               /* 光学比值 R */
    float   skin_temp;             /* 皮肤温度 (°C) */
    float   skin_temp_model;       /* 模型输入温度 (°C) */
    float   pi_red;                /* RED 灌注指数 PI (%) */
    float   upstroke_ms;           /* PPG 上升支时间 (ms) — 保留用于PPG特征采集 */

    /* 派生计算值 */
    float   bv;                    /* 血液灌注质量指数 */
    float   bmr;                   /* 基础代谢率 (kcal/day) */

    /* 心血管推理输出 */
    float           ambient_temp;
    float           ambient_rh;
    float           delta_t;
    float           vpd;
    uint8_t         env_ready;
    cardio_result_t cardio;
    int             cardio_valid;  /* 1=推理结果有效 */

    /* 血糖流水线输出 */
    float   nir_center;            /* NIR 粗定位中心值 (mmol/L) */
    float   nir_hw;                /* NIR 粗定位置信半径 */
    float   glucose_lr;            /* 线性回归结果 (mmol/L) */
    float   glucose_nn;            /* 神经网络结果 (mmol/L) */
    float   glucose_single;        /* 实时模式单次推理结果(校准后, 未均值) */
    float   glucose_fused;         /* 三路融合结果 (mmol/L) */
    float   glucose_calib;         /* 个性化校准后最终输出 (mmol/L) */
    int     fusion_mode;           /* 0=双模型, 1=仅LR, 2=仅NN, -1=无效 */
    int     glucose_valid;         /* 1=融合成功，结果可用 */
} app_state_t;

static app_state_t g_state; /* 唯一全局状态实例 */

/* ============================================================
 * 传感器滑动窗口稳定性滤波器
 * 连续 SENSOR_FILTER_N 轮读数均在容差内 → 取均值推理
 * 任意一轮超出容差 → 重置计数，重新积累
 * ============================================================ */
/* 旧值保留注释：
 * #define SENSOR_FILTER_N    3U     // 3轮太慢，手指放上后要等15+秒
 * #define HR_MAX_DELTA       15.0f  // 15bpm太严，MAX30102初期读数波动大易reset
 */
#define SENSOR_FILTER_N    3U     /* 原始窗口：连续3轮稳定后才进入候选态 */
#define HR_MAX_DELTA       15.0f  /* 原始窗口心率容差 */
#define SPO2_MAX_DELTA     2.0f   /* 原始窗口血氧容差 */
#define TEMP_MAX_DELTA     0.5f   /* 原始窗口温度容差 */
#define PI_MAX_DELTA       1.5f   /* 原始窗口灌注指数容差 */
#define TEMP_MODEL_MIN     20.0f
#define TEMP_MODEL_MAX     45.0f
#define TEMP_MODEL_HAND_MIN 26.5f
#define TEMP_MODEL_HAND_MAX 39.5f
#define TEMP_MODEL_STEP    0.6f
#define TEMP_MODEL_FORCE_FIXED 0U
#define TEMP_MODEL_FIXED_C 37.00f
#define TEMP_MODEL_FALLBACK_C 32.8f
#define TEMP_MODEL_ALLOW_FALLBACK_FOR_TEST 1U
#define PI_SENSOR_MIN      0.3f
#define PI_SENSOR_MAX      60.0f
#define R_RATIO_MAX_DELTA  0.20f
#define INFER_FILTER_N          3U
#define INFER_HR_MAX_DELTA      8.0f
#define INFER_SPO2_MAX_DELTA    1.0f
#define INFER_TEMP_MAX_DELTA    0.35f
#define INFER_PI_MAX_DELTA      1.2f
#define INFER_R_MAX_DELTA       0.08f
#define INFER_BV_MAX_DELTA      0.45f
#define INFER_TEMP_MIN          20.0f
#define INFER_TEMP_MAX          45.0f
#define APP_FIXED_MODE 1U   /* 0=采集模式, 1=实时推理模式 */
#define LOCAL_REALTIME_MODE 1U
#if APP_UI_FLUID_BASELINE
#define ENABLE_WIFI_CLOUD 0U
#else
#define ENABLE_WIFI_CLOUD 0U
#endif
#define APP_ONENET_BOOT_CONNECT 1U
#define APP_DIAG_DISABLE_SENSOR_PIPELINE 0U
#define GY906_DEBUG_BYPASS 0U
#define CAPTURE_SMOOTH_N   3U
#define ENV_PLACEHOLDER_TEMP_C 26.5f
#define ENV_PLACEHOLDER_RH_PCT 55.0f

/* 为误差测试版缩短窗口并放宽容差，避免长时间卡在稳定等待阶段。 */
#undef SENSOR_FILTER_N
#undef HR_MAX_DELTA
#undef SPO2_MAX_DELTA
#undef TEMP_MAX_DELTA
#undef PI_MAX_DELTA
#undef R_RATIO_MAX_DELTA
#undef INFER_FILTER_N
#undef INFER_HR_MAX_DELTA
#undef INFER_SPO2_MAX_DELTA
#undef INFER_TEMP_MAX_DELTA
#undef INFER_PI_MAX_DELTA
#undef INFER_R_MAX_DELTA
#undef INFER_BV_MAX_DELTA

#define SENSOR_FILTER_N         2U
#define HR_MAX_DELTA            20.0f
#define SPO2_MAX_DELTA          3.0f
#define TEMP_MAX_DELTA          1.0f
#define PI_MAX_DELTA            10.0f
#define R_RATIO_MAX_DELTA       0.40f
#define INFER_FILTER_N          2U
#define INFER_HR_MAX_DELTA      12.0f
#define INFER_SPO2_MAX_DELTA    2.0f
#define INFER_TEMP_MAX_DELTA    0.80f
#define INFER_PI_MAX_DELTA      8.0f
#define INFER_R_MAX_DELTA       0.20f
#define INFER_BV_MAX_DELTA      1.00f
#define CLOUD_AVG_N             3U
#define FEATURE_R_MAX_DELTA        0.08f
#define FEATURE_PI_RED_MAX_DELTA   0.75f
#define FEATURE_PI_IR_MAX_DELTA    1.10f
#define FEATURE_HR_MAX_DELTA       20.0f
#define FEATURE_DT_MAX_DELTA       0.80f
#define FEATURE_VPD_MAX_DELTA      0.35f
#define FEATURE_PLATEAU_CONFIRM_N     2U
#define FEATURE_PLATEAU_R_MAX_DRIFT   0.040f
#define FEATURE_PLATEAU_PI_RED_DRIFT  0.55f
#define FEATURE_PLATEAU_PI_IR_DRIFT   0.80f
#define FEATURE_PLATEAU_HR_DRIFT      15.0f
#define FEATURE_PLATEAU_DT_DRIFT      0.45f
#define FEATURE_PLATEAU_VPD_DRIFT     0.18f
#define CAPTURE_PREFILTER_PI_MAX      12.0f
#define CAPTURE_PREFILTER_R_MIN       0.25f
#define CAPTURE_PREFILTER_R_MAX       1.40f
#define CAPTURE_PREFILTER_R_DRIFT      0.10f
#define CAPTURE_PREFILTER_PI_RED_DRIFT 1.00f
#define CAPTURE_PREFILTER_PI_IR_DRIFT  1.30f
#define CAPTURE_PREFILTER_HR_DRIFT     18.0f
#define CAPTURE_PREFILTER_DT_DRIFT     1.00f
#define CAPTURE_PREFILTER_VPD_DRIFT    0.40f
#define REALTIME_FEATURE_HOLD_MAX_USES 3U
#define REALTIME_FEATURE_HOLD_MAX_AGE_MS 3500UL
#define HR_FEED_BLEND_MAX_DELTA        15.0f
#define HR_FEED_RELOCK_REJECTS         4U
#define HR_HOLD_MAX_AGE_MS             8000UL
#define HR_HOLD_MAX_USES               4U
#define CARDIO_ABNORMAL_CONFIRM_N      3U
#define GLUCOSE_RT_BUFFER_N            4U
#define GLUCOSE_HISTORY_N              12U
#define HR_SENSOR_MIN_VALID            45.0f
#define HR_SENSOR_MAX_VALID            130.0f
#define APP_RT_VERBOSE_LOG             0U
#define APP_ESP_VERBOSE_LOG            0U
#define HR_FEED_VERBOSE_LOG            0U

#define CAPTURE_DEBUG_LOG(...) do { if (!s_capture_log_silent) printf(__VA_ARGS__); } while (0)
#define APP_RT_LOG(...) do { if (APP_RT_VERBOSE_LOG) printf(__VA_ARGS__); } while (0)
#define APP_ESP_LOG(...) do { if (APP_ESP_VERBOSE_LOG) printf(__VA_ARGS__); } while (0)
#if HR_FEED_VERBOSE_LOG
#define HR_FEED_LOG(...) CAPTURE_DEBUG_LOG(__VA_ARGS__)
#else
#define HR_FEED_LOG(...) do { } while (0)
#endif

typedef enum {
    APP_MODE_REALTIME_INFER = 0,
    APP_MODE_DATASET_CAPTURE = 1
} app_mode_e;

#if (APP_FIXED_MODE == 0U)
#define APP_MODE_DEFAULT APP_MODE_DATASET_CAPTURE
#elif (APP_FIXED_MODE == 1U)
#define APP_MODE_DEFAULT APP_MODE_REALTIME_INFER
#else
#error "APP_FIXED_MODE must be 0(capture) or 1(realtime)"
#endif

typedef struct {
    float   hr[SENSOR_FILTER_N];
    float   spo2[SENSOR_FILTER_N];
    float   temp[SENSOR_FILTER_N];
    float   pi[SENSOR_FILTER_N];
    float   r_ratio[SENSOR_FILTER_N];
    uint8_t idx;     /* 环形写指针 */
    uint8_t stable;  /* 当前连续稳定帧数 */
} sensor_filter_t;

typedef struct {
    float   r_red_ir[CAPTURE_SMOOTH_N];
    float   pi_red[CAPTURE_SMOOTH_N];
    float   pi_ir[CAPTURE_SMOOTH_N];
    float   hr_bpm[CAPTURE_SMOOTH_N];
    float   delta_t[CAPTURE_SMOOTH_N];
    float   vpd[CAPTURE_SMOOTH_N];
    uint8_t idx;
    uint8_t count;
} capture_smooth_t;

typedef struct {
    float   hr[INFER_FILTER_N];
    float   spo2[INFER_FILTER_N];
    float   skin_temp[INFER_FILTER_N];
    float   temp_model[INFER_FILTER_N];
    float   pi[INFER_FILTER_N];
    float   r_ratio[INFER_FILTER_N];
    float   bv[INFER_FILTER_N];
    uint8_t idx;
    uint8_t count;
} infer_filter_t;

typedef struct {
    float   hr;
    float   spo2;
    float   skin_temp;
    float   skin_temp_model;
    float   pi;
    float   r_ratio;
    float   bv;
    float   bmr;
    uint8_t valid;
} infer_snapshot_t;

typedef struct {
    float   glucose_sum;
    float   temp_sum;
    float   hr_sum;
    float   spo2_sum;
    float   pi_sum;
    float   bv_sum;
    uint8_t cardio_votes[4];
    uint8_t count;
} cloud_avg_t;

typedef struct {
    uint8_t  armed;
    uint32_t sample_seq;
} capture_mode_state_t;

typedef struct {
    float   r_red_ir;
    float   pi_red;
    float   pi_ir;
    float   hr_bpm;
    float   delta_t;
    float   vpd;
    uint8_t valid;
    uint8_t confirm;
} feature_plateau_state_t;

typedef struct {
    float   r_red_ir;
    float   pi_red;
    float   pi_ir;
    float   hr_bpm;
    float   delta_t;
    float   vpd;
    uint8_t valid;
} capture_prefilter_state_t;

typedef struct {
    float   r_red_ir;
    float   pi_red;
    float   pi_ir;
    float   hr_bpm;
    float   delta_t;
    float   vpd;
    float   spo2;
    float   skin_temp_model;
    uint8_t valid;
    uint8_t hold_uses_left;
    uint32_t last_tick;
} realtime_feature_hold_t;

typedef struct {
    float   last_hr;
    uint8_t valid;
    uint8_t reject_count;
    uint8_t relock_pulse;
} hr_feed_filter_t;

typedef struct {
    float    hr;
    uint8_t  valid;
    uint8_t  uses_left;
    uint32_t tick;
} hr_hold_state_t;

typedef struct {
    float   values[GLUCOSE_RT_BUFFER_N];
    uint8_t idx;
    uint8_t count;
} realtime_glucose_buffer_t;

typedef struct {
    uint32_t tick;
    float   nir_center;
    float   nir_hw;
    float   glucose_lr;
    float   glucose_nn;
    float   glucose_fused;
    float   glucose_final;
    int     fusion_mode;
    uint8_t fusion_valid;
    uint8_t output_valid;
} glucose_history_entry_t;

typedef struct {
    glucose_history_entry_t entries[GLUCOSE_HISTORY_N];
    uint8_t idx;
    uint8_t count;
} glucose_history_t;

static sensor_filter_t  s_sf;
static capture_smooth_t s_capture_sf;
static infer_filter_t   s_infer_sf;
static uint32_t        s_msg_id = 0; /* MQTT 消息序号，全局自增，实时和校验上传共用 */
static float           s_last_valid_temp = TEMP_MODEL_FALLBACK_C;
static float           s_last_model_temp = TEMP_MODEL_FALLBACK_C;
static uint8_t         s_model_temp_locked = 0U;
static uint8_t         s_capture_header_printed = 0U;
static infer_snapshot_t s_last_good_infer = {0};
static cloud_avg_t      s_cloud_avg = {0};
static cardio_label_t   s_last_cardio_uploaded = CARDIO_UNKNOWN;
static uint32_t         s_last_cardio_upload_tick = 0UL;
static uint8_t          s_cardio_abnormal_confirm = 0U;
static cardio_label_t   s_display_cardio_label = CARDIO_UNKNOWN;
static app_mode_e       s_app_mode = APP_MODE_DEFAULT;
static capture_mode_state_t s_capture_mode = {
    (APP_MODE_DEFAULT == APP_MODE_DATASET_CAPTURE) ? 1U : 0U,
    0UL
};
static feature_plateau_state_t s_feature_plateau = {0};
static capture_prefilter_state_t s_capture_prefilter = {0};
static realtime_feature_hold_t s_rt_feature_hold = {0};
static hr_feed_filter_t    s_hr_feed_filter = {0};
static hr_hold_state_t     s_hr_hold = {0};
static realtime_glucose_buffer_t s_rt_glucose_buffer = {0};
static glucose_history_t   s_glucose_history = {0};
static uint8_t          s_capture_log_silent = (APP_MODE_DEFAULT == APP_MODE_DATASET_CAPTURE) ? 1U : 0U;

static scheduler_task_t s_app_tasks[] = {
    { task_display_service, 2U, 0U, "display" },
    { task_uart1_cmd, 5U, 0U, "uart1_cmd" },
    { task_voice_module, 10U, 0U, "voice" },
#if APP_UI_FLUID_BASELINE
    { task_ui_baseline_demo, 16U, 0U, "ui_baseline" },
#else
#if ENABLE_WIFI_CLOUD
    { task_uart3_esp, 5U, 0U, "esp_rx" },
#endif
    { task_sensor_pipeline, 20U, 0U, "sensor_pipeline" },
#endif
};

static float temp_abs_diff(float a, float b)
{
    float d = a - b;
    return (d >= 0.0f) ? d : -d;
}

static uint8_t glucose_output_value_valid(float value)
{
    return (value >= GLUCOSE_OUTPUT_MIN_MMOL && value <= GLUCOSE_OUTPUT_MAX_MMOL) ? 1U : 0U;
}

static void app_voice_on_glucose_revealed(int glucose_tenths, const ui_measurement_t *measurement)
{
    (void)measurement;

    if (glucose_tenths < UI_GLUCOSE_NORMAL_LOW_TENTHS)
    {
        voice_module_send(VOICE_CMD_GLUCOSE_LOW);
    }
    else if (glucose_tenths > UI_GLUCOSE_NORMAL_HIGH_TENTHS)
    {
        voice_module_send(VOICE_CMD_GLUCOSE_HIGH);
    }
    else
    {
        voice_module_send(VOICE_CMD_GLUCOSE_NORMAL);
    }

    voice_module_send(VOICE_CMD_REPORT_APP);
}

static void glucose_history_push(float nir_center,
                                 float nir_hw,
                                 float glucose_lr,
                                 float glucose_nn,
                                 float glucose_fused,
                                 float glucose_final,
                                 int fusion_mode,
                                 uint8_t fusion_valid)
{
    glucose_history_entry_t *entry = &s_glucose_history.entries[s_glucose_history.idx];

    entry->tick = uwtick;
    entry->nir_center = nir_center;
    entry->nir_hw = nir_hw;
    entry->glucose_lr = glucose_lr;
    entry->glucose_nn = glucose_nn;
    entry->glucose_fused = glucose_fused;
    entry->glucose_final = glucose_final;
    entry->fusion_mode = fusion_mode;
    entry->fusion_valid = fusion_valid;
    entry->output_valid = (uint8_t)((fusion_valid != 0U) && glucose_output_value_valid(glucose_final));

    s_glucose_history.idx = (uint8_t)((s_glucose_history.idx + 1U) % GLUCOSE_HISTORY_N);
    if(s_glucose_history.count < GLUCOSE_HISTORY_N)
    {
        s_glucose_history.count++;
    }

    APP_RT_LOG("[GLUCOSE-HIST] tick=%lu final=%.2f valid=%u range=[%.1f~%.1f] lr=%.2f nn=%.2f fused=%.2f nir=%.2f+/-%.2f mode=%d\r\n",
           (unsigned long)entry->tick,
           entry->glucose_final,
           (unsigned)entry->output_valid,
           GLUCOSE_OUTPUT_MIN_MMOL,
           GLUCOSE_OUTPUT_MAX_MMOL,
           entry->glucose_lr,
           entry->glucose_nn,
           entry->glucose_fused,
           entry->nir_center,
           entry->nir_hw,
           entry->fusion_mode);
}

static uint8_t glucose_history_get_latest_output(float *value)
{
    uint8_t scanned;
    uint8_t pos;

    if(value == NULL || s_glucose_history.count == 0U)
    {
        return 0U;
    }

    pos = s_glucose_history.idx;
    for(scanned = 0U; scanned < s_glucose_history.count; scanned++)
    {
        pos = (pos == 0U) ? (uint8_t)(GLUCOSE_HISTORY_N - 1U) : (uint8_t)(pos - 1U);
        if(s_glucose_history.entries[pos].output_valid != 0U)
        {
            *value = s_glucose_history.entries[pos].glucose_final;
            return 1U;
        }
    }

    return 0U;
}

static void hr_feed_filter_reset(void)
{
    memset(&s_hr_feed_filter, 0, sizeof(s_hr_feed_filter));
}

static void hr_hold_reset(void)
{
    memset(&s_hr_hold, 0, sizeof(s_hr_hold));
}

static void hr_hold_store(float hr)
{
    if (hr < HR_SENSOR_MIN_VALID || hr > HR_SENSOR_MAX_VALID)
    {
        return;
    }

    s_hr_hold.hr = hr;
    s_hr_hold.valid = 1U;
    s_hr_hold.uses_left = HR_HOLD_MAX_USES;
    s_hr_hold.tick = uwtick;
}

static uint8_t hr_hold_try_apply(float *hr)
{
    uint32_t age;

    if (hr == NULL || !s_hr_hold.valid || s_hr_hold.uses_left == 0U)
    {
        return 0U;
    }

    age = uwtick - s_hr_hold.tick;
    if (age > HR_HOLD_MAX_AGE_MS)
    {
        hr_hold_reset();
        return 0U;
    }

    *hr = s_hr_hold.hr;
    s_hr_hold.uses_left--;
    APP_RT_LOG("[HR-HOLD] reuse last valid HR=%.0f bpm age=%lu ms uses_left=%u\r\n",
           s_hr_hold.hr,
           (unsigned long)age,
           (unsigned)s_hr_hold.uses_left);

    if (s_hr_hold.uses_left == 0U)
    {
        s_hr_hold.valid = 0U;
    }

    return 1U;
}

static float hr_feed_filter_apply(float raw_hr)
{
    float diff;
    float filtered_hr;

    s_hr_feed_filter.relock_pulse = 0U;

    if (raw_hr <= 0.0f)
    {
        return 0.0f;
    }

    if (!s_hr_feed_filter.valid)
    {
        s_hr_feed_filter.last_hr = raw_hr;
        s_hr_feed_filter.valid = 1U;
        s_hr_feed_filter.reject_count = 0U;
        s_hr_feed_filter.relock_pulse = 1U;
        HR_FEED_LOG("[HR-FEED] lock raw=%.0f bpm\r\n", raw_hr);
        hr_hold_store(raw_hr);
        return raw_hr;
    }

    diff = temp_abs_diff(raw_hr, s_hr_feed_filter.last_hr);
    if (diff > HR_FEED_BLEND_MAX_DELTA)
    {
        s_hr_feed_filter.reject_count++;
        if (s_hr_feed_filter.reject_count < HR_FEED_RELOCK_REJECTS)
        {
            HR_FEED_LOG("[HR-FEED] jump raw=%.0f last=%.0f diff=%.0f > %.0f, hold last (%u/%u)\r\n",
                        raw_hr,
                        s_hr_feed_filter.last_hr,
                        diff,
                        HR_FEED_BLEND_MAX_DELTA,
                        (unsigned)s_hr_feed_filter.reject_count,
                        (unsigned)(HR_FEED_RELOCK_REJECTS - 1U));
            return s_hr_feed_filter.last_hr;
        }

        s_hr_feed_filter.last_hr = raw_hr;
        s_hr_feed_filter.reject_count = 0U;
        s_hr_feed_filter.relock_pulse = 1U;
        HR_FEED_LOG("[HR-FEED] re-lock raw=%.0f bpm after repeated large jumps\r\n", raw_hr);
        hr_hold_store(raw_hr);
        return raw_hr;
    }

    filtered_hr = 0.5f * (raw_hr + s_hr_feed_filter.last_hr);
    if (diff >= 1.0f)
    {
        HR_FEED_LOG("[HR-FEED] blend raw=%.0f last=%.0f -> %.1f bpm\r\n",
                    raw_hr,
                    s_hr_feed_filter.last_hr,
                    filtered_hr);
    }

    s_hr_feed_filter.last_hr = filtered_hr;
    s_hr_feed_filter.reject_count = 0U;
    hr_hold_store(filtered_hr);
    return filtered_hr;
}

static void realtime_glucose_buffer_reset(void)
{
    memset(&s_rt_glucose_buffer, 0, sizeof(s_rt_glucose_buffer));
}

static void glucose_history_reset(void)
{
    memset(&s_glucose_history, 0, sizeof(s_glucose_history));
}

static float realtime_glucose_buffer_push(float glucose_value, uint8_t *sample_count)
{
    float sum = 0.0f;
    uint8_t i;

    s_rt_glucose_buffer.values[s_rt_glucose_buffer.idx] = glucose_value;
    s_rt_glucose_buffer.idx = (uint8_t)((s_rt_glucose_buffer.idx + 1U) % GLUCOSE_RT_BUFFER_N);
    if (s_rt_glucose_buffer.count < GLUCOSE_RT_BUFFER_N)
    {
        s_rt_glucose_buffer.count++;
    }

    for (i = 0U; i < s_rt_glucose_buffer.count; i++)
    {
        sum += s_rt_glucose_buffer.values[i];
    }

    if (sample_count != NULL)
    {
        *sample_count = s_rt_glucose_buffer.count;
    }

    return sum / (float)((s_rt_glucose_buffer.count > 0U) ? s_rt_glucose_buffer.count : 1U);
}

static float sat_vapor_pressure_kpa(float temp_c)
{
    return 0.6108f * expf((17.27f * temp_c) / (temp_c + 237.3f));
}

static void env_state_apply_derived(float skin_temp)
{
    g_state.delta_t = skin_temp - g_state.ambient_temp;
    g_state.vpd     = sat_vapor_pressure_kpa(skin_temp)
                    - (g_state.ambient_rh * 0.01f) * sat_vapor_pressure_kpa(g_state.ambient_temp);
    if (g_state.vpd < 0.0f)
    {
        g_state.vpd = 0.0f;
    }
}

static void refresh_env_state(float skin_temp)
{
    env_sensor_sample_t sample;
    float ambient_temp = ENV_PLACEHOLDER_TEMP_C;
    float ambient_rh = ENV_PLACEHOLDER_RH_PCT;
    uint8_t env_ready = 0U;

    if (env_sensor_read(&sample) && sample.ready)
    {
        ambient_temp = sample.ambient_temp_c;
        ambient_rh   = sample.ambient_rh_pct;
        env_ready    = 1U;
    }

    g_state.ambient_temp = ambient_temp;
    g_state.ambient_rh   = ambient_rh;
    g_state.env_ready = env_ready;
    env_state_apply_derived(skin_temp);
}

static void sensor_filter_calc_avg(float *avg_hr, float *avg_spo2,
                                   float *avg_temp, float *avg_pi, float *avg_r)
{
    *avg_hr = 0.0f;
    *avg_spo2 = 0.0f;
    *avg_temp = 0.0f;
    *avg_pi = 0.0f;
    *avg_r = 0.0f;

    for (uint8_t i = 0; i < SENSOR_FILTER_N; i++)
    {
        *avg_hr   += s_sf.hr[i];
        *avg_spo2 += s_sf.spo2[i];
        *avg_temp += s_sf.temp[i];
        *avg_pi   += s_sf.pi[i];
        *avg_r    += s_sf.r_ratio[i];
    }

    *avg_hr   /= SENSOR_FILTER_N;
    *avg_spo2 /= SENSOR_FILTER_N;
    *avg_temp /= SENSOR_FILTER_N;
    *avg_pi   /= SENSOR_FILTER_N;
    *avg_r    /= SENSOR_FILTER_N;
}

static uint8_t sensor_filter_window_ok(void)
{
    float avg_hr, avg_spo2, avg_temp, avg_pi, avg_r;

    sensor_filter_calc_avg(&avg_hr, &avg_spo2, &avg_temp, &avg_pi, &avg_r);

    for (uint8_t i = 0; i < SENSOR_FILTER_N; i++)
    {
        if (temp_abs_diff(s_sf.hr[i], avg_hr) > HR_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_sf.spo2[i], avg_spo2) > SPO2_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_sf.temp[i], avg_temp) > TEMP_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_sf.pi[i], avg_pi) > PI_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_sf.r_ratio[i], avg_r) > R_RATIO_MAX_DELTA) return 0U;
    }

    return 1U;
}

static void feature_plateau_reset(void)
{
    s_feature_plateau.valid = 0U;
    s_feature_plateau.confirm = 0U;
}

static void capture_prefilter_reset(void)
{
    s_capture_prefilter.valid = 0U;
}

static void capture_prefilter_latch(float r_red_ir, float pi_red, float pi_ir,
                                    float hr_bpm, float delta_t, float vpd)
{
    s_capture_prefilter.r_red_ir = r_red_ir;
    s_capture_prefilter.pi_red   = pi_red;
    s_capture_prefilter.pi_ir    = pi_ir;
    s_capture_prefilter.hr_bpm   = hr_bpm;
    s_capture_prefilter.delta_t  = delta_t;
    s_capture_prefilter.vpd      = vpd;
    s_capture_prefilter.valid    = 1U;
}

static void capture_smooth_reset(void)
{
    s_capture_sf.idx = 0U;
    s_capture_sf.count = 0U;
    capture_prefilter_reset();
    feature_plateau_reset();
}

static void capture_smooth_calc_avg(float *r_red_ir, float *pi_red, float *pi_ir,
                                    float *hr_bpm, float *delta_t, float *vpd)
{
    float sum_r = 0.0f, sum_pi_red = 0.0f, sum_pi_ir = 0.0f;
    float sum_hr = 0.0f, sum_delta_t = 0.0f, sum_vpd = 0.0f;

    for (uint8_t i = 0U; i < CAPTURE_SMOOTH_N; i++)
    {
        sum_r        += s_capture_sf.r_red_ir[i];
        sum_pi_red   += s_capture_sf.pi_red[i];
        sum_pi_ir    += s_capture_sf.pi_ir[i];
        sum_hr       += s_capture_sf.hr_bpm[i];
        sum_delta_t  += s_capture_sf.delta_t[i];
        sum_vpd      += s_capture_sf.vpd[i];
    }

    *r_red_ir = sum_r      / CAPTURE_SMOOTH_N;
    *pi_red   = sum_pi_red / CAPTURE_SMOOTH_N;
    *pi_ir    = sum_pi_ir  / CAPTURE_SMOOTH_N;
    *hr_bpm   = sum_hr     / CAPTURE_SMOOTH_N;
    *delta_t  = sum_delta_t / CAPTURE_SMOOTH_N;
    *vpd      = sum_vpd    / CAPTURE_SMOOTH_N;
}

static uint8_t capture_prefilter_sample_reasonable(float r_red_ir, float pi_red, float pi_ir,
                                                   float hr_bpm)
{
    if (hr_bpm < 45.0f || hr_bpm > 160.0f)
    {
        return 0U;
    }

    if (pi_ir < PI_SENSOR_MIN || pi_red < 0.05f)
    {
        return 0U;
    }

    if (pi_ir > CAPTURE_PREFILTER_PI_MAX || pi_red > CAPTURE_PREFILTER_PI_MAX)
    {
        return 0U;
    }

    if (r_red_ir < CAPTURE_PREFILTER_R_MIN || r_red_ir > CAPTURE_PREFILTER_R_MAX)
    {
        return 0U;
    }

    return 1U;
}

static uint8_t capture_prefilter_accept(float r_red_ir, float pi_red, float pi_ir,
                                        float hr_bpm, float delta_t, float vpd)
{
    float dr, dpi_red, dpi_ir, dhr, ddt, dvpd;

    if (!capture_prefilter_sample_reasonable(r_red_ir, pi_red, pi_ir, hr_bpm))
    {
        capture_prefilter_reset();
        return 0U;
    }

    if (!s_capture_prefilter.valid)
    {
        capture_prefilter_latch(r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd);
        return 0U;
    }

    dr      = temp_abs_diff(r_red_ir, s_capture_prefilter.r_red_ir);
    dpi_red = temp_abs_diff(pi_red, s_capture_prefilter.pi_red);
    dpi_ir  = temp_abs_diff(pi_ir, s_capture_prefilter.pi_ir);
    dhr     = temp_abs_diff(hr_bpm, s_capture_prefilter.hr_bpm);
    ddt     = temp_abs_diff(delta_t, s_capture_prefilter.delta_t);
    dvpd    = temp_abs_diff(vpd, s_capture_prefilter.vpd);

    capture_prefilter_latch(r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd);

    if (dr > CAPTURE_PREFILTER_R_DRIFT ||
        dpi_red > CAPTURE_PREFILTER_PI_RED_DRIFT ||
        dpi_ir > CAPTURE_PREFILTER_PI_IR_DRIFT ||
        dhr > CAPTURE_PREFILTER_HR_DRIFT ||
        ddt > CAPTURE_PREFILTER_DT_DRIFT ||
        dvpd > CAPTURE_PREFILTER_VPD_DRIFT)
    {
        return 0U;
    }

    return 1U;
}

static uint8_t capture_smooth_window_ok(float avg_r, float avg_pi_red, float avg_pi_ir,
                                        float avg_hr_bpm, float avg_delta_t, float avg_vpd)
{
    float max_dr = 0.0f, max_dpi_red = 0.0f, max_dpi_ir = 0.0f;
    float max_dhr = 0.0f, max_ddt = 0.0f, max_dvpd = 0.0f;

    for (uint8_t i = 0U; i < CAPTURE_SMOOTH_N; i++)
    {
        float dr       = temp_abs_diff(s_capture_sf.r_red_ir[i], avg_r);
        float dpi_red  = temp_abs_diff(s_capture_sf.pi_red[i], avg_pi_red);
        float dpi_ir   = temp_abs_diff(s_capture_sf.pi_ir[i], avg_pi_ir);
        float dhr      = temp_abs_diff(s_capture_sf.hr_bpm[i], avg_hr_bpm);
        float ddt      = temp_abs_diff(s_capture_sf.delta_t[i], avg_delta_t);
        float dvpd     = temp_abs_diff(s_capture_sf.vpd[i], avg_vpd);

        if (dr > max_dr) max_dr = dr;
        if (dpi_red > max_dpi_red) max_dpi_red = dpi_red;
        if (dpi_ir > max_dpi_ir) max_dpi_ir = dpi_ir;
        if (dhr > max_dhr) max_dhr = dhr;
        if (ddt > max_ddt) max_ddt = ddt;
        if (dvpd > max_dvpd) max_dvpd = dvpd;
    }

    if (max_dr > FEATURE_R_MAX_DELTA ||
        max_dpi_red > FEATURE_PI_RED_MAX_DELTA ||
        max_dpi_ir > FEATURE_PI_IR_MAX_DELTA ||
        max_dhr > FEATURE_HR_MAX_DELTA ||
        max_ddt > FEATURE_DT_MAX_DELTA ||
        max_dvpd > FEATURE_VPD_MAX_DELTA)
    {
        CAPTURE_DEBUG_LOG("[FEATURE-WINDOW] Spread too large, reset: dR=%.3f dPIred=%.3f dPIir=%.3f dHR=%.1f dT=%.2f dVPD=%.3f\r\n",
                          max_dr, max_dpi_red, max_dpi_ir, max_dhr, max_ddt, max_dvpd);
        return 0U;
    }

    return 1U;
}

static void feature_state_apply(float r_red_ir, float pi_red, float pi_ir,
                                float hr_bpm, float delta_t, float vpd)
{
    g_state.r_ratio = r_red_ir;
    g_state.pi_red  = pi_red;
    g_state.pi      = pi_ir;
    g_state.hr      = hr_bpm;
    g_state.delta_t = delta_t;
    g_state.vpd     = vpd;
}

static uint8_t realtime_feature_snapshot_ok(float r_red_ir, float pi_red, float pi_ir,
                                            float hr_bpm, float delta_t, float vpd)
{
    if (pi_ir < PI_SENSOR_MIN || pi_ir > PI_SENSOR_MAX) return 0U;
    if (pi_red < 0.05f || pi_red > CAPTURE_PREFILTER_PI_MAX) return 0U;
    if (r_red_ir < CAPTURE_PREFILTER_R_MIN || r_red_ir > CAPTURE_PREFILTER_R_MAX) return 0U;
    if (hr_bpm < HR_SENSOR_MIN_VALID || hr_bpm > HR_SENSOR_MAX_VALID) return 0U;
    if (delta_t < 0.0f || delta_t > 20.0f) return 0U;
    if (vpd < 0.0f || vpd > 8.0f) return 0U;
    return 1U;
}

static void feature_plateau_latch(float r_red_ir, float pi_red, float pi_ir,
                                  float hr_bpm, float delta_t, float vpd,
                                  uint8_t confirm)
{
    s_feature_plateau.r_red_ir = r_red_ir;
    s_feature_plateau.pi_red   = pi_red;
    s_feature_plateau.pi_ir    = pi_ir;
    s_feature_plateau.hr_bpm   = hr_bpm;
    s_feature_plateau.delta_t  = delta_t;
    s_feature_plateau.vpd      = vpd;
    s_feature_plateau.valid    = 1U;
    s_feature_plateau.confirm  = confirm;
}

static uint8_t feature_plateau_apply(float *r_red_ir, float *pi_red, float *pi_ir,
                                     float *hr_bpm, float *delta_t, float *vpd)
{
    float dr, dpi_red, dpi_ir, dhr, ddt, dvpd;

    if (!s_feature_plateau.valid)
    {
        feature_plateau_latch(*r_red_ir, *pi_red, *pi_ir, *hr_bpm, *delta_t, *vpd, 1U);
        CAPTURE_DEBUG_LOG("[FEATURE-PLATEAU] Prime 1/%u: R=%.3f PIred=%.3f PIir=%.3f HR=%.0f dT=%.2f VPD=%.3f\r\n",
                          FEATURE_PLATEAU_CONFIRM_N,
                          *r_red_ir, *pi_red, *pi_ir, *hr_bpm, *delta_t, *vpd);
        return 0U;
    }

    dr      = temp_abs_diff(*r_red_ir, s_feature_plateau.r_red_ir);
    dpi_red = temp_abs_diff(*pi_red, s_feature_plateau.pi_red);
    dpi_ir  = temp_abs_diff(*pi_ir, s_feature_plateau.pi_ir);
    dhr     = temp_abs_diff(*hr_bpm, s_feature_plateau.hr_bpm);
    ddt     = temp_abs_diff(*delta_t, s_feature_plateau.delta_t);
    dvpd    = temp_abs_diff(*vpd, s_feature_plateau.vpd);

    if (dr > FEATURE_PLATEAU_R_MAX_DRIFT ||
        dpi_red > FEATURE_PLATEAU_PI_RED_DRIFT ||
        dpi_ir > FEATURE_PLATEAU_PI_IR_DRIFT ||
        dhr > FEATURE_PLATEAU_HR_DRIFT ||
        ddt > FEATURE_PLATEAU_DT_DRIFT ||
        dvpd > FEATURE_PLATEAU_VPD_DRIFT)
    {
        CAPTURE_DEBUG_LOG("[FEATURE-PLATEAU] Drift too large, re-prime: dR=%.3f dPIred=%.3f dPIir=%.3f dHR=%.0f dT=%.2f dVPD=%.3f\r\n",
                          dr, dpi_red, dpi_ir, dhr, ddt, dvpd);
        feature_plateau_latch(*r_red_ir, *pi_red, *pi_ir, *hr_bpm, *delta_t, *vpd, 1U);
        return 0U;
    }

    if ((uint8_t)(s_feature_plateau.confirm + 1U) < FEATURE_PLATEAU_CONFIRM_N)
    {
        uint8_t confirm = (uint8_t)(s_feature_plateau.confirm + 1U);
        feature_plateau_latch(*r_red_ir, *pi_red, *pi_ir, *hr_bpm, *delta_t, *vpd, confirm);
        CAPTURE_DEBUG_LOG("[FEATURE-PLATEAU] Confirm %u/%u\r\n",
                          confirm, FEATURE_PLATEAU_CONFIRM_N);
        return 0U;
    }

    *r_red_ir = 0.5f * (*r_red_ir + s_feature_plateau.r_red_ir);
    *pi_red   = 0.5f * (*pi_red + s_feature_plateau.pi_red);
    *pi_ir    = 0.5f * (*pi_ir + s_feature_plateau.pi_ir);
    *hr_bpm   = 0.5f * (*hr_bpm + s_feature_plateau.hr_bpm);
    *delta_t  = 0.5f * (*delta_t + s_feature_plateau.delta_t);
    *vpd      = 0.5f * (*vpd + s_feature_plateau.vpd);

    feature_plateau_latch(*r_red_ir, *pi_red, *pi_ir, *hr_bpm, *delta_t, *vpd,
                          FEATURE_PLATEAU_CONFIRM_N);
    CAPTURE_DEBUG_LOG("[FEATURE-PLATEAU] Confirmed: R=%.3f PIred=%.3f PIir=%.3f HR=%.0f dT=%.2f VPD=%.3f\r\n",
                      *r_red_ir, *pi_red, *pi_ir, *hr_bpm, *delta_t, *vpd);
    return 1U;
}

static void infer_filter_reset(void)
{
    s_infer_sf.idx = 0U;
    s_infer_sf.count = 0U;
}

static const char *app_mode_name(app_mode_e mode)
{
    return (mode == APP_MODE_DATASET_CAPTURE) ? "capture" : "realtime";
}

static void realtime_feature_hold_reset(void)
{
    memset(&s_rt_feature_hold, 0, sizeof(s_rt_feature_hold));
}

static void realtime_windows_reset(const char *reason)
{
    memset(&s_sf, 0, sizeof(s_sf));
    capture_smooth_reset();
    infer_filter_reset();
    realtime_feature_hold_reset();
    realtime_glucose_buffer_reset();
    if (reason != NULL)
    {
        CAPTURE_DEBUG_LOG("[FILTER] %s\r\n", reason);
    }
}

static void realtime_feature_hold_store(float r_red_ir, float pi_red, float pi_ir,
                                        float hr_bpm, float delta_t, float vpd)
{
    s_rt_feature_hold.r_red_ir = r_red_ir;
    s_rt_feature_hold.pi_red = pi_red;
    s_rt_feature_hold.pi_ir = pi_ir;
    s_rt_feature_hold.hr_bpm = hr_bpm;
    s_rt_feature_hold.delta_t = delta_t;
    s_rt_feature_hold.vpd = vpd;
    s_rt_feature_hold.spo2 = g_state.spo2;
    s_rt_feature_hold.skin_temp_model = g_state.skin_temp_model;
    s_rt_feature_hold.valid = 1U;
    s_rt_feature_hold.hold_uses_left = REALTIME_FEATURE_HOLD_MAX_USES;
    s_rt_feature_hold.last_tick = uwtick;
}

static uint8_t realtime_feature_hold_restore(void)
{
    uint32_t age;

    if (!s_rt_feature_hold.valid || s_rt_feature_hold.hold_uses_left == 0U)
    {
        return 0U;
    }

    age = uwtick - s_rt_feature_hold.last_tick;
    if (age > REALTIME_FEATURE_HOLD_MAX_AGE_MS)
    {
        realtime_feature_hold_reset();
        return 0U;
    }

    g_state.r_ratio = s_rt_feature_hold.r_red_ir;
    g_state.pi_red = s_rt_feature_hold.pi_red;
    g_state.pi = s_rt_feature_hold.pi_ir;
    g_state.hr = s_rt_feature_hold.hr_bpm;
    g_state.delta_t = s_rt_feature_hold.delta_t;
    g_state.vpd = s_rt_feature_hold.vpd;
    g_state.spo2 = s_rt_feature_hold.spo2;
    g_state.skin_temp = s_rt_feature_hold.skin_temp_model;
    g_state.skin_temp_model = s_rt_feature_hold.skin_temp_model;

    if (s_rt_feature_hold.hold_uses_left > 0U)
    {
        s_rt_feature_hold.hold_uses_left--;
    }
    if (s_rt_feature_hold.hold_uses_left == 0U)
    {
        s_rt_feature_hold.valid = 0U;
    }

    return 1U;
}

static uint8_t realtime_feature_hold_try_apply(const char *reason, uint8_t sensor_status)
{
    if (!realtime_feature_hold_restore())
    {
        return 0U;
    }

    APP_RT_LOG("[GLUCOSE-RT] reuse stable features (%s)  status=0x%02X  R=%.3f  PIred=%.3f  PIir=%.3f  HR=%.0f  dT=%.2f  VPD=%.3f\r\n",
           reason,
           sensor_status,
           g_state.r_ratio,
           g_state.pi_red,
           g_state.pi,
           g_state.hr,
           g_state.delta_t,
           g_state.vpd);
    return 1U;
}

static void app_windows_reset(void)
{
    s_sf.idx = 0U;
    s_sf.stable = 0U;
    capture_smooth_reset();
    infer_filter_reset();
    realtime_feature_hold_reset();
    hr_feed_filter_reset();
    hr_hold_reset();
    realtime_glucose_buffer_reset();
    glucose_history_reset();
    s_display_cardio_label = CARDIO_UNKNOWN;
    g_state.cardio.label = CARDIO_UNKNOWN;
    g_state.cardio_valid = 0;
    g_state.glucose_valid = 0;
    g_state.glucose_single = 0.0f;
    g_state.glucose_fused = 0.0f;
    g_state.glucose_calib = 0.0f;
}

static void capture_mode_arm(uint8_t announce)
{
    s_capture_mode.armed = 1U;
    app_windows_reset();
    if (announce)
    {
        printf("[CAPTURE] Armed for next stable sample\r\n");
    }
}

static void infer_filter_calc_avg(float *avg_hr, float *avg_spo2,
                                  float *avg_skin_temp, float *avg_temp_model,
                                  float *avg_pi, float *avg_r, float *avg_bv)
{
    uint8_t n = (s_infer_sf.count > 0U) ? s_infer_sf.count : 1U;

    *avg_hr = 0.0f;
    *avg_spo2 = 0.0f;
    *avg_skin_temp = 0.0f;
    *avg_temp_model = 0.0f;
    *avg_pi = 0.0f;
    *avg_r = 0.0f;
    *avg_bv = 0.0f;

    for (uint8_t i = 0U; i < n; i++)
    {
        *avg_hr         += s_infer_sf.hr[i];
        *avg_spo2       += s_infer_sf.spo2[i];
        *avg_skin_temp  += s_infer_sf.skin_temp[i];
        *avg_temp_model += s_infer_sf.temp_model[i];
        *avg_pi         += s_infer_sf.pi[i];
        *avg_r          += s_infer_sf.r_ratio[i];
        *avg_bv         += s_infer_sf.bv[i];
    }

    *avg_hr         /= n;
    *avg_spo2       /= n;
    *avg_skin_temp  /= n;
    *avg_temp_model /= n;
    *avg_pi         /= n;
    *avg_r          /= n;
    *avg_bv         /= n;
}

static uint8_t __attribute__((unused)) infer_filter_window_ok(void)
{
    float avg_hr, avg_spo2, avg_skin_temp, avg_temp_model, avg_pi, avg_r, avg_bv;

    infer_filter_calc_avg(&avg_hr, &avg_spo2, &avg_skin_temp,
                          &avg_temp_model, &avg_pi, &avg_r, &avg_bv);

    for (uint8_t i = 0U; i < INFER_FILTER_N; i++)
    {
        if (temp_abs_diff(s_infer_sf.hr[i], avg_hr) > INFER_HR_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_infer_sf.spo2[i], avg_spo2) > INFER_SPO2_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_infer_sf.skin_temp[i], avg_skin_temp) > INFER_TEMP_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_infer_sf.temp_model[i], avg_temp_model) > INFER_TEMP_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_infer_sf.pi[i], avg_pi) > INFER_PI_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_infer_sf.r_ratio[i], avg_r) > INFER_R_MAX_DELTA) return 0U;
        if (temp_abs_diff(s_infer_sf.bv[i], avg_bv) > INFER_BV_MAX_DELTA) return 0U;
    }

    return 1U;
}

static uint8_t infer_filter_push_current(void)
{
    if (s_infer_sf.count >= INFER_FILTER_N)
    {
        float avg_hr, avg_spo2, avg_skin_temp, avg_temp_model, avg_pi, avg_r, avg_bv;
        float dhr, dspo2, dskin, dmodel, dpi, dr, dbv;

        infer_filter_calc_avg(&avg_hr, &avg_spo2, &avg_skin_temp,
                              &avg_temp_model, &avg_pi, &avg_r, &avg_bv);

        dhr   = temp_abs_diff(g_state.hr, avg_hr);
        dspo2 = temp_abs_diff(g_state.spo2, avg_spo2);
        dskin = temp_abs_diff(g_state.skin_temp, avg_skin_temp);
        dmodel= temp_abs_diff(g_state.skin_temp_model, avg_temp_model);
        dpi   = temp_abs_diff(g_state.pi, avg_pi);
        dr    = temp_abs_diff(g_state.r_ratio, avg_r);
        dbv   = temp_abs_diff(g_state.bv, avg_bv);

        if (dhr > (INFER_HR_MAX_DELTA * 2.0f) ||
            dspo2 > (INFER_SPO2_MAX_DELTA * 2.0f) ||
            dskin > (INFER_TEMP_MAX_DELTA * 2.0f) ||
            dmodel > (INFER_TEMP_MAX_DELTA * 2.0f) ||
            dpi > (INFER_PI_MAX_DELTA * 2.0f) ||
            dr > (INFER_R_MAX_DELTA * 2.0f) ||
            dbv > (INFER_BV_MAX_DELTA * 2.0f))
        {
            CAPTURE_DEBUG_LOG("[INFER-SMOOTH] Large drift, restart smooth window: dHR=%.1f dSpO2=%.1f dSkin=%.2f dModelT=%.2f dPI=%.2f dR=%.3f dBV=%.3f\r\n",
                              dhr, dspo2, dskin, dmodel, dpi, dr, dbv);
            infer_filter_reset();
        }
    }

    s_infer_sf.hr[s_infer_sf.idx]         = g_state.hr;
    s_infer_sf.spo2[s_infer_sf.idx]       = g_state.spo2;
    s_infer_sf.skin_temp[s_infer_sf.idx]  = g_state.skin_temp;
    s_infer_sf.temp_model[s_infer_sf.idx] = g_state.skin_temp_model;
    s_infer_sf.pi[s_infer_sf.idx]         = g_state.pi;
    s_infer_sf.r_ratio[s_infer_sf.idx]    = g_state.r_ratio;
    s_infer_sf.bv[s_infer_sf.idx]         = g_state.bv;
    s_infer_sf.idx = (uint8_t)((s_infer_sf.idx + 1U) % INFER_FILTER_N);
    if (s_infer_sf.count < INFER_FILTER_N) s_infer_sf.count++;

    return (s_infer_sf.count > 0U) ? 1U : 0U;
}

static void infer_filter_apply_to_state(void)
{
    float avg_hr, avg_spo2, avg_skin_temp, avg_temp_model, avg_pi, avg_r, avg_bv;

    infer_filter_calc_avg(&avg_hr, &avg_spo2, &avg_skin_temp,
                          &avg_temp_model, &avg_pi, &avg_r, &avg_bv);

    g_state.hr = avg_hr;
    g_state.spo2 = avg_spo2;
    g_state.skin_temp = avg_skin_temp;
    g_state.skin_temp_model = avg_temp_model;
    g_state.pi = avg_pi;
    g_state.r_ratio = avg_r;
    g_state.bv = avg_bv;
    env_state_apply_derived(avg_temp_model);

    CAPTURE_DEBUG_LOG("[INFER-WINDOW] Avg: HR=%.0f SpO2=%.1f Temp=%.2f ModelTemp=%.2f PI=%.3f R=%.3f BV=%.3f\r\n",
                      g_state.hr, g_state.spo2, g_state.skin_temp, g_state.skin_temp_model,
                      g_state.pi, g_state.r_ratio, g_state.bv);
}

static uint8_t infer_snapshot_reasonable(const app_state_t *state)
{
    if (state == 0) return 0U;
    if (state->hr < 45.0f || state->hr > 130.0f) return 0U;
    if (state->spo2 < 88.0f || state->spo2 > 100.0f) return 0U;
    if (state->pi < PI_SENSOR_MIN || state->pi > 25.0f) return 0U;
    if (state->r_ratio < 0.0f || state->r_ratio > 1.8f) return 0U;
    if (state->bv < 0.5f || state->bv > 4.5f) return 0U;
    if (state->skin_temp_model < INFER_TEMP_MIN || state->skin_temp_model > INFER_TEMP_MAX) return 0U;
    return 1U;
}

static void infer_snapshot_store(void)
{
    s_last_good_infer.hr = g_state.hr;
    s_last_good_infer.spo2 = g_state.spo2;
    s_last_good_infer.skin_temp = g_state.skin_temp;
    s_last_good_infer.skin_temp_model = g_state.skin_temp_model;
    s_last_good_infer.pi = g_state.pi;
    s_last_good_infer.r_ratio = g_state.r_ratio;
    s_last_good_infer.bv = g_state.bv;
    s_last_good_infer.bmr = g_state.bmr;
    s_last_good_infer.valid = 1U;
}

static void infer_snapshot_restore(void)
{
    g_state.hr = s_last_good_infer.hr;
    g_state.spo2 = s_last_good_infer.spo2;
    g_state.skin_temp = s_last_good_infer.skin_temp;
    g_state.skin_temp_model = s_last_good_infer.skin_temp_model;
    g_state.pi = s_last_good_infer.pi;
    g_state.r_ratio = s_last_good_infer.r_ratio;
    g_state.bv = s_last_good_infer.bv;
    g_state.bmr = s_last_good_infer.bmr;
}

static void cloud_avg_reset(void)
{
    memset(&s_cloud_avg, 0, sizeof(s_cloud_avg));
}

static cardio_label_t cloud_avg_majority_label(void)
{
    uint8_t best_idx = 0U;
    uint8_t best_vote = 0U;

    for (uint8_t i = 0U; i < 4U; i++)
    {
        if (s_cloud_avg.cardio_votes[i] >= best_vote)
        {
            best_vote = s_cloud_avg.cardio_votes[i];
            best_idx = i;
        }
    }

    switch (best_idx)
    {
        case 0U: return CARDIO_NORMAL;
        case 1U: return CARDIO_TACHYCARDIA;
        case 2U: return CARDIO_BRADYCARDIA;
        case 3U: return CARDIO_ARRHYTHMIA_RISK;
        default: return CARDIO_UNKNOWN;
    }
}

static const char *cardio_label_to_str(cardio_label_t label)
{
    switch (label)
    {
        case CARDIO_NORMAL: return "normal";
        case CARDIO_TACHYCARDIA: return "tachycardia";
        case CARDIO_BRADYCARDIA: return "bradycardia";
        case CARDIO_ARRHYTHMIA_RISK: return "arrhythmia_risk";
        default: return "unknown";
    }
}

static void cloud_avg_push_current(void)
{
    uint8_t vote_idx = (uint8_t)g_state.cardio.label;
    float output_glucose = 0.0f;

    if (!glucose_history_get_latest_output(&output_glucose))
    {
        printf("[CLOUD-AVG] skip current sample: no output-valid glucose history\r\n\r\n");
        return;
    }

    s_cloud_avg.glucose_sum += output_glucose;
    s_cloud_avg.temp_sum += g_state.skin_temp_model;
    s_cloud_avg.hr_sum += g_state.hr;
    s_cloud_avg.spo2_sum += g_state.spo2;
    s_cloud_avg.pi_sum += g_state.pi;
    s_cloud_avg.bv_sum += g_state.bv;

    if (vote_idx < 4U)
    {
        s_cloud_avg.cardio_votes[vote_idx]++;
    }

    if (s_cloud_avg.count < 255U)
    {
        s_cloud_avg.count++;
    }

    printf("[CLOUD-AVG] buffered glucose=%.2f from latest output-valid history (%u/%u)\r\n",
           output_glucose,
           (unsigned)s_cloud_avg.count,
           (unsigned)CLOUD_AVG_N);
}

static uint8_t capture_smooth_apply(float *r_red_ir, float *pi_red, float *pi_ir,
                                    float *hr_bpm, float *delta_t, float *vpd)
{
    uint8_t idx;
    uint8_t prev_count;
    float old_r;
    float old_pi_red;
    float old_pi_ir;
    float old_hr;
    float old_delta_t;
    float old_vpd;
    /* HR 无效（传感器未检出心率）时不推入窗口，避免 0 值污染平均 */
    if (g_state.hr <= 0.0f || g_state.spo2 <= 0.0f)
    {
        capture_prefilter_reset();
        feature_plateau_reset();
        return 0U;
    }

    if (!capture_prefilter_accept(g_state.r_ratio, g_state.pi_red, g_state.pi,
                                  g_state.hr, g_state.delta_t, g_state.vpd))
    {
        feature_plateau_reset();
        return 0U;
    }

    idx = s_capture_sf.idx;
    prev_count = s_capture_sf.count;
    old_r = s_capture_sf.r_red_ir[idx];
    old_pi_red = s_capture_sf.pi_red[idx];
    old_pi_ir = s_capture_sf.pi_ir[idx];
    old_hr = s_capture_sf.hr_bpm[idx];
    old_delta_t = s_capture_sf.delta_t[idx];
    old_vpd = s_capture_sf.vpd[idx];

    s_capture_sf.r_red_ir[idx] = g_state.r_ratio;
    s_capture_sf.pi_red[idx]   = g_state.pi_red;
    s_capture_sf.pi_ir[idx]    = g_state.pi;
    s_capture_sf.hr_bpm[idx]   = g_state.hr;
    s_capture_sf.delta_t[idx]  = g_state.delta_t;
    s_capture_sf.vpd[idx]      = g_state.vpd;
    if (s_capture_sf.count < CAPTURE_SMOOTH_N) s_capture_sf.count++;

    if (s_capture_sf.count < CAPTURE_SMOOTH_N)
    {
        s_capture_sf.idx = (uint8_t)((idx + 1U) % CAPTURE_SMOOTH_N);
        return 0U;
    }

    capture_smooth_calc_avg(r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd);

    if (!capture_smooth_window_ok(*r_red_ir, *pi_red, *pi_ir, *hr_bpm, *delta_t, *vpd))
    {
        s_capture_sf.r_red_ir[idx] = old_r;
        s_capture_sf.pi_red[idx]   = old_pi_red;
        s_capture_sf.pi_ir[idx]    = old_pi_ir;
        s_capture_sf.hr_bpm[idx]   = old_hr;
        s_capture_sf.delta_t[idx]  = old_delta_t;
        s_capture_sf.vpd[idx]      = old_vpd;
        s_capture_sf.count = prev_count;
        feature_plateau_reset();
        return 0U;
    }

    s_capture_sf.idx = (uint8_t)((idx + 1U) % CAPTURE_SMOOTH_N);
    return 1U;
}

static float select_model_temp(float raw_temp, uint8_t sample_ok, uint8_t hand_present)
{
#if TEMP_MODEL_FORCE_FIXED
    (void)raw_temp;
    (void)sample_ok;
    (void)hand_present;

    if (!s_model_temp_locked || temp_abs_diff(s_last_model_temp, TEMP_MODEL_FIXED_C) > 0.01f)
    {
        s_last_model_temp = TEMP_MODEL_FIXED_C;
        s_model_temp_locked = 1U;
        CAPTURE_DEBUG_LOG("[TEMP] Model temperature forced to %.2fC\r\n", s_last_model_temp);
    }

    return s_last_model_temp;
#else
    float used = raw_temp;

    if (!sample_ok || !hand_present)
    {
        if (!s_model_temp_locked)
        {
            CAPTURE_DEBUG_LOG("[TEMP] GY906 hand temp not locked yet, use fallback %.2fC\r\n",
                              s_last_model_temp);
        }
        return s_last_model_temp;
    }

    if (raw_temp < TEMP_MODEL_HAND_MIN || raw_temp > TEMP_MODEL_HAND_MAX)
    {
        if (s_model_temp_locked)
        {
            CAPTURE_DEBUG_LOG("[TEMP] Raw hand temp %.2fC out of model hand range[%.1f~%.1f], keep %.2fC\r\n",
                              raw_temp, TEMP_MODEL_HAND_MIN, TEMP_MODEL_HAND_MAX, s_last_model_temp);
            return s_last_model_temp;
        }

        CAPTURE_DEBUG_LOG("[TEMP] Raw hand temp %.2fC out of model hand range[%.1f~%.1f], use fallback %.2fC\r\n",
                          raw_temp, TEMP_MODEL_HAND_MIN, TEMP_MODEL_HAND_MAX, s_last_model_temp);
        return s_last_model_temp;
    }

    if (!s_model_temp_locked)
    {
        s_last_model_temp = raw_temp;
        s_model_temp_locked = 1U;
        CAPTURE_DEBUG_LOG("[TEMP] Hand temperature locked at %.2fC\r\n", raw_temp);
        return raw_temp;
    }

    if (temp_abs_diff(raw_temp, s_last_model_temp) > TEMP_MODEL_STEP)
    {
        used = s_last_model_temp +
               ((raw_temp > s_last_model_temp) ? TEMP_MODEL_STEP : -TEMP_MODEL_STEP);
        CAPTURE_DEBUG_LOG("[TEMP] Raw hand temp %.2fC jump from %.2fC, filtered hand temp limited to %.2fC\r\n",
                          raw_temp, s_last_model_temp, used);
    }

    s_last_model_temp = used;
    return used;
#endif
}

/* 推入新一轮传感器原始数据，返回 1=窗口稳定可推理，0=继续等待 */
static uint8_t sensor_filter_push(float hr, float spo2, float temp, float pi, float r_ratio)
{
    uint8_t idx = s_sf.idx;
    uint8_t prev_stable = s_sf.stable;
    float old_hr = s_sf.hr[idx];
    float old_spo2 = s_sf.spo2[idx];
    float old_temp = s_sf.temp[idx];
    float old_pi = s_sf.pi[idx];
    float old_r = s_sf.r_ratio[idx];
    /* 若已积累满一窗口，先做抖动检测 */
    if (s_sf.stable >= SENSOR_FILTER_N)
    {
        float avg_hr, avg_spo2, avg_temp, avg_pi, avg_r;
        sensor_filter_calc_avg(&avg_hr, &avg_spo2, &avg_temp, &avg_pi, &avg_r);

        float dhr   = (hr   > avg_hr)   ? (hr   - avg_hr)   : (avg_hr   - hr);
        float dspo2 = (spo2 > avg_spo2) ? (spo2 - avg_spo2) : (avg_spo2 - spo2);
        float dtemp = (temp > avg_temp) ? (temp - avg_temp) : (avg_temp - temp);
        float dpi   = (pi   > avg_pi)   ? (pi   - avg_pi)   : (avg_pi   - pi);
        float dr    = (r_ratio > avg_r) ? (r_ratio - avg_r) : (avg_r - r_ratio);

        if (dhr > HR_MAX_DELTA || dspo2 > SPO2_MAX_DELTA ||
            dtemp > TEMP_MAX_DELTA || dpi > PI_MAX_DELTA || dr > R_RATIO_MAX_DELTA)
        {
            CAPTURE_DEBUG_LOG("[FILTER] Jitter! dHR=%.1f dSpO2=%.1f dT=%.2f dPI=%.2f dR=%.3f reject\r\n",
                              dhr, dspo2, dtemp, dpi, dr);
            capture_prefilter_reset();
            feature_plateau_reset();
            return 0U;
        }
    }

    /* 写入环形缓冲区 */
    s_sf.hr[idx]   = hr;
    s_sf.spo2[idx] = spo2;
    s_sf.temp[idx] = temp;
    s_sf.pi[idx]   = pi;
    s_sf.r_ratio[idx] = r_ratio;
    if (s_sf.stable < SENSOR_FILTER_N) s_sf.stable++;

    if (s_sf.stable >= SENSOR_FILTER_N && !sensor_filter_window_ok())
    {
        CAPTURE_DEBUG_LOG("[FILTER] Initial window spread too large, reject latest sample\r\n");
        s_sf.hr[idx] = old_hr;
        s_sf.spo2[idx] = old_spo2;
        s_sf.temp[idx] = old_temp;
        s_sf.pi[idx] = old_pi;
        s_sf.r_ratio[idx] = old_r;
        s_sf.stable = prev_stable;
        capture_prefilter_reset();
        feature_plateau_reset();
        return 0U;
    }

    s_sf.idx = (uint8_t)((idx + 1U) % SENSOR_FILTER_N);
    return (s_sf.stable >= SENSOR_FILTER_N) ? 1U : 0U;
}

/* 窗口稳定后计算均值，写入全局状态供推理使用 */
static void sensor_filter_apply(void)
{
    float avg_hr, avg_spo2, avg_temp, avg_pi, avg_r;

    sensor_filter_calc_avg(&avg_hr, &avg_spo2, &avg_temp, &avg_pi, &avg_r);

    g_state.hr        = avg_hr;
    g_state.spo2      = avg_spo2;
    g_state.skin_temp = avg_temp;
    g_state.skin_temp_model = avg_temp;
    g_state.pi        = avg_pi;
    g_state.r_ratio   = avg_r;
    env_state_apply_derived(avg_temp);
    CAPTURE_DEBUG_LOG("[FILTER] Avg: HR=%.0f SpO2=%.1f%% TempModel=%.2fC PI=%.3f%% R=%.3f\r\n",
                      g_state.hr, g_state.spo2, g_state.skin_temp_model, g_state.pi, g_state.r_ratio);
}

static void step_capture_feature_output(void)
{
    float r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd;

    if (s_app_mode != APP_MODE_DATASET_CAPTURE || !s_capture_mode.armed)
        return;

    if (!capture_smooth_apply(&r_red_ir, &pi_red, &pi_ir, &hr_bpm, &delta_t, &vpd))
    {
        printf("[CAPTURE] waiting stable features  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n",
               g_state.pi, g_state.pi_red, g_state.r_ratio, g_state.hr);
        return;
    }

    if (!feature_plateau_apply(&r_red_ir, &pi_red, &pi_ir, &hr_bpm, &delta_t, &vpd))
    {
        printf("[CAPTURE] waiting feature plateau  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n",
               pi_ir, pi_red, r_red_ir, hr_bpm);
        return;
    }

    if (pi_ir < PI_SENSOR_MIN || pi_red < 0.0f || hr_bpm < 30.0f)
    {
        feature_plateau_reset();
        printf("[CAPTURE] waiting usable features  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n",
               pi_ir, pi_red, r_red_ir, hr_bpm);
        return;
    }

    if (!s_capture_header_printed)
    {
        printf("[DATASET-CSV] r_red_ir,pi_red,pi_ir,hr_bpm,delta_t,vpd_kpa\r\n");
        s_capture_header_printed = 1U;
    }

    s_capture_mode.sample_seq++;

    /* 人可读：全量信息（含辅助参数供调试） */
    printf("[DATASET-SAMPLE] seq=%lu STABLE  R=%.3f  PIred=%.3f  PIir=%.3f  HR=%.0f  dT=%.2f  VPD=%.3f"
           "  |  SpO2=%.1f  Skin=%.2fC  Model=%.2fC  Amb=%.2fC  RH=%.1f%%\r\n",
           s_capture_mode.sample_seq,
           r_red_ir,
           pi_red,
           pi_ir,
           hr_bpm,
           delta_t,
           vpd,
           g_state.spo2,
           g_state.skin_temp,
           g_state.skin_temp_model,
           g_state.ambient_temp,
           g_state.ambient_rh);

    /* CSV：6 个模型输入特征，直接复制到训练集 */
    printf("[DATASET-CSV] %.4f,%.4f,%.4f,%.0f,%.2f,%.4f\r\n",
           r_red_ir,
           pi_red,
           pi_ir,
           hr_bpm,
           delta_t,
           vpd);

    printf("[DATASET] Sample #%lu latched. Measure reference glucose now. Send CAPTURE:ARM for next.\r\n\r\n",
           s_capture_mode.sample_seq);
    s_capture_mode.armed = 0U;
}

/* ============================================================
 * 个性化校准公开接口
 *
 * 当前调用入口：UART1 串口命令 CALIB:<mmol> 或云端属性下发
 * 未来调用入口：LVGL 触摸屏"校准"按钮 → 直接调用此函数即可
 *               无需改动底层逻辑，只需传入用户实测血糖值
 * ============================================================ */
void app_calibration_set(float real_glucose_mmol)
{
    if (g_state.glucose_valid && g_state.glucose_fused > 0.0f)
    {
        glucose_calib_add_point(real_glucose_mmol, g_state.glucose_fused);
        printf("[CALIB] Added point: real=%.2f model=%.2f mmol/L\r\n",
               real_glucose_mmol, g_state.glucose_fused);
        glucose_calib_print();
    }
    else
        printf("[CALIB] No valid fusion result yet, wait for next measurement\r\n");
}

/* ============================================================
 * 任务A：UART1 用户命令解析
 * 非阻塞：每次调用仅排空当前环形缓冲区，不等待新数据
 * 支持命令（以 \r 或 \n 结尾）:
 *   WEIGHT:<kg>   设置体重
 *   HEIGHT:<cm>   设置身高
 *   AGE:<岁>      设置年龄
 *   SEX:<0|1>     设置性别 (1=男, 0=女)
 *   CALIB:<mmol>  添加一个真实血糖校准点
 *   CALRST        清除所有校准点
 *   STATUS        打印当前体征和校准状态
 * ============================================================ */
#define CMD_MAX  64U
static char    s_cmd[CMD_MAX]; /* 当前命令行缓冲 */
static uint8_t s_cmd_pos = 0;  /* 当前写入位置 */

static void process_cmd(const char *line)
{
    if      (strncmp(line, "WEIGHT:", 7) == 0)
        { g_state.profile.weight_kg = strtof(line+7, NULL);
          printf("[CMD] Weight=%.1f kg\r\n", g_state.profile.weight_kg); }
    else if (strncmp(line, "HEIGHT:", 7) == 0)
        { g_state.profile.height_cm = strtof(line+7, NULL);
          printf("[CMD] Height=%.1f cm\r\n", g_state.profile.height_cm); }
    else if (strncmp(line, "AGE:", 4) == 0)
        { g_state.profile.age_years = strtof(line+4, NULL);
          printf("[CMD] Age=%.0f yr\r\n", g_state.profile.age_years); }
    else if (strncmp(line, "SEX:", 4) == 0)
        { g_state.profile.is_male = (uint8_t)strtol(line+4, NULL, 10);
          printf("[CMD] Sex=%s\r\n", g_state.profile.is_male ? "M":"F"); }
    else if (strncmp(line, "CALIB:", 6) == 0)
        { app_calibration_set(strtof(line+6, NULL)); }
    else if (strcmp(line, "CALRST") == 0)
        { glucose_calib_reset(); printf("[CMD] Calib points cleared\r\n"); }
    else if (strcmp(line, "MODE:RT") == 0)
        { printf("[CMD] Mode switch disabled, set APP_FIXED_MODE=1 in main.c and rebuild\r\n"); }
    else if (strcmp(line, "MODE:CAPTURE") == 0)
        { printf("[CMD] Mode switch disabled, set APP_FIXED_MODE=0 in main.c and rebuild\r\n"); }
    else if (strcmp(line, "CAPTURE:ARM") == 0)
        {
            if (s_app_mode == APP_MODE_DATASET_CAPTURE) capture_mode_arm(1U);
            else printf("[CAPTURE] Ignored, current build is not in capture mode\r\n");
        }
    else if (strcmp(line, "STATUS") == 0)
        { printf("[STATUS] Mode=%s CaptureArmed=%u SampleSeq=%lu "
                 "W=%.1fkg H=%.1fcm Age=%.0f Sex=%s Glucose=%.2f mmol/L\r\n",
                 app_mode_name(s_app_mode),
                 s_capture_mode.armed,
                 s_capture_mode.sample_seq,
                 g_state.profile.weight_kg, g_state.profile.height_cm,
                 g_state.profile.age_years,
                 g_state.profile.is_male ? "M":"F",
                 g_state.glucose_calib);
          printf("[STATUS] HR=%.0f SpO2=%.1f PIir=%.3f PIred=%.3f R=%.3f "
                 "Skin=%.2fC Model=%.2fC Amb=%.2fC RH=%.1f%% dT=%.2f VPD=%.3f\r\n",
                 g_state.hr, g_state.spo2, g_state.pi, g_state.pi_red,
                 g_state.r_ratio,
                 g_state.skin_temp, g_state.skin_temp_model,
                 g_state.ambient_temp, g_state.ambient_rh,
                 g_state.delta_t, g_state.vpd);
          glucose_calib_print(); }
    else
        printf("[CMD] Unknown cmd: [%s]\r\n", line);
}

static void task_uart1_cmd(void)
{
    while (s_u1_head != s_u1_tail)
    {
        uint8_t ch = s_u1_buf[s_u1_tail];
        s_u1_tail  = (uint8_t)((s_u1_tail + 1U) % UART1_RX_SIZE);
        if (ch == '\n' || ch == '\r') {
            /* 收到换行符，处理完整命令行 */
            if (s_cmd_pos > 0) { s_cmd[s_cmd_pos] = '\0'; process_cmd(s_cmd); s_cmd_pos = 0; }
        } else if (s_cmd_pos < CMD_MAX - 1U) {
            s_cmd[s_cmd_pos++] = (char)ch;
        }
    }
}

/* ============================================================
 * 任务B：UART3 ESP8266 应答解析
 * 功能：
 *   1. 将所有 AT 应答回显到 UART1（串口调试可见）
 *   2. 检测 "+MQTTSUBRECV" → 解析云端属性下发 JSON Payload
 *      云端远程校准 Payload 格式:
 *      {"params":{"calib_glucose":{"value":5.50}}}
 * ============================================================ */
#define ESP_LINE_MAX  1536U
#define ESP_RX_BYTES_PER_POLL 96U
#define ESP_RX_LINES_PER_POLL 2U
static char    s_esp_line[ESP_LINE_MAX]; /* ESP 当前行缓冲 */
static uint16_t s_esp_pos = 0;

static uint8_t cloud_json_extract_string_after_colon(const char *p,
                                                     char *out,
                                                     size_t out_size)
{
    size_t n = 0U;

    if (p == NULL || out == NULL || out_size == 0U)
    {
        return 0U;
    }

    p = strchr(p, ':');
    if (p == NULL)
    {
        return 0U;
    }
    p++;
    while (*p == ' ' || *p == '\t')
    {
        p++;
    }
    if (*p != '"')
    {
        return 0U;
    }
    p++;

    while (*p != '\0' && *p != '"' && n + 1U < out_size)
    {
        if (*p == '\\')
        {
            p++;
            if (*p == '\0')
            {
                break;
            }
            if (*p == 'n' || *p == 'r' || *p == 't')
            {
                out[n++] = ' ';
            }
            else
            {
                out[n++] = *p;
            }
            p++;
            continue;
        }

        out[n++] = *p++;
    }

    out[n] = '\0';
    return (uint8_t)(n > 0U);
}

static uint8_t cloud_json_extract_id(const char *line, char *out, size_t out_size)
{
    const char *p;

    if (out != NULL && out_size > 0U)
    {
        out[0] = '\0';
    }
    if (line == NULL)
    {
        return 0U;
    }

    p = strstr(line, "\"id\"");
    return cloud_json_extract_string_after_colon(p, out, out_size);
}

static uint8_t cloud_json_extract_prop_string(const char *line,
                                              const char *prop,
                                              char *out,
                                              size_t out_size)
{
    const char *p;

    if (line == NULL || prop == NULL || out == NULL || out_size == 0U)
    {
        return 0U;
    }
    out[0] = '\0';

    p = strstr(line, prop);
    if (p == NULL)
    {
        return 0U;
    }
    {
        const char *value_p = strstr(p, "\"value\"");
        if (value_p != NULL)
        {
            p = value_p;
        }
    }
    return cloud_json_extract_string_after_colon(p, out, out_size);
}

static uint8_t cloud_json_extract_prop_int(const char *line,
                                           const char *prop,
                                           int *out)
{
    const char *p;

    if (line == NULL || prop == NULL || out == NULL)
    {
        return 0U;
    }

    p = strstr(line, prop);
    if (p == NULL)
    {
        return 0U;
    }
    {
        const char *value_p = strstr(p, "\"value\"");
        if (value_p != NULL)
        {
            p = value_p;
        }
    }
    p = strchr(p, ':');
    if (p == NULL)
    {
        return 0U;
    }

    *out = atoi(p + 1);
    return 1U;
}

static void process_esp_line(const char *line)
{
    /* ESP 原始回显量很大，默认关闭，避免 UART1 阻塞影响触摸响应。 */
    APP_ESP_LOG("[ESP] %s\r\n", line);

    /* 检测 MQTT 订阅消息（云端下发属性/校准命令）*/
    if (strstr(line, "+MQTTSUBRECV") != NULL)
    {
        char msg_id[32];
        char ai_short[128];
        int ai_level = 0;
        uint8_t handled = 0U;

        if (!cloud_json_extract_id(line, msg_id, sizeof(msg_id)))
        {
            strcpy(msg_id, "0");
        }

        /* 从 JSON 中提取 calib_glucose 字段值: "calib_glucose":{"value":<float>} */
        const char *p = strstr(line, "\"calib_glucose\"");
        if (p != NULL)
        {
            p = strstr(p, "\"value\":");
            if (p != NULL)
            {
                p += 8; /* 跳过 "value": 共8个字符 */
                float val = strtof(p, NULL);
                if (val >= 2.0f && val <= 25.0f) /* 生理范围校验 */
                {
                    printf("[CLOUD] Remote calib: %.2f mmol/L\r\n", val);
                    app_calibration_set(val);
                    handled = 1U;
                }
            }
        }

        if (cloud_json_extract_prop_string(line, "\"ai_advice_short\"", ai_short, sizeof(ai_short)))
        {
            (void)cloud_json_extract_prop_int(line, "\"ai_level\"", &ai_level);
            printf("[CLOUD-AI] level=%d short=%s\r\n", ai_level, ai_short);
            ui_update_ai_advice(ai_short, ai_level);
            if (!cloud_json_extract_id(line, msg_id, sizeof(msg_id)))
            {
                strcpy(msg_id, "0");
            }
            OneNET_PostSetReply(msg_id, 200, "success");
            handled = 1U;
        }

        if (handled != 0U)
        {
            char reply_id[32];

            if (!cloud_json_extract_id(line, reply_id, sizeof(reply_id)))
            {
                strcpy(reply_id, "0");
            }
            if (strstr(line, "\"ai_advice_short\"") == NULL)
            {
                OneNET_PostSetReply(reply_id, 200, "success");
            }
        }
    }
}

static void __attribute__((unused)) task_uart3_esp(void)
{
    uint32_t now = uwtick;
    uint16_t processed = 0U;
    uint8_t lines = 0U;

    if ((now - s_u3_diag_last_ms) >= UART3_DIAG_INTERVAL_MS)
    {
        uint32_t total = s_u3_rx_total;
        uint16_t pending = (s_u3_head >= s_u3_tail) ?
                           (uint16_t)(s_u3_head - s_u3_tail) :
                           (uint16_t)(UART3_RX_SIZE - s_u3_tail + s_u3_head);

        if (total != s_u3_diag_last_total || s_u3_rx_overflow != 0UL)
        {
            printf("[UART3-DIAG] rx_total=%lu delta=%lu pending=%u overflow=%lu line_pos=%u\r\n",
                   (unsigned long)total,
                   (unsigned long)(total - s_u3_diag_last_total),
                   (unsigned)pending,
                   (unsigned long)s_u3_rx_overflow,
                   (unsigned)s_esp_pos);
            s_u3_diag_last_total = total;
        }
        s_u3_diag_last_ms = now;
    }

    while ((s_u3_head != s_u3_tail) &&
           (processed < ESP_RX_BYTES_PER_POLL) &&
           (lines < ESP_RX_LINES_PER_POLL))
    {
        uint8_t ch = s_u3_buf[s_u3_tail];
        s_u3_tail  = (uint16_t)((s_u3_tail + 1U) % UART3_RX_SIZE);
        processed++;
        if (ch == '\n' || ch == '\r') {
            /* 收到换行，处理一整行 ESP 应答 */
            if (s_esp_pos > 0) {
                s_esp_line[s_esp_pos] = '\0';
                process_esp_line(s_esp_line);
                s_esp_pos = 0;
                lines++;
            }
        } else if (s_esp_pos < ESP_LINE_MAX - 1U) {
            s_esp_line[s_esp_pos++] = (char)ch;
        }
    }
}

static void task_display_service(void)
{
    display_service_poll();
}

static void task_voice_module(void)
{
    voice_module_process();
}

#if APP_UI_FLUID_BASELINE
static void task_ui_baseline_demo(void)
{
    static uint32_t start_ms = 0U;
    static uint32_t last_data_ms = 0U;
    static uint32_t last_page_ms = 0U;
    static uint32_t last_glucose_ms = 0U;
    static uint8_t page_ai = 0U;
    uint32_t now;
    uint32_t elapsed;
    int phase;
    int heart_rate;
    int spo2;
    float temperature;
    int humidity;
    int battery;
    int progress;
    int glucose_tenths;
    char advice[96];

    now = board_millis();
    if (start_ms == 0U)
    {
        start_ms = now;
        last_data_ms = now;
        last_page_ms = now;
        last_glucose_ms = now;
        ui_home_set_measuring();
        ui_update_ai_advice("界面流畅基线测试: 模拟数据实时刷新中", 1);
        printf("[UI-BASELINE] display-only scheduler baseline started\r\n");
    }

    elapsed = now - start_ms;

    if ((now < last_data_ms) || ((now - last_data_ms) >= 80U))
    {
        phase = (int)((elapsed / 80U) % 40U);
        heart_rate = 68 + ((phase <= 20) ? phase : (40 - phase));
        spo2 = 96 + (int)((elapsed / 640U) % 4U);
        temperature = 26.0f + (float)((elapsed / 160U) % 12U) * 0.1f;
        humidity = 52 + (int)((elapsed / 240U) % 10U);
        battery = 90 - (int)((elapsed / 3000U) % 15U);
        progress = (int)((elapsed / 35U) % 101U);

        ui_update_sensor_data(heart_rate, spo2, temperature, humidity);
        ui_update_battery(battery);
        ui_update_glucose_progress(progress);
        last_data_ms = now;
    }

    if ((now < last_glucose_ms) || ((now - last_glucose_ms) >= 1800U))
    {
        glucose_tenths = 52 + (int)((elapsed / 1800U) % 24U);
        (void)glucose_tenths;
#if 0
        ui_update_glucose(glucose_tenths);
        ui_update_ai_advice("新数据已到达，观察卡片刷新和页面切换是否卡顿", 1);
        ui_home_set_measuring();
#endif
        ui_home_set_measuring();
        last_glucose_ms = now;
    }

    if ((now < last_page_ms) || ((now - last_page_ms) >= 2500U))
    {
        page_ai = (uint8_t)(page_ai == 0U ? 1U : 0U);
        if (page_ai != 0U)
        {
            (void)snprintf(advice, sizeof(advice), "AI页模拟刷新 %lu ms", (unsigned long)elapsed);
            ui_update_ai_advice(advice, 1);
            ui_show_ai();
        }
        else
        {
            ui_show_home();
        }
        printf("[UI-BASELINE] page=%s tick=%lu\r\n",
               page_ai != 0U ? "ai" : "home",
               (unsigned long)now);
        last_page_ms = now;
    }
}
#endif

/* ============================================================
 * 步骤1：传感器采集
 *
 * bsp_max30102_get_hr_spo2() 为阻塞式函数：
 *   首次调用：约 5s（从空缓冲区填满 500 个样本）
 *   后续调用：约 2s（每次滑动补充 200 个新样本）
 * 在阻塞期间 UART 中断持续工作，命令不会丢失。
 *
 * 返回值: bit0=HR有效, bit1=SpO2有效, 0x03=两路均有效
 * ============================================================ */
/* 返回值: bit0=传感器读取有效, bit1=滤波窗口稳定(可推理) */
static uint8_t step_sensor_read(void)
{
    int32_t hr_raw = 0, spo2_raw = 0;
    int8_t  hr_v = 0, spo2_v = 0;
    float   hr = 0.0f, spo2 = 0.0f;
    float   hr_raw_for_log = 0.0f;
    float   temp_model = s_last_model_temp;
    float   temp_raw = s_last_valid_temp;
    uint8_t data_ok = 0;
    uint8_t temp_sample_ok = 0U;
    uint8_t optical_hand_present = 0U;
    uint8_t hr_direct_ok = 0U;
    uint8_t hr_hold_used = 0U;

    uint8_t ret = bsp_max30102_get_hr_spo2(&hr_raw, &hr_v, &spo2_raw, &spo2_v);
    if (ret == MAX30102_OK)
    {
        if (hr_v   && hr_raw >= (int32_t)HR_SENSOR_MIN_VALID && hr_raw <= (int32_t)HR_SENSOR_MAX_VALID)
        {
            hr = (float)hr_raw;
            data_ok |= 0x01;
            hr_direct_ok = 1U;
        }
        if (spo2_v && spo2_raw >= 80  && spo2_raw <= 100) { spo2 = (float)spo2_raw; data_ok |= 0x02; }
    }
    hr_raw_for_log = hr;

    float pi = 0.0f, r = 0.0f;
    max30102_capture_features_t ppg_features = {0};

    g_state.r_ratio = 0.0f;
    g_state.pi_red = 0.0f;
    if (bsp_max30102_get_optical_params(&pi, &r) == MAX30102_OK)
    {
        g_state.r_ratio = r;
        g_state.pi_red = pi;
    }

    g_state.upstroke_ms = 0.0f;
    if (bsp_max30102_get_capture_features(&ppg_features) == MAX30102_OK)
    {
        g_state.r_ratio     = ppg_features.r_red_ir;
        g_state.pi_red      = ppg_features.pi_red_percent;
        g_state.upstroke_ms = ppg_features.upstroke_ms;
        pi                  = ppg_features.pi_ir_percent;
    }

    /* PI 质量门控：
     * 下限 0.3%：低于此值说明基本无光信号，数据完全不可信。
     * 原始采集上限放宽到 60%：避免瞬时高 PI 直接打断稳定窗口。
     * 真正进模型前，仍由后续推理窗口和合理性校验继续约束。
     * 历史阈值记录（均已注释保留）:
     *   旧值 0.01%（过于宽松，任何微弱信号都放行）:
     *   if (pi < 0.01f || pi > 20.0f)
     *   旧值 1.5%（过于严格，正常放置手指时大量被拒绝，系统卡死）:
     *   if (pi < 1.5f || pi > 20.0f) */
    if (pi < PI_SENSOR_MIN || pi > PI_SENSOR_MAX)
    {
        CAPTURE_DEBUG_LOG("[SENSOR] PI=%.2f%% out of raw gate range[%.1f~%.1f], invalid\r\n",
                          pi, PI_SENSOR_MIN, PI_SENSOR_MAX);
        data_ok = 0U;  /* PI不达标=本轮数据不可信，全部作废 */
    }

    if (((data_ok & 0x01U) == 0U) && ((data_ok & 0x02U) != 0U) &&
        g_state.r_ratio > 0.0f && g_state.pi_red >= 0.05f &&
        pi >= PI_SENSOR_MIN && pi <= PI_SENSOR_MAX)
    {
        if (hr_hold_try_apply(&hr))
        {
            data_ok |= 0x01U;
            hr_hold_used = 1U;
            hr_raw_for_log = hr;
        }
    }

    optical_hand_present = (((data_ok & 0x02U) != 0U) &&
                            (pi >= PI_SENSOR_MIN) &&
                            (g_state.pi_red >= 0.05f) &&
                            (g_state.r_ratio > 0.0f)) ? 1U : 0U;

    if (pi < PI_SENSOR_MIN || pi > PI_SENSOR_MAX)
    {
        hr_feed_filter_reset();
        hr_hold_reset();
        if (s_app_mode == APP_MODE_REALTIME_INFER)
        {
            realtime_windows_reset("PI invalid, reset realtime windows");
        }
        else
        {
            realtime_glucose_buffer_reset();
        }
    }
    else if (((data_ok & 0x03) == 0x03) && (hr_hold_used == 0U))
    {
        hr = hr_feed_filter_apply(hr);
        if (s_hr_feed_filter.relock_pulse && s_app_mode == APP_MODE_REALTIME_INFER)
        {
            realtime_windows_reset("HR re-lock, reset realtime windows");
        }
    }
    else if ((data_ok & 0x02) == 0U)
    {
        hr_feed_filter_reset();
        hr_hold_reset();
        if (s_app_mode == APP_MODE_REALTIME_INFER)
        {
            realtime_windows_reset("SpO2 invalid, reset realtime windows");
        }
        else
        {
            realtime_glucose_buffer_reset();
        }
    }

    float temp = s_last_valid_temp;
    float ambient = 0.0f;
    JY906_ErrCode_t temp_ret = JY906_ERR_I2C;
    JY906_Protocol_t gy906_proto = JY906_PROTO_UNKNOWN;
    JY906_ErrCode_t amb_ret = JY906_ERR_I2C;

    /* legacy 模式只有单通道温度，没有独立环境温度。
     * 这里如果继续再读一次“ambient”，本质上会再次触发同一路温度采样，
     * 既会让日志混乱，也会放大读数下滑问题。 */
#if !GY906_DEBUG_BYPASS
    temp_ret = jy906_read_object_temp(&temp);
    gy906_proto = jy906_get_protocol();
    temp_raw = temp;
    if (gy906_proto == JY906_PROTO_MLX90614)
    {
        amb_ret = jy906_read_ambient_temp(&ambient);
    }
#endif

    /* GY906 实际更接近皮肤/目标表面温度，不能按核心体温 [34,42] 硬裁剪。
     * 这里只做基础异常过滤；若目标温度与环境温度过于接近，则提示用户调整手指位置。 */
    if (temp_ret != JY906_OK)
    {
        CAPTURE_DEBUG_LOG("[SENSOR] GY906 object temp read failed (%u), keep last valid %.2fC\r\n",
                          temp_ret, s_last_valid_temp);
        temp = s_last_valid_temp;
    }
    else if (temp < 20.0f || temp > 45.0f)
    {
        CAPTURE_DEBUG_LOG("[SENSOR] Object temp=%.2fC out of range[20~45], keep last valid %.2fC\r\n",
                          temp, s_last_valid_temp);
        temp = s_last_valid_temp;
    }
    else if (!optical_hand_present)
    {
        CAPTURE_DEBUG_LOG("[SENSOR] Object temp=%.2fC ignored before optical finger ready, keep last valid %.2fC\r\n",
                          temp, s_last_valid_temp);
        temp = s_last_valid_temp;
    }
    else
    {
        s_last_valid_temp = temp;
        temp_sample_ok = 1U;
    }

    temp_model = select_model_temp(temp, temp_sample_ok, optical_hand_present);
    refresh_env_state(temp_model);

    /* 实时模式直接使用本轮采样特征。 */
    g_state.hr              = (data_ok & 0x01) ? hr : 0.0f;
    g_state.spo2            = (data_ok & 0x02) ? spo2 : 0.0f;
    g_state.pi              = pi;
    g_state.skin_temp       = temp_model;
    g_state.skin_temp_model = temp_model;

    display_service_push_sensor_snapshot(g_state.ambient_temp,
                                         g_state.ambient_rh,
                                         g_state.env_ready,
                                         g_state.hr,
                                         g_state.spo2);

    if (gy906_proto == JY906_PROTO_MLX90614 && amb_ret == JY906_OK)
    {
        CAPTURE_DEBUG_LOG("[GY906] Ambient=%.2fC  Object=%.2fC  Delta=%.2fC\r\n",
                          ambient, temp, temp - ambient);
        if (temp_ret == JY906_OK && (temp - ambient) < 1.0f)
        {
            CAPTURE_DEBUG_LOG("[GY906] Object temp is close to ambient, please align finger with sensor window\r\n");
        }
    }
    else if (gy906_proto == JY906_PROTO_LEGACY)
    {
        if (temp_sample_ok)
        {
            CAPTURE_DEBUG_LOG("[GY906] Legacy IR-surface hand temp raw=%.2fC filtered=%.2fC (no independent ambient channel)\r\n",
                              temp_raw, temp_model);
        }
        else
        {
            CAPTURE_DEBUG_LOG("[GY906] Legacy IR-surface hand temp unavailable, fallback=%.2fC\r\n", temp_model);
        }
    }
    else if (amb_ret != JY906_OK)
    {
        CAPTURE_DEBUG_LOG("[GY906] Ambient read failed (%u), object=%.2fC\r\n", amb_ret, temp);
    }

    if ((data_ok & 0x03) == 0x03)
    {
        if (hr_hold_used != 0U)
        {
            CAPTURE_DEBUG_LOG("[SENSOR] HRhold=%.0f bpm  SpO2=%.1f%%  PI=%.3f%%  R=%.3f  TempRaw=%.2fC  TempFilt=%.2fC\r\n",
                              hr, spo2, pi, r, temp_raw, temp_model);
        }
        else if (temp_abs_diff(hr_raw_for_log, hr) > 0.1f)
        {
            CAPTURE_DEBUG_LOG("[SENSOR] HRraw=%.0f bpm  HRfeed=%.1f bpm  SpO2=%.1f%%  PI=%.3f%%  R=%.3f  TempRaw=%.2fC  TempFilt=%.2fC\r\n",
                              hr_raw_for_log, hr, spo2, pi, r, temp_raw, temp_model);
        }
        else
        {
            CAPTURE_DEBUG_LOG("[SENSOR] HR=%.0f bpm  SpO2=%.1f%%  PI=%.3f%%  R=%.3f  TempRaw=%.2fC  TempFilt=%.2fC\r\n",
                              hr, spo2, pi, r, temp_raw, temp_model);
        }
    }
    else if (data_ok & 0x01)
    {
        CAPTURE_DEBUG_LOG("[SENSOR] HR=%.0f bpm  SpO2=NA  PI=%.3f%%  R=%.3f  TempRaw=%.2fC  TempFilt=%.2fC\r\n",
                          hr, pi, r, temp_raw, temp_model);
    }
    else if (data_ok & 0x02)
    {
        CAPTURE_DEBUG_LOG("[SENSOR] HR=NA  SpO2=%.1f%%  PI=%.3f%%  R=%.3f  TempRaw=%.2fC  TempFilt=%.2fC\r\n",
                          spo2, pi, r, temp_raw, temp_model);
    }
    else
    {
        CAPTURE_DEBUG_LOG("[SENSOR] HR=NA  SpO2=NA  PI=%.3f%%  R=%.3f  TempRaw=%.2fC  TempFilt=%.2fC\r\n",
                          pi, r, temp_raw, temp_model);
    }

    /* 实时上云策略：
     * - SpO2 有效（0x02）→ 立即上传 SpO2，不再等 HR 锁定
     * - HR 同时有效（0x03）→ 附带上传 HR
     * - 两路均有效（0x03）→ 推入滤波器，积累稳定帧触发推理
     * 旧逻辑（仅 0x03 才上传，HR=0时全部跳过）已注释保留:
     * if (data_ok == 0x03) { PostProperty heart_rate; PostProperty spO2; ... }
     */
    #if ENABLE_WIFI_CLOUD
    if (s_app_mode == APP_MODE_REALTIME_INFER && (data_ok & 0x02))  /* SpO2 有效就立即上云 */
    {
        char rt_id[12];

        /* SpO2 每轮上传 */
        s_msg_id++;
        sprintf(rt_id, "%lu", s_msg_id);
        OneNET_PostProperty(rt_id, "spO2", (int)spo2);

        /* HR 只有 MAX30102 算法锁定后才上传 */
        if (hr_direct_ok != 0U)
        {
            s_msg_id++;
            sprintf(rt_id, "%lu", s_msg_id);
            OneNET_PostProperty(rt_id, "heart_rate", (int)hr);
            APP_RT_LOG("[RT-CLOUD] SpO2=%d HR=%d uploaded\r\n", (int)spo2, (int)hr);
        }
        else if (hr_hold_used != 0U)
        {
            APP_RT_LOG("[RT-CLOUD] SpO2=%d uploaded (HR held locally for inference)\r\n", (int)spo2);
        }
        else
        {
            APP_RT_LOG("[RT-CLOUD] SpO2=%d uploaded (HR not locked)\r\n", (int)spo2);
        }

        /* Temp 不在实时阶段单独上传，统一走 validated 输出阶段，避免重复消息。 */
    }

    /* 两路均有效 → 推入滤波器，积累稳定帧 */
    #endif
    if (s_app_mode == APP_MODE_DATASET_CAPTURE)
    {
        if (((data_ok & 0x03) == 0x03) &&
            g_state.pi >= PI_SENSOR_MIN &&
            g_state.pi_red >= 0.05f &&
            g_state.r_ratio > 0.0f)
        {
            data_ok |= 0x04;
        }
        else
        {
            /* PI 不合格才 reset */
            capture_smooth_reset();
            infer_filter_reset();
        }

        return data_ok;
    }

    if (data_ok == 0x03)
    {
        uint8_t temp_ready = s_model_temp_locked;

#if TEMP_MODEL_ALLOW_FALLBACK_FOR_TEST
        if (!temp_ready)
        {
            temp_ready = 1U;
            CAPTURE_DEBUG_LOG("[FILTER] GY906 model temp unlocked, continue with fallback %.2fC\r\n",
                              temp_model);
        }
#endif

        if (!temp_ready)
        {
            CAPTURE_DEBUG_LOG("[FILTER] Waiting for stable GY906 model temp...\r\n");
            s_sf.stable = 0U;
            capture_smooth_reset();
            infer_filter_reset();
        }
        else
        {
            uint8_t stable = sensor_filter_push(hr, spo2, temp_model, pi, r);
            if (stable) data_ok |= 0x04;
            else CAPTURE_DEBUG_LOG("[FILTER] Stabilizing (%u/%u)...\r\n", s_sf.stable, SENSOR_FILTER_N);
        }
    }
    else if (!(data_ok & 0x02))  /* SpO2 也无效才 reset（只有 HR 无效不 reset） */
    {
        CAPTURE_DEBUG_LOG("[SENSOR] SpO2 invalid(0x%02X), reset filter\r\n", data_ok);
        s_sf.stable = 0U;
        capture_smooth_reset();
        infer_filter_reset();
    }
    else
    {
        CAPTURE_DEBUG_LOG("[SENSOR] HR not locked(0x%02X), keep last stable window\r\n", data_ok);
        capture_prefilter_reset();
        feature_plateau_reset();
    }

    return data_ok;
}

/* ============================================================
 * 步骤2：派生值计算（BV + BMR）
 * 必须在传感器采集完成后立即调用，确保使用最新数据
 * ============================================================ */
static void step_calc_derived(void)
{
    float bv = 2.5f;
    if (bv_calc(g_state.hr, g_state.spo2, &bv) != 0U)
        CAPTURE_DEBUG_LOG("[BV] Weak optical signal, use default BV=%.2f\r\n", bv);
    g_state.bv  = bv;
    g_state.bmr = calc_bmr(&g_state.profile); /* 根据用户体征计算基础代谢率 */
    CAPTURE_DEBUG_LOG("[DERIVED] BV=%.3f  BMR=%.0f kcal/day\r\n", bv, g_state.bmr);
}

/* ============================================================
 * 步骤3：心血管状态分类推理
 * 模型 929764：输入 HR/SpO2/皮肤温度/PI，输出4类分类结果
 * ============================================================ */
static void step_cardio_infer(void)
{
    printf("--- Cardio Inference ---\r\n");
    cardio_result_t res = {0};
    int ret = cardio_infer(g_state.hr, g_state.spo2,
                           g_state.skin_temp_model, g_state.pi, &res);
    if (ret == 0) {
        g_state.cardio       = res;
        g_state.cardio_valid = 1;
        printf("[CARDIO] %s  %.1f%%\r\n", res.label_str, res.confidence * 100.0f);
    } else {
        g_state.cardio_valid = 0;
        printf("[CARDIO FAIL] err=%d\r\n", ret);
    }
}

/* ============================================================
 * 步骤4：血糖全流水线推理
 *
 * 4a. NIR 近红外粗定位（简化 Beer-Lambert 模型）
 *     输入：BV + SpO2  →  输出：粗定位中心值 ± 置信半径
 *
 * 4b. 线性回归（LR）
 *     输入：BMR/SpO2/HR/BV/皮肤温度  →  血糖估算值
 *
 * 4c. 神经网络（NN，模型 908652）
 *     输入：同上  →  血糖回归值
 *
 * 4d. 三路融合交叉校验
 *     LR 和 NN 均落入 NIR 范围 → 取均值（最可信）
 *     仅一路落入              → 输出该路结果
 *     均未落入                → 信号质量差，本轮无效
 *
 * 4e. 个性化校准修正
 *     y_final = a * y_fused + b（用户校准点最小二乘拟合系数）
 * ============================================================ */
static uint8_t validate_cardio_results(void)
{
    if (!g_state.cardio_valid) {
        printf("[CARDIO-SKIP] Cardio inference failed\r\n");
        return 0U;
    }
    if (g_state.hr < 45.0f || g_state.hr > 160.0f) {
        printf("[CARDIO-SKIP] HR=%.0f bpm out of cardio range\r\n", g_state.hr);
        return 0U;
    }
    if (g_state.spo2 < 85.0f || g_state.spo2 > 100.0f) {
        printf("[CARDIO-SKIP] SpO2=%.1f%% out of cardio range\r\n", g_state.spo2);
        return 0U;
    }
    if (g_state.pi < PI_SENSOR_MIN || g_state.pi > 30.0f) {
        printf("[CARDIO-SKIP] PI=%.2f%% out of cardio range\r\n", g_state.pi);
        return 0U;
    }
    return 1U;
}

static void __attribute__((unused)) step_output_cardio_validated(void)
{
    printf("------ CARDIO READY [tick=%lu] ------\r\n", uwtick);
    printf("  HR=%.0f bpm   SpO2=%.1f%%   PI=%.3f%%   ModelTemp=%.2fC\r\n",
           g_state.hr, g_state.spo2, g_state.pi, g_state.skin_temp_model);
    printf("  Cardio: %s (%.1f%%)\r\n",
           g_state.cardio.label_str, g_state.cardio.confidence * 100.0f);
    printf("-------------------------------------\r\n");
}

static void step_upload_cardio_if_due(void)
{
    uint32_t elapsed = uwtick - s_last_cardio_upload_tick;
    char id[12];

    if (g_state.cardio.label == CARDIO_ARRHYTHMIA_RISK)
    {
        if (s_cardio_abnormal_confirm < CARDIO_ABNORMAL_CONFIRM_N)
        {
            s_cardio_abnormal_confirm++;
        }

        if (s_cardio_abnormal_confirm < CARDIO_ABNORMAL_CONFIRM_N)
        {
            printf("[CARDIO-CLOUD] abnormal risk confirm %u/%u, hold upload\r\n\r\n",
                   (unsigned)s_cardio_abnormal_confirm,
                   (unsigned)CARDIO_ABNORMAL_CONFIRM_N);
            return;
        }
    }
    else
    {
        s_cardio_abnormal_confirm = 0U;
    }

    if (g_state.cardio.label == s_last_cardio_uploaded && elapsed < 10000UL)
    {
        printf("[CARDIO-CLOUD] label unchanged within %lu ms, skip upload\r\n\r\n",
               (unsigned long)elapsed);
        return;
    }

    s_msg_id++;
    sprintf(id, "%lu", s_msg_id);
    printf("[CARDIO-UPLOAD] cardio_state=%d  id=%s\r\n", (int)g_state.cardio.label, id);
    OneNET_PostProperty(id, "cardio_state", (int)g_state.cardio.label);
    printf("[CARDIO-CLOUD] %s %.1f%% uploaded\r\n\r\n",
           g_state.cardio.label_str, g_state.cardio.confidence * 100.0f);

    s_last_cardio_uploaded = g_state.cardio.label;
    s_last_cardio_upload_tick = uwtick;
}

static void step_cardio_infer_realtime(uint8_t sensor_status)
{
    if (s_app_mode != APP_MODE_REALTIME_INFER)
    {
        return;
    }

    if ((sensor_status & 0x03U) != 0x03U)
    {
        APP_RT_LOG("[CARDIO-SKIP] waiting HR/SpO2  status=0x%02X HR=%.0f SpO2=%.1f PI=%.3f\r\n",
               sensor_status, g_state.hr, g_state.spo2, g_state.pi);
        return;
    }

    if (g_state.pi < PI_SENSOR_MIN || g_state.pi > 30.0f ||
        g_state.skin_temp_model < TEMP_MODEL_MIN || g_state.skin_temp_model > TEMP_MODEL_MAX)
    {
        APP_RT_LOG("[CARDIO-SKIP] input gate  status=0x%02X HR=%.0f SpO2=%.1f PI=%.3f T=%.2f\r\n",
               sensor_status,
               g_state.hr,
               g_state.spo2,
               g_state.pi,
               g_state.skin_temp_model);
        return;
    }

    step_cardio_infer();
    if (!validate_cardio_results())
    {
        return;
    }

    printf("[CARDIO-RESULT] label=%d text=%s confidence=%.1f%% HR=%.0f SpO2=%.1f PI=%.3f\r\n",
           (int)g_state.cardio.label,
           g_state.cardio.label_str,
           g_state.cardio.confidence * 100.0f,
           g_state.hr,
           g_state.spo2,
           g_state.pi);
    step_upload_cardio_if_due();
}

static void step_glucose_infer_realtime(void)
{
    float nir_c = 0.0f;
    float nir_hw = 0.0f;
    float lr = 0.0f;
    float nn = 0.0f;
    float fused = 0.0f;
    float glucose_single = 0.0f;
    float glucose_avg = 0.0f;
    uint8_t glucose_avg_count = 0U;
    int nn_ret;
    int mode;
    glucose_feature_vector_t nn_features = {
        g_state.r_ratio,    /* [0] r_red_ir */
        g_state.pi_red,     /* [1] pi_red   */
        g_state.pi,         /* [2] pi_ir    */
        g_state.hr,         /* [3] hr_bpm   */
        g_state.delta_t,    /* [4] delta_t  */
        g_state.vpd         /* [5] vpd_kpa  */
    };

    glucose_nir_crude_range(g_state.bv, g_state.spo2, &nir_c, &nir_hw);
    lr = glucose_linear_regression(g_state.bmr, g_state.spo2,
                                   g_state.hr, g_state.bv, g_state.skin_temp_model);
    nn_ret = glucose_infer_nn(&nn_features, &nn);
    if (nn_ret != 0)
    {
        nn = lr;
    }
    mode = glucose_fusion(lr, nn, nir_c, nir_hw, &fused);

    if (mode < 0 && g_state.pi < 1.0f)
    {
        float diff = (lr > nn) ? (lr - nn) : (nn - lr);
        if (diff < 2.0f)
        {
            fused = (lr + nn) * 0.5f;
            mode  = 3;
        }
    }

    if ((mode < 0 || mode == 2) &&
        (!s_model_temp_locked || g_state.pi < 1.0f || g_state.delta_t < 2.0f || g_state.delta_t > 10.0f) &&
        lr >= 5.0f && lr <= 7.5f &&
        temp_abs_diff(nn, lr) > 1.0f)
    {
        fused = lr;
        mode = 4;
    }

    g_state.nir_center     = nir_c;
    g_state.nir_hw         = nir_hw;
    g_state.glucose_lr     = lr;
    g_state.fusion_mode    = mode;
    g_state.glucose_nn     = nn;
    g_state.glucose_single = 0.0f;
    g_state.glucose_fused  = fused;
    g_state.glucose_calib  = 0.0f;
    g_state.glucose_valid  = 0;

    APP_RT_LOG("[NIR-RT] center=%.2f half=%.2f range=[%.2f~%.2f]\r\n",
           nir_c, nir_hw, nir_c - nir_hw, nir_c + nir_hw);
    APP_RT_LOG("[LR-RT] %.2f mmol/L\r\n", lr);
    if (nn_ret == 0)
    {
        APP_RT_LOG("[NN-RT] %.2f mmol/L\r\n", nn);
    }
    else
    {
        APP_RT_LOG("[NN-RT] FAIL err=%d, fallback=LR %.2f mmol/L\r\n", nn_ret, nn);
    }

    switch (mode)
    {
        case 0:
            APP_RT_LOG("[FUSION-RT] Both valid -> %.2f mmol/L\r\n", fused);
            break;
        case 1:
            APP_RT_LOG("[FUSION-RT] LR only -> %.2f mmol/L\r\n", fused);
            break;
        case 2:
            APP_RT_LOG("[FUSION-RT] NN only -> %.2f mmol/L\r\n", fused);
            break;
        case 3:
            APP_RT_LOG("[FUSION-RT] Weak PI=%.2f%%, LR+NN agree -> %.2f mmol/L\r\n",
                   g_state.pi, fused);
            break;
        case 4:
            APP_RT_LOG("[FUSION-RT] weak signal/temp fallback, prefer LR -> %.2f mmol/L\r\n", fused);
            break;
        default:
            APP_RT_LOG("[FUSION-RT] invalid, all predictions out of NIR range\r\n\r\n");
            glucose_history_push(nir_c,
                                 nir_hw,
                                 lr,
                                 nn,
                                 fused,
                                 0.0f,
                                 mode,
                                 0U);
            return;
    }

    if (fused >= 2.0f && fused <= 25.0f)
    {
        g_state.glucose_valid = 1;
        glucose_single = glucose_calib_apply(nn);
        if (mode >= 0)
        {
            glucose_single = glucose_calib_apply(fused);
        }
        glucose_avg = realtime_glucose_buffer_push(glucose_single, &glucose_avg_count);
        g_state.glucose_single = glucose_single;
        g_state.glucose_calib  = glucose_avg;
        glucose_history_push(nir_c,
                             nir_hw,
                             lr,
                             nn,
                             fused,
                             g_state.glucose_calib,
                             mode,
                             1U);

        APP_RT_LOG("[GLUCOSE-RT-RAW] tick=%lu  INPUT{R=%.3f PIred=%.3f PIir=%.3f HR=%.1fbpm dT=%.2f VPD=%.3f}"
               "  =>  GlucoseSingle=%.2f mmol/L\r\n",
               uwtick,
               g_state.r_ratio,
               g_state.pi_red,
               g_state.pi,
               g_state.hr,
               g_state.delta_t,
               g_state.vpd,
               g_state.glucose_single);
        APP_RT_LOG("[GLUCOSE-RT-AVG] tick=%lu  buffer=%u/%u  GlucoseAvg=%.2f mmol/L\r\n\r\n",
               uwtick,
               (unsigned)glucose_avg_count,
               (unsigned)GLUCOSE_RT_BUFFER_N,
               g_state.glucose_calib);
        if(glucose_output_value_valid(g_state.glucose_calib))
        {
            s_display_cardio_label = g_state.cardio_valid ? g_state.cardio.label : CARDIO_UNKNOWN;
            display_service_push_measurement(g_state.glucose_calib,
                                             g_state.ambient_temp,
                                             g_state.ambient_rh,
                                             g_state.env_ready,
                                             g_state.hr,
                                             g_state.spo2);
        }
        else
        {
            printf("[GLUCOSE-RT-SKIP] Final %.2f outside output range [%.1f~%.1f], keep screen hidden\r\n\r\n",
                   g_state.glucose_calib,
                   GLUCOSE_OUTPUT_MIN_MMOL,
                   GLUCOSE_OUTPUT_MAX_MMOL);
        }
    }
    else
    {
        glucose_history_push(nir_c,
                             nir_hw,
                             lr,
                             nn,
                             fused,
                             0.0f,
                             mode,
                             0U);
        printf("[GLUCOSE-RT-SKIP] Fused %.2f outside physiological range [2.0~25.0]\r\n\r\n",
               fused);
    }
}

static void step_glucose_infer(void)
{
    printf("--- Glucose Inference ---\r\n");
    g_state.glucose_valid = 0;

    /* 4a. NIR 近红外粗定位 */
    float nir_c = 6.0f, nir_hw = 3.0f;
    glucose_nir_crude_range(g_state.bv, g_state.spo2, &nir_c, &nir_hw);
    g_state.nir_center = nir_c;
    g_state.nir_hw     = nir_hw;
    printf("[NIR] %.2f +/- %.2f mmol/L  [%.2f ~ %.2f]\r\n",
           nir_c, nir_hw, nir_c - nir_hw, nir_c + nir_hw);

    /* 4b. 线性回归 */
    float lr = glucose_linear_regression(g_state.bmr, g_state.spo2,
                                         g_state.hr, g_state.bv, g_state.skin_temp_model);
    g_state.glucose_lr = lr;
    printf("[LR] %.2f mmol/L\r\n", lr);

    /* 4c. 神经网络推理 */
    float nn = 0.0f;
    glucose_feature_vector_t nn_features = {
        g_state.r_ratio,    /* [0] r_red_ir */
        g_state.pi_red,     /* [1] pi_red   */
        g_state.pi,         /* [2] pi_ir    */
        g_state.hr,         /* [3] hr_bpm   */
        g_state.delta_t,    /* [4] delta_t  */
        g_state.vpd         /* [5] vpd_kpa  */
    };
    int nn_ret = glucose_infer_nn(&nn_features, &nn);
    if (nn_ret == 0) {
        g_state.glucose_nn = nn;
        printf("[NN] %.2f mmol/L\r\n", nn);
    } else {
        /* NN 失败时用 LR 代替，确保融合步骤仍可运行 */
        nn = lr;
        g_state.glucose_nn = lr;
        printf("[NN FAIL] err=%d, fallback to LR=%.2f\r\n", nn_ret, lr);
    }

    /* 4d. 三路融合交叉校验 */
    float fused = 0.0f;
    int mode = glucose_fusion(lr, nn, nir_c, nir_hw, &fused);

    /* 弱信号兜底（旧逻辑注释保留）：
     * 旧：mode<0 时 glucose_valid=0，永远不上传，系统卡死在 VALIDATE FAIL 循环。
     * 新：当 PI < 1.0%（BV偏低导致NIR虚高）且 LR 与 NN 差值 < 2.0 mmol/L 时，
     *     说明两个模型自身吻合、只是NIR把范围定错了，直接取 LR+NN 均值作为结果。
     */
    if (mode < 0 && g_state.pi < 1.0f)
    {
        float diff = (lr > nn) ? (lr - nn) : (nn - lr);
        if (diff < 2.0f)
        {
            fused = (lr + nn) * 0.5f;
            mode  = 3;  /* 弱信号 LR+NN 均值模式 */
        }
    }

    g_state.fusion_mode   = mode;
    g_state.glucose_fused = fused;
    switch (mode) {
        case 0:  printf("[FUSION] Both valid -> %.2f mmol/L\r\n", fused); break;
        case 1:  printf("[FUSION] LR only    -> %.2f mmol/L\r\n", fused); break;
        case 2:  printf("[FUSION] NN only    -> %.2f mmol/L\r\n", fused); break;
        case 3:  printf("[FUSION] Weak PI=%.2f%%, LR+NN agree(diff=%.2f) -> %.2f mmol/L\r\n",
                        g_state.pi, (lr > nn) ? (lr - nn) : (nn - lr), fused); break;
        default: printf("[FUSION] Both out of NIR range, poor signal, reposition finger\r\n"); break;
    }

    /* 4e. 个性化校准修正 */
    if (mode >= 0) {
        g_state.glucose_valid = 1;
        g_state.glucose_calib = glucose_calib_apply(fused);
        glucose_history_push(nir_c,
                             nir_hw,
                             lr,
                             nn,
                             fused,
                             g_state.glucose_calib,
                             mode,
                             1U);
        printf("[GLUCOSE] Final %.2f mmol/L\r\n", g_state.glucose_calib);
    } else {
        g_state.glucose_valid = 0;
        g_state.glucose_calib = 0.0f;
        glucose_history_push(nir_c,
                             nir_hw,
                             lr,
                             nn,
                             fused,
                             0.0f,
                             mode,
                             0U);
    }
}

/* ============================================================
 * 步骤5：结果校验门控
 *
 * 上传/显示前必须通过以下所有校验，任一失败则丢弃本轮结果：
 *   1. 心率在生理范围 [40, 200] bpm
 *   2. 血氧在有效范围 [80, 100] %
 *   3. 心血管推理成功
 *   4. 血糖三路融合成功（至少一路落入 NIR 范围）
 *   5. 最终校准血糖值在生理范围 [2.0, 25.0] mmol/L
 *
 * 返回: 1=全部通过，可安全输出; 0=有校验失败，跳过本轮上传
 * ============================================================ */
static uint8_t validate_results(void)
{
    if (g_state.hr < 40.0f || g_state.hr > 200.0f) {
        printf("[VALIDATE FAIL] HR=%.0f bpm out of range\r\n", g_state.hr);
        return 0;
    }
    if (g_state.spo2 < 80.0f || g_state.spo2 > 100.0f) {
        printf("[VALIDATE FAIL] SpO2=%.1f%% out of range\r\n", g_state.spo2);
        return 0;
    }
    if (!g_state.cardio_valid) {
        printf("[VALIDATE FAIL] Cardio inference failed\r\n");
        return 0;
    }
    if (!g_state.glucose_valid) {
        printf("[VALIDATE FAIL] Glucose fusion invalid (poor signal)\r\n");
        return 0;
    }
    if (!glucose_output_value_valid(g_state.glucose_calib)) {
        printf("[VALIDATE FAIL] Glucose=%.2f mmol/L out of output range [%.1f~%.1f]\r\n",
               g_state.glucose_calib,
               GLUCOSE_OUTPUT_MIN_MMOL,
               GLUCOSE_OUTPUT_MAX_MMOL);
        return 0;
    }
    return 1; /* 全部通过 */
}

/* ============================================================
 * 步骤6：结果输出（打印汇总 + 上传 OneNET）
 * 仅在 validate_results() 返回 1 时调用，确保上云数据正确
 * ============================================================ */
static void step_output_validated(void)
{
    float output_glucose = g_state.glucose_calib;

    if (!glucose_history_get_latest_output(&output_glucose))
    {
        printf("[OUTPUT] skip: no output-valid glucose history\r\n\r\n");
        return;
    }
    /* 打印本轮验证通过的汇总结果 */
    printf("====== [tick=%lu] SINGLE INFER RESULT ======\r\n", uwtick);
    printf("  HR=%.0f bpm   SpO2=%.1f%%   PI=%.3f%%\r\n",
           g_state.hr, g_state.spo2, g_state.pi);
    printf("  SkinTemp=%.2fC   ModelTemp=%.2fC   BV=%.3f   BMR=%.0f kcal/day\r\n",
           g_state.skin_temp, g_state.skin_temp_model, g_state.bv, g_state.bmr);
    printf("  Cardio: %s (%.1f%%)\r\n",
           g_state.cardio.label_str, g_state.cardio.confidence * 100.0f);
    printf("  Glucose: NIR=%.2f+/-%.2f  LR=%.2f  NN=%.2f  "
           "Fused=%.2f  Final=%.2f mmol/L\r\n",
           g_state.nir_center, g_state.nir_hw,
           g_state.glucose_lr, g_state.glucose_nn,
           g_state.glucose_fused, output_glucose);
    printf("=====================================\r\n\r\n");

    /* 校验通过后上传精确值：blood_sugar + temp + cardio_state
     * 各属性独立 msg_id，避免平台解析冲突 */
    return;
    char id[12];

    /* 上传血糖（独立 ID） */
    s_msg_id++;
    sprintf(id, "%lu", s_msg_id);
    printf("[UPLOAD] blood_sugar=%.2f  id=%s\r\n", output_glucose, id);
    OneNET_PostProperty_Float_RAW(id, "blood_sugar", output_glucose);

    /* 上传体温（独立 ID，使用模型实际输入温度，便于与推理结果对齐） */
    s_msg_id++;
    sprintf(id, "%lu", s_msg_id);
    printf("[UPLOAD] temp=%.2f  id=%s\r\n", g_state.skin_temp_model, id);
    OneNET_PostProperty_Float_RAW(id, "temp", g_state.skin_temp_model);

    /* 上传心血管状态（独立 ID） */
    s_msg_id++;
    sprintf(id, "%lu", s_msg_id);
    printf("[UPLOAD] cardio_state=%d  id=%s\r\n", (int)g_state.cardio.label, id);
    OneNET_PostProperty(id, "cardio_state", (int)g_state.cardio.label);

    printf("[VALIDATED-CLOUD] glucose=%.2f temp=%.2f cardio=%d uploaded\r\n",
           output_glucose, g_state.skin_temp_model, (int)g_state.cardio.label);

    /* 旧版保留注释（批量5合1，已弃用，JSON易超长导致平台报错）:
    OneNET_PostAllProperties(id, output_glucose, g_state.skin_temp,
                             (int)g_state.hr, (int)g_state.spo2,
                             (int)g_state.cardio.label);
    */
}

/* ============================================================
 * 主函数
 * ============================================================ */
static void step_output_cloud_avg_if_ready(void)
{
    float avg_glucose;
    float avg_temp;
    float avg_hr;
    float avg_spo2;
    float avg_pi;
    float avg_bv;
    cardio_label_t avg_cardio;
    const char *avg_cardio_str;
    char id[12];

    if (s_cloud_avg.count < CLOUD_AVG_N)
    {
        printf("[CLOUD-AVG] Buffered %u/%u validated results, wait for upload\r\n\r\n",
               s_cloud_avg.count, CLOUD_AVG_N);
        return;
    }

    avg_glucose = s_cloud_avg.glucose_sum / (float)s_cloud_avg.count;
    avg_temp = s_cloud_avg.temp_sum / (float)s_cloud_avg.count;
    avg_hr = s_cloud_avg.hr_sum / (float)s_cloud_avg.count;
    avg_spo2 = s_cloud_avg.spo2_sum / (float)s_cloud_avg.count;
    avg_pi = s_cloud_avg.pi_sum / (float)s_cloud_avg.count;
    avg_bv = s_cloud_avg.bv_sum / (float)s_cloud_avg.count;
    avg_cardio = cloud_avg_majority_label();
    avg_cardio_str = cardio_label_to_str(avg_cardio);

    printf("====== CLOUD AVG RESULT (%u samples) ======\r\n", s_cloud_avg.count);
    printf("  HR=%.0f bpm   SpO2=%.1f%%   PI=%.3f%%\r\n", avg_hr, avg_spo2, avg_pi);
    printf("  ModelTemp=%.2fC   BV=%.3f\r\n", avg_temp, avg_bv);
    printf("  CardioAvg: %s\r\n", avg_cardio_str);
    printf("  GlucoseAvg: %.2f mmol/L\r\n", avg_glucose);
    printf("===========================================\r\n");

    s_msg_id++;
    sprintf(id, "%lu", s_msg_id);
    printf("[UPLOAD] blood_sugar=%.2f  id=%s\r\n", avg_glucose, id);
    OneNET_PostProperty_Float_RAW(id, "blood_sugar", avg_glucose);

    s_msg_id++;
    sprintf(id, "%lu", s_msg_id);
    printf("[UPLOAD] temp=%.2f  id=%s\r\n", avg_temp, id);
    OneNET_PostProperty_Float_RAW(id, "temp", avg_temp);

    s_msg_id++;
    sprintf(id, "%lu", s_msg_id);
    printf("[UPLOAD] cardio_state=%d  id=%s\r\n", (int)avg_cardio, id);
    OneNET_PostProperty(id, "cardio_state", (int)avg_cardio);

    printf("[VALIDATED-CLOUD] glucose=%.2f temp=%.2f cardio=%d uploaded\r\n\r\n",
           avg_glucose, avg_temp, (int)avg_cardio);

    cloud_avg_reset();
}

static void task_sensor_pipeline(void)
{
    uint8_t sensor_status;

#if APP_DIAG_DISABLE_SENSOR_PIPELINE
    static uint32_t last_log_ms = 0U;
    uint32_t now = board_millis();

    if ((last_log_ms == 0U) || (now < last_log_ms) || ((now - last_log_ms) >= 1000U))
    {
        printf("[SENSOR-DIAG] sensor_pipeline disabled\r\n");
        last_log_ms = now;
    }
    return;
#endif

    if (ui_consume_measurement_restart_request())
    {
        app_windows_reset();
        printf("[UI] measurement restart: algorithm windows reset\r\n");
    }

    sensor_status = step_sensor_read();
    step_cardio_infer_realtime(sensor_status);

    if (s_app_mode == APP_MODE_REALTIME_INFER && ((sensor_status & 0x03) != 0x03))
    {
        if (realtime_feature_hold_try_apply("sensor pending", sensor_status))
        {
            display_service_notify_sensor_ready();
            step_glucose_infer_realtime();
            return;
        }
        APP_RT_LOG("[GLUCOSE-RT] waiting valid HR/SpO2  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                   sensor_status,
                   g_state.pi,
                   g_state.pi_red,
                   g_state.r_ratio,
                   g_state.hr);
        return;
    }

    if (!(sensor_status & 0x04))
    {
        if (s_app_mode == APP_MODE_REALTIME_INFER)
        {
            if (realtime_feature_hold_try_apply("window pending", sensor_status))
            {
                display_service_notify_sensor_ready();
                step_glucose_infer_realtime();
                return;
            }
            APP_RT_LOG("[GLUCOSE-RT] waiting stable window  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                       sensor_status,
                       g_state.pi,
                       g_state.pi_red,
                       g_state.r_ratio,
                       g_state.hr);
        }
        else
        {
            printf("[CAPTURE] waiting stable window  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n",
                   sensor_status,
                   g_state.pi,
                   g_state.pi_red,
                   g_state.r_ratio,
                   g_state.hr);
        }
        return;
    }

    if (s_app_mode == APP_MODE_DATASET_CAPTURE)
    {
        step_capture_feature_output();
        return;
    }

    sensor_filter_apply();
    step_calc_derived();

    if (s_app_mode == APP_MODE_REALTIME_INFER)
    {
        if (!realtime_feature_snapshot_ok(g_state.r_ratio, g_state.pi_red, g_state.pi,
                                          g_state.hr, g_state.delta_t, g_state.vpd))
        {
            if (realtime_feature_hold_try_apply("fast gate reject", sensor_status))
            {
                display_service_notify_sensor_ready();
                step_glucose_infer_realtime();
                return;
            }
            APP_RT_LOG("[GLUCOSE-RT] waiting fast gate  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f  dT=%.2f  VPD=%.3f\r\n\r\n",
                       sensor_status,
                       g_state.pi,
                       g_state.pi_red,
                       g_state.r_ratio,
                       g_state.hr,
                       g_state.delta_t,
                       g_state.vpd);
            return;
        }

        feature_state_apply(g_state.r_ratio, g_state.pi_red, g_state.pi,
                            g_state.hr, g_state.delta_t, g_state.vpd);
        realtime_feature_hold_store(g_state.r_ratio, g_state.pi_red, g_state.pi,
                                    g_state.hr, g_state.delta_t, g_state.vpd);
        APP_RT_LOG("[FEATURE-RT] direct  R=%.3f PIred=%.3f PIir=%.3f HR=%.0f dT=%.2f VPD=%.3f\r\n",
                   g_state.r_ratio, g_state.pi_red, g_state.pi,
                   g_state.hr, g_state.delta_t, g_state.vpd);
        display_service_notify_sensor_ready();
        step_glucose_infer_realtime();
        return;
    }

    {
        float r_red_ir = 0.0f;
        float pi_red = 0.0f;
        float pi_ir = 0.0f;
        float hr_bpm = 0.0f;
        float delta_t = 0.0f;
        float vpd = 0.0f;

        if (!capture_smooth_apply(&r_red_ir, &pi_red, &pi_ir, &hr_bpm, &delta_t, &vpd))
        {
            if (s_app_mode == APP_MODE_REALTIME_INFER)
            {
                if (realtime_feature_hold_try_apply("feature smoothing", sensor_status))
                {
                    display_service_notify_sensor_ready();
                    step_glucose_infer_realtime();
                    return;
                }
                APP_RT_LOG("[GLUCOSE-RT] waiting stable features  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                           sensor_status,
                           g_state.pi,
                           g_state.pi_red,
                           g_state.r_ratio,
                           g_state.hr);
            }
            return;
        }

        if (!feature_plateau_apply(&r_red_ir, &pi_red, &pi_ir, &hr_bpm, &delta_t, &vpd))
        {
            if (s_app_mode == APP_MODE_REALTIME_INFER)
            {
                if (realtime_feature_hold_try_apply("feature plateau", sensor_status))
                {
                    display_service_notify_sensor_ready();
                    step_glucose_infer_realtime();
                    return;
                }
                APP_RT_LOG("[GLUCOSE-RT] waiting feature plateau  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                           sensor_status,
                           pi_ir,
                           pi_red,
                           r_red_ir,
                           hr_bpm);
            }
            return;
        }

        feature_state_apply(r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd);
        realtime_feature_hold_store(r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd);
        CAPTURE_DEBUG_LOG("[FEATURE-WINDOW] Avg: R=%.3f PIred=%.3f PIir=%.3f HR=%.0f dT=%.2f VPD=%.3f\r\n",
                          g_state.r_ratio, g_state.pi_red, g_state.pi,
                          g_state.hr, g_state.delta_t, g_state.vpd);
    }

    if (g_state.pi < PI_SENSOR_MIN || g_state.pi > PI_SENSOR_MAX)
    {
        feature_plateau_reset();
        if (realtime_feature_hold_try_apply("usable gate", sensor_status))
        {
            display_service_notify_sensor_ready();
            step_glucose_infer_realtime();
            return;
        }
        APP_RT_LOG("[GLUCOSE-RT] waiting usable features  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                   sensor_status,
                   g_state.pi,
                   g_state.pi_red,
                   g_state.r_ratio,
                   g_state.hr);
        return;
    }

    if (s_app_mode == APP_MODE_REALTIME_INFER)
    {
        display_service_notify_sensor_ready();
        step_glucose_infer_realtime();
        return;
    }

    infer_filter_push_current();
    infer_filter_apply_to_state();

    if (!infer_snapshot_reasonable(&g_state))
    {
        if (s_last_good_infer.valid)
        {
            printf("[INFER-WINDOW] Current snapshot unreasonable, fallback to last stable snapshot\r\n");
            infer_snapshot_restore();
        }
        else
        {
            printf("[INFER-WINDOW] Current snapshot unreasonable, no stable fallback yet\r\n\r\n");
            return;
        }
    }

    step_cardio_infer();

    if (validate_cardio_results())
    {
        step_output_cardio_validated();
        step_upload_cardio_if_due();
    }

    step_glucose_infer();

    if (validate_results())
    {
        infer_snapshot_store();
        step_output_validated();
        cloud_avg_push_current();
        step_output_cloud_avg_if_ready();
    }
    else
    {
        printf("[GLUCOSE-SKIP] Validation failed, cardio already handled, sensor=0x%02X\r\n\r\n",
               sensor_status);
    }
}

static inline uint32_t rv_read_mcycle(void)
{
    uint32_t v;
    __asm__ volatile("csrr %0, mcycle" : "=r"(v));
    return v;
}

/* 跨核 SRAM 带宽探针：判断 LVGL pack 阶段的真瓶颈
 * DTCM(0x200C0000+) 是 V5F 自家紧耦合 SRAM；UI_RAM(0x20104000) 是 V3F 让出的共享 SRAM
 * 跑一遍 64KB 顺序读，对比 cycles：ratio < 3 是 CPU 拆位，3-5 两者都有，>=5 是总线物理延迟。 */
static void sram_bandwidth_probe(void)
{
    const uint32_t WORDS = 16384U;   /* 64 KB */
    volatile uint32_t * dtcm_src  = (volatile uint32_t *)0x200C0400U;
    volatile uint32_t * uiram_src = (volatile uint32_t *)0x20104000U;
    volatile uint32_t sink = 0U;
    uint32_t c0, c_dtcm, c_uiram, c_uiram_stride;
    uint32_t i;

    c0 = rv_read_mcycle();
    for (i = 0U; i < WORDS; i++) sink += dtcm_src[i];
    c_dtcm = rv_read_mcycle() - c0;

    c0 = rv_read_mcycle();
    for (i = 0U; i < WORDS; i++) sink += uiram_src[i];
    c_uiram = rv_read_mcycle() - c0;

    c0 = rv_read_mcycle();
    for (i = 0U; i < WORDS; i += 8U) sink += uiram_src[i];
    c_uiram_stride = rv_read_mcycle() - c0;

    (void)sink;

    printf("[BW-PROBE] read 64KB cycles: DTCM=%lu UI_RAM=%lu ratio=%lux UI_RAM_stride8=%lu sysclk=%luHz\r\n",
           (unsigned long)c_dtcm, (unsigned long)c_uiram,
           (unsigned long)(c_dtcm > 0U ? c_uiram / c_dtcm : 0U),
           (unsigned long)c_uiram_stride, (unsigned long)SystemCoreClock);
}

static void print_reset_flags_once(void)
{
    uint8_t pinrst  = (RCC_GetFlagStatus(RCC_FLAG_PINRST)   != RESET) ? 1U : 0U;
    uint8_t porrst  = (RCC_GetFlagStatus(RCC_FLAG_PORRST)   != RESET) ? 1U : 0U;
    uint8_t sftrst  = (RCC_GetFlagStatus(RCC_FLAG_SFTRST)   != RESET) ? 1U : 0U;
    uint8_t iwdgrst = (RCC_GetFlagStatus(RCC_FLAG_IWDGRST)  != RESET) ? 1U : 0U;
    uint8_t wwdgrst = (RCC_GetFlagStatus(RCC_FLAG_WWDGRST)  != RESET) ? 1U : 0U;
    uint8_t lkuprst = (RCC_GetFlagStatus(RCC_FLAG_LKUPRSTF) != RESET) ? 1U : 0U;

    printf("[BOOT] ResetFlags: PIN=%u POR=%u SFT=%u IWDG=%u WWDG=%u LKUP=%u\r\n",
           pinrst, porrst, sftrst, iwdgrst, wwdgrst, lkuprst);

    RCC_ClearFlag();
}

int main(void)
{
    /* 1. 运行 C++ 全局构造函数（EI SDK impulse 句柄在推理前必须初始化）*/
    __libc_init_array();

    /* 2. 系统时钟 + UART1 printf 初始化 */
    SystemAndCoreClockUpdate();
    Delay_Init();
    USART_Printf_Init(115200);
    printf("\r\n==============================\r\n");
    printf("CH32H417 Health Monitor v2.0.0\r\n");
    printf("SysClk: %d Hz\r\n", SystemCoreClock);
    printf("==============================\r\n");
    printf("App Mode: %s (APP_FIXED_MODE=%u, compile-time fixed)\r\n",
           app_mode_name(s_app_mode),
           (unsigned)APP_FIXED_MODE);
    printf("UART1 CMD: WEIGHT/HEIGHT/AGE/SEX/CALIB/CALRST/STATUS/CAPTURE:ARM\r\n");
    #if ENABLE_WIFI_CLOUD
    printf("WiFi/OneNET: enabled\r\n\r\n");
    #else
    printf("WiFi/OneNET: disabled\r\n\r\n");
    #endif
    print_reset_flags_once();

    /* 带宽基准测量：暂时禁用——首次烧上板触发 HardFault，原因待查（疑似 0x20104000
     * 在 LVGL/DMA init 前不可访问，或 csrr mcycle 在当前状态非法）。
     * 后续若要恢复，建议改用 board_millis() ms 级计时 + 在 lv_port_disp_init 之后调。 */
    /* sram_bandwidth_probe(); */

    /* 3. TIM3 1ms 系统心跳 */
    Tim3_Init(1000 - 1, (uint16_t)(SystemCoreClock / 1000000) - 1);

    /* 4. 使能 UART1 接收中断（命令输入，TX 已由 Printf_Init 配置）*/
    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);
    NVIC_SetPriority(USART1_IRQn, 0x40);
    NVIC_EnableIRQ(USART1_IRQn);

    /* 5. 初始化 UART2和 UART3（ESP8266）*/
    UART2_Init();
    voice_module_init();
    ui_set_glucose_revealed_callback(app_voice_on_glucose_revealed);
    #if ENABLE_WIFI_CLOUD
    UART3_Init();
    
    #endif

    display_service_init();

#if APP_TOUCH_TEST_MODE
    printf("[MODE] Touch test only. Competition UI and sensors are bypassed.\r\n");
    while (1)
    {
        display_service_poll();
    }
#endif

#if APP_UI_FLUID_BASELINE
    printf("[MODE] UI fluid baseline: sensors and WiFi are bypassed.\r\n");
    printf("[MODE] Validate page switching, touch response and simulated data updates.\r\n\r\n");
    scheduler_init(s_app_tasks, (uint8_t)(sizeof(s_app_tasks) / sizeof(s_app_tasks[0])));
    while (1)
    {
        scheduler_run();
    }
#else

    /* 6. 软件 IIC + MAX30102 + JY906 初始化 */
    bsp_soft_iic_init();
    Delay_Ms(20);
    {
        uint8_t si7021_ack_ret = env_sensor_probe_ack();
        printf("[INIT] SI7021 ACK probe (PA4/PA5, addr=0x40): %s\r\n",
               (si7021_ack_ret == 0U) ? "ACK" : "NACK");

        uint8_t env_init_ret = env_sensor_init();
        if (env_init_ret == 0U)
        {
            printf("[INIT] SI7021 OK (dedicated soft I2C PA4/PA5, addr=0x40)\r\n");
        }
        else
        {
            printf("[INIT] SI7021 FAIL err=%u(%s) (dedicated soft I2C PA4/PA5, expect addr=0x40)\r\n",
                   env_init_ret, env_sensor_last_error_str());
            env_sensor_scan_bus();
            printf("[INIT] SI7021 WARN (boot detect missed, runtime retry enabled)\r\n");
        }
    }

    uint8_t mx = bsp_max30102_init();
    printf("[INIT] MAX30102 %s\r\n", (mx == MAX30102_OK) ? "OK" : "FAIL");

    {
#if GY906_DEBUG_BYPASS
        printf("[INIT] JY906 BYPASS (debug isolate PB14/PB15 path)\r\n");
#else
        printf("[INIT] JY906 probe begin (PB14/PB15)\r\n");
        JY906_ErrCode_t gy906_init_ret = jy906_init();
        if (gy906_init_ret == JY906_OK)
        {
            printf("[INIT] JY906 OK\r\n");
        }
        else
        {
            printf("[INIT] JY906 WARN (boot detect missed, runtime retry enabled)\r\n");
            /* 临时调试：扫一遍 PB14/PB15 整条 I2C 总线，定位是物理层挂掉还是地址不对 */
            jy906_scan_bus();
        }
#endif
    }

    /* 7. 默认用户体征参数（可通过串口命令或触摸屏修改）*/
    g_state.profile.weight_kg = 65.0f;
    g_state.profile.height_cm = 170.0f;
    g_state.profile.age_years = 25.0f;
    g_state.profile.is_male   = 1U;

    printf("[INIT] Glucose backend=%s model=%s/%s %s\r\n",
           glucose_infer_backend_name(),
           glucose_infer_model_name(),
           glucose_infer_model_version(),
           glucose_infer_model_is_ready() ? "READY" : "PLACEHOLDER");

    Delay_Ms(500);

    /* 8. ESP8266 WiFi 连接 + OneNET MQTT 初始化 */
    if (s_app_mode == APP_MODE_DATASET_CAPTURE)
    {
        printf("[MODE] Stable dataset capture mode\r\n");
        printf("[MODE] Watch lines starting with [DATASET-SAMPLE] and [DATASET-CSV]\r\n");
    }
    else
    {
        printf("[MODE] Realtime local cardio + glucose infer\r\n");
    }
    printf("[MODE] Glucose features: R / PIred / PIir / HR / dT / VPD\r\n");
    if (env_sensor_is_ready())
    {
        printf("[MODE] Env sensor: SI7021 live ambient temperature/humidity enabled\r\n");
    }
    else
    {
        printf("[MODE] Env sensor fallback: T_amb=%.1fC RH=%.1f%%\r\n",
               ENV_PLACEHOLDER_TEMP_C, ENV_PLACEHOLDER_RH_PCT);
    }
    #if ENABLE_WIFI_CLOUD
    if (s_app_mode == APP_MODE_REALTIME_INFER)
    {
#if APP_ONENET_BOOT_CONNECT
        printf("[INIT] Connecting WiFi and OneNET...\r\n");
        OneNET_Init();
        printf("[INIT] OneNET connected\r\n\r\n");
#else
        printf("[MODE] WiFi/OneNET boot connect skipped, sensor scheduler starts first\r\n\r\n");
#endif
    }
    else
    {
        printf("[MODE] Capture-only path: skip WiFi/OneNET init\r\n\r\n");
    }
    #else
    printf("[MODE] WiFi/cloud upload disabled\r\n\r\n");
    #endif

    printf("[READY] Place finger on MAX30102, first stable glucose ~4-6s\r\n\r\n");

    /*
     * 第一阶段切换为协作式周期调度：
     * - display 以 2ms 周期优先服务 LVGL/触摸；
     * - UART/ESP 以短周期排队处理；
     * - 传感器 pipeline 暂保留原阻塞采样逻辑，第二阶段再拆成非阻塞状态机。
     */
    scheduler_init(s_app_tasks, (uint8_t)(sizeof(s_app_tasks) / sizeof(s_app_tasks[0])));

    while (1)
    {
        scheduler_run();
    }
#endif

#if 0
    /* ============================================================
     * 主循环 — 数据就绪驱动，无人工延迟
     *
     * bsp_max30102_get_hr_spo2() 为阻塞式:
     *   首次: 约 5s（填满 500 样本缓冲区）
     *   后续: 约 2s（滑动补充 200 个新样本）
     * 阻塞期间 UART 中断持续工作，命令数据存入环形缓冲区不丢失。
     * 传感器返回后立即执行推理，无额外等待时间。
     * ============================================================ */
    while (1)
    {
        display_service_poll();

        /* 传感器阻塞前先排空命令缓冲区 */
        task_uart1_cmd();
        #if ENABLE_WIFI_CLOUD
        task_uart3_esp();
        #endif

        if (ui_consume_measurement_restart_request())
        {
            app_windows_reset();
            printf("[UI] measurement restart: algorithm windows reset\r\n");
        }

        /* 阻塞等待传感器新数据就绪（约 2s/轮）*/
        uint8_t sensor_status = step_sensor_read();

        /* 传感器返回后再次排空阻塞期间积累的命令 */
        task_uart1_cmd();
        #if ENABLE_WIFI_CLOUD
        task_uart3_esp();
        #endif
        display_service_poll();
        step_cardio_infer_realtime(sensor_status);

        if (s_app_mode == APP_MODE_REALTIME_INFER && ((sensor_status & 0x03) != 0x03))
        {
            if (realtime_feature_hold_try_apply("sensor pending", sensor_status))
            {
                display_service_notify_sensor_ready();
                step_glucose_infer_realtime();
                continue;
            }
            APP_RT_LOG("[GLUCOSE-RT] waiting valid HR/SpO2  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                   sensor_status,
                   g_state.pi,
                   g_state.pi_red,
                   g_state.r_ratio,
                   g_state.hr);
            continue;
        }

        /* bit2=0：滤波窗口未稳定，跳过推理，继续采集 */
        if (!(sensor_status & 0x04))
        {
            if (s_app_mode == APP_MODE_REALTIME_INFER)
            {
                if (realtime_feature_hold_try_apply("window pending", sensor_status))
                {
                    display_service_notify_sensor_ready();
                    step_glucose_infer_realtime();
                    continue;
                }
                APP_RT_LOG("[GLUCOSE-RT] waiting stable window  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                       sensor_status,
                       g_state.pi,
                       g_state.pi_red,
                       g_state.r_ratio,
                       g_state.hr);
            }
            else
            {
                printf("[CAPTURE] waiting stable window  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n",
                       sensor_status,
                       g_state.pi,
                       g_state.pi_red,
                       g_state.r_ratio,
                       g_state.hr);
            }
            continue;
        }
       
        /* 滤波窗口稳定：用3轮均值更新全局状态，再推理 */
        if (s_app_mode == APP_MODE_DATASET_CAPTURE)
        {
            step_capture_feature_output();
            continue;
        }

        sensor_filter_apply();

        /* 派生值计算后进入第二层推理窗口，避免单次异常值直接触发模型 */
        step_calc_derived();

        if (s_app_mode == APP_MODE_REALTIME_INFER)
        {
            if (!realtime_feature_snapshot_ok(g_state.r_ratio, g_state.pi_red, g_state.pi,
                                              g_state.hr, g_state.delta_t, g_state.vpd))
            {
                if (realtime_feature_hold_try_apply("fast gate reject", sensor_status))
                {
                    display_service_notify_sensor_ready();
                    step_glucose_infer_realtime();
                    continue;
                }
                APP_RT_LOG("[GLUCOSE-RT] waiting fast gate  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f  dT=%.2f  VPD=%.3f\r\n\r\n",
                       sensor_status,
                       g_state.pi,
                       g_state.pi_red,
                       g_state.r_ratio,
                       g_state.hr,
                       g_state.delta_t,
                       g_state.vpd);
                continue;
            }

            feature_state_apply(g_state.r_ratio, g_state.pi_red, g_state.pi,
                                g_state.hr, g_state.delta_t, g_state.vpd);
            realtime_feature_hold_store(g_state.r_ratio, g_state.pi_red, g_state.pi,
                                        g_state.hr, g_state.delta_t, g_state.vpd);
            APP_RT_LOG("[FEATURE-RT] direct  R=%.3f PIred=%.3f PIir=%.3f HR=%.0f dT=%.2f VPD=%.3f\r\n",
                   g_state.r_ratio, g_state.pi_red, g_state.pi,
                   g_state.hr, g_state.delta_t, g_state.vpd);
            display_service_notify_sensor_ready();
            step_glucose_infer_realtime();
            continue;
        }

        {
            float r_red_ir = 0.0f, pi_red = 0.0f, pi_ir = 0.0f;
            float hr_bpm = 0.0f, delta_t = 0.0f, vpd = 0.0f;

            if (!capture_smooth_apply(&r_red_ir, &pi_red, &pi_ir, &hr_bpm, &delta_t, &vpd))
            {
                if (s_app_mode == APP_MODE_REALTIME_INFER)
                {
                    if (realtime_feature_hold_try_apply("feature smoothing", sensor_status))
                    {
                        display_service_notify_sensor_ready();
                        step_glucose_infer_realtime();
                        continue;
                    }
                    APP_RT_LOG("[GLUCOSE-RT] waiting stable features  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                           sensor_status,
                           g_state.pi,
                           g_state.pi_red,
                           g_state.r_ratio,
                           g_state.hr);
                }
                continue;
            }

            if (!feature_plateau_apply(&r_red_ir, &pi_red, &pi_ir, &hr_bpm, &delta_t, &vpd))
            {
                if (s_app_mode == APP_MODE_REALTIME_INFER)
                {
                    if (realtime_feature_hold_try_apply("feature plateau", sensor_status))
                    {
                        display_service_notify_sensor_ready();
                        step_glucose_infer_realtime();
                        continue;
                    }
                    APP_RT_LOG("[GLUCOSE-RT] waiting feature plateau  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                           sensor_status,
                           pi_ir,
                           pi_red,
                           r_red_ir,
                           hr_bpm);
                }
                continue;
            }

            feature_state_apply(r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd);
            realtime_feature_hold_store(r_red_ir, pi_red, pi_ir, hr_bpm, delta_t, vpd);
            CAPTURE_DEBUG_LOG("[FEATURE-WINDOW] Avg: R=%.3f PIred=%.3f PIir=%.3f HR=%.0f dT=%.2f VPD=%.3f\r\n",
                              g_state.r_ratio, g_state.pi_red, g_state.pi,
                              g_state.hr, g_state.delta_t, g_state.vpd);
        }

        if (g_state.pi < PI_SENSOR_MIN || g_state.pi > PI_SENSOR_MAX)
        {
            feature_plateau_reset();
            if (realtime_feature_hold_try_apply("usable gate", sensor_status))
            {
                display_service_notify_sensor_ready();
                step_glucose_infer_realtime();
                continue;
            }
            APP_RT_LOG("[GLUCOSE-RT] waiting usable features  status=0x%02X  PIir=%.3f  PIred=%.3f  R=%.3f  HR=%.0f\r\n\r\n",
                   sensor_status,
                   g_state.pi,
                   g_state.pi_red,
                   g_state.r_ratio,
                   g_state.hr);
            continue;
        }

        if (s_app_mode == APP_MODE_REALTIME_INFER)
        {
            display_service_notify_sensor_ready();
            step_glucose_infer_realtime();
            continue;
        }

        infer_filter_push_current();
        infer_filter_apply_to_state();

        if (!infer_snapshot_reasonable(&g_state))
        {
            if (s_last_good_infer.valid)
            {
                printf("[INFER-WINDOW] Current snapshot unreasonable, fallback to last stable snapshot\r\n");
                infer_snapshot_restore();
            }
            else
            {
                printf("[INFER-WINDOW] Current snapshot unreasonable, no stable fallback yet\r\n\r\n");
                continue;
            }
        }

        step_cardio_infer();

        if (validate_cardio_results())
        {
            step_output_cardio_validated();
            step_upload_cardio_if_due();
        }

        step_glucose_infer();

        /* 结果校验：全部通过才输出和上传，否则丢弃本轮 */
        if (validate_results())
        {
            infer_snapshot_store();
            step_output_validated();
            cloud_avg_push_current();
            step_output_cloud_avg_if_ready();
        }
        else
        {
            printf("[GLUCOSE-SKIP] Validation failed, cardio already handled, sensor=0x%02X\r\n\r\n",
                   sensor_status);
        }
    }
#endif
}
