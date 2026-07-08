#ifndef UI_HOME_H
#define UI_HOME_H

#include "ui.h"

void ui_home_create(lv_obj_t * parent, lv_event_cb_t start_cb, lv_event_cb_t nav_ai_cb);
void ui_home_show(bool show);
void ui_home_render(ui_state_t state,
                    const ui_measurement_t * measurement,
                    const char * status_text,
                    lv_color_t status_color);

#endif /* UI_HOME_H */
