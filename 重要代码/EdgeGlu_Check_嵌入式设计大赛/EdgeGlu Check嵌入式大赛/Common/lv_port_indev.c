#include "lv_port_indev.h"

#include "board_config.h"
#include "debug.h"
#include "ft6236.h"
#include "lvgl.h"

#define LV_PORT_INDEV_TOUCH_LOG    0U
/* HOLD：松手后还维持 PRESSED 状态的兜底时长，应对单次轮询丢点；
 * 原来 120ms 过长，会造成"松手 100ms 才响应"的体感。
 * 30ms 已足够掩盖 ft6236 偶发掉点（< 1 帧）。 */
#define LV_PORT_INDEV_HOLD_MS      30U
/* 触摸轮询周期：默认跟随 LV_DEF_REFR_PERIOD(16ms)，单独调小到 6ms
 * 让 indev → LVGL 事件链路最快 6ms 内拿到按下/松开。 */
#define LV_PORT_INDEV_READ_MS      6U

static bool g_touch_ready = false;

static void touchpad_read(lv_indev_t * indev, lv_indev_data_t * data)
{
    static int32_t last_x = 0;
    static int32_t last_y = 0;
    static uint32_t last_press_ms = 0U;
    uint32_t now_ms;
#if LV_PORT_INDEV_TOUCH_LOG
    static bool last_pressed = false;
    static uint32_t last_log_ms = 0;
#endif
    ft6236_point_t point;

    (void)indev;

    now_ms = board_millis();

    if(g_touch_ready && ft6236_read(&point) && point.pressed) {
        last_x = point.x;
        last_y = point.y;
        last_press_ms = now_ms;
        data->state = LV_INDEV_STATE_PRESSED;
    }
    else if((last_press_ms != 0U) &&
            (now_ms >= last_press_ms) &&
            ((now_ms - last_press_ms) < LV_PORT_INDEV_HOLD_MS)) {
        data->state = LV_INDEV_STATE_PRESSED;
    }
    else {
        data->state = LV_INDEV_STATE_RELEASED;
    }

    data->point.x = last_x;
    data->point.y = last_y;

#if LV_PORT_INDEV_TOUCH_LOG
    {
        uint32_t now_ms = board_millis();

        if(data->state == LV_INDEV_STATE_PRESSED) {
            if((!last_pressed) || ((now_ms - last_log_ms) >= 150U)) {
                printf("touch: pressed x=%ld y=%ld\r\n", (long)last_x, (long)last_y);
                last_log_ms = now_ms;
            }
            last_pressed = true;
        }
        else if(last_pressed) {
            printf("touch: released x=%ld y=%ld\r\n", (long)last_x, (long)last_y);
            last_pressed = false;
            last_log_ms = now_ms;
        }
    }
#endif
}

void lv_port_indev_init(void)
{
    lv_indev_t * indev;

    g_touch_ready = ft6236_init();
    printf("lv_port_indev_init: FT6236 %s\r\n", g_touch_ready ? "ready" : "not ready");

    indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touchpad_read);

    /* 把 LVGL 内部 indev read_timer 周期从默认 LV_DEF_REFR_PERIOD(16ms)
     * 缩短为 LV_PORT_INDEV_READ_MS(6ms)，加快触摸事件的响应。
     * 注意：本身只影响 indev 读取频率，不会拖累渲染速度。 */
    {
        lv_timer_t * read_timer = lv_indev_get_read_timer(indev);
        if(read_timer != NULL) {
            lv_timer_set_period(read_timer, LV_PORT_INDEV_READ_MS);
        }
    }
}

bool lv_port_indev_touch_ready(void)
{
    return g_touch_ready;
}
