#include "scheduler.h"

#include "debug.h"

extern uint32_t board_millis(void);

#define SCHEDULER_DIAG_ENABLED      0U
#define SCHEDULER_DIAG_COST_MS      40U

static scheduler_task_t *s_tasks = 0;
static uint8_t s_task_num = 0U;

void scheduler_init(scheduler_task_t *tasks, uint8_t task_num)
{
    uint8_t i;
    uint32_t now;

    s_tasks = tasks;
    s_task_num = task_num;
    now = board_millis();

    for (i = 0U; i < s_task_num; i++)
    {
        s_tasks[i].last_run = now;
    }
}

void scheduler_run(void)
{
    uint8_t i;
    uint32_t now;
    uint32_t end_ms;
#if SCHEDULER_DIAG_ENABLED
    uint32_t start_ms;
    uint32_t cost_ms;
#endif

    if (s_tasks == 0 || s_task_num == 0U)
    {
        return;
    }

    now = board_millis();
    for (i = 0U; i < s_task_num; i++)
    {
        if (s_tasks[i].task_func == 0 || s_tasks[i].rate_ms == 0U)
        {
            continue;
        }

        if ((now < s_tasks[i].last_run) ||
            ((now - s_tasks[i].last_run) >= s_tasks[i].rate_ms))
        {
#if SCHEDULER_DIAG_ENABLED
            start_ms = board_millis();
#endif
            s_tasks[i].task_func();
            end_ms = board_millis();
            s_tasks[i].last_run = end_ms;
#if SCHEDULER_DIAG_ENABLED
            cost_ms = (end_ms >= start_ms) ? (end_ms - start_ms) : 0U;
            if (cost_ms >= SCHEDULER_DIAG_COST_MS)
            {
                printf("[TASK-DIAG] name=%s cost=%lums tick=%lu\r\n",
                       (s_tasks[i].name != 0) ? s_tasks[i].name : "?",
                       (unsigned long)cost_ms,
                       (unsigned long)end_ms);
            }
#endif
        }
    }
}
