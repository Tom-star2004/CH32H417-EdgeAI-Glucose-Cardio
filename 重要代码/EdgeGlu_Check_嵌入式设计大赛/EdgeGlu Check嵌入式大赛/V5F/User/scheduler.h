#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdint.h>

typedef void (*scheduler_task_func_t)(void);

typedef struct {
    scheduler_task_func_t task_func;
    uint32_t rate_ms;
    uint32_t last_run;
    const char *name;
} scheduler_task_t;

void scheduler_init(scheduler_task_t *tasks, uint8_t task_num);
void scheduler_run(void);

#endif /* SCHEDULER_H */
