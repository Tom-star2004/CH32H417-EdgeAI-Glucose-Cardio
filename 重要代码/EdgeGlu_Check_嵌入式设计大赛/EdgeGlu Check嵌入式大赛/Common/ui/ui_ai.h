#ifndef UI_AI_H
#define UI_AI_H

#include "ui.h"

void ui_ai_create(lv_obj_t * parent,
                  lv_event_cb_t nav_home_cb,
                  lv_event_cb_t quick_cb,
                  lv_event_cb_t send_cb);
void ui_ai_show(bool show);
void ui_ai_render(ui_state_t state,
                  const ui_measurement_t * measurement,
                  const char * status_text,
                  lv_color_t status_color,
                  const char * reply_text,
                  int advice_level);

#endif /* UI_AI_H */
