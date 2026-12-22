/* A cooperative stand-in for FreeRTOS.
 *
 * The display, input and meter-auto tasks run as coroutines (Emscripten
 * fibers in the browser, ucontext on a PC). A task runs until it blocks in
 * vTaskDelay() or xQueueReceive(). Time only moves in sim_rtos_tick(), so a
 * run is deterministic: the same keys at the same ticks give the same pixels.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "timers.h"
#include "sim.h"

#define MAX_TASKS   6
#define MAX_TIMERS  4
#define STACK_BYTES (128 * 1024)

#ifdef __EMSCRIPTEN__
#include <emscripten/fiber.h>
typedef emscripten_fiber_t ctx_t;
static char main_asyncify[16 * 1024];
#else
#include <ucontext.h>
typedef ucontext_t ctx_t;
#endif

struct sim_queue { uint8_t *buf; size_t len, item, head, count; };

typedef struct {
    TaskFunction_t fn;
    void          *arg;
    unsigned long  prio;
    TickType_t     wake;
    bool           forever;             /* portMAX_DELAY */
    QueueHandle_t  wait_q;              /* also wakes when this has an item */
    ctx_t          ctx;
    char          *stack;
#ifdef __EMSCRIPTEN__
    char           asyncify[64 * 1024];
#endif
} task_t;

typedef struct { TickType_t period, next; TimerCallbackFunction_t cb; bool on; } sim_timer_t;

static TickType_t  now;
static task_t     *tasks[MAX_TASKS];
static int         ntasks;
static task_t     *cur;                 /* NULL = not inside a task */
static ctx_t       main_ctx;
static sim_timer_t timers[MAX_TIMERS];
static int         ntimers;

static void die(const char *why) { fprintf(stderr, "sim_rtos: %s\n", why); abort(); }

/* ── coroutines ─────────────────────────────────────────────────────── */

#ifdef __EMSCRIPTEN__
static void entry(void *p) { task_t *t = p; t->fn(t->arg); die("a task returned"); }
static void ctx_make(task_t *t)
{
    static bool main_ready;
    if (!main_ready) {
        emscripten_fiber_init_from_current_context(&main_ctx, main_asyncify, sizeof main_asyncify);
        main_ready = true;
    }
    emscripten_fiber_init(&t->ctx, entry, t, t->stack, STACK_BYTES, t->asyncify, sizeof t->asyncify);
}
static void ctx_swap(ctx_t *from, ctx_t *to) { emscripten_fiber_swap(from, to); }
#else
static void entry(void) { cur->fn(cur->arg); die("a task returned"); }
static void ctx_make(task_t *t)
{
    getcontext(&t->ctx);
    t->ctx.uc_stack.ss_sp = t->stack;
    t->ctx.uc_stack.ss_size = STACK_BYTES;
    t->ctx.uc_link = NULL;
    makecontext(&t->ctx, entry, 0);
}
static void ctx_swap(ctx_t *from, ctx_t *to) { swapcontext(from, to); }
#endif

static void block(TickType_t wait, QueueHandle_t q)
{
    cur->wake = now + wait;
    cur->forever = (wait == portMAX_DELAY);
    cur->wait_q = q;
    task_t *me = cur;
    ctx_swap(&me->ctx, &main_ctx);
}

static bool due(const task_t *t)
{
    if (t->wait_q && t->wait_q->count) return true;
    return !t->forever && (int32_t)(now - t->wake) >= 0;
}

static void run_due(void)
{
    /* Highest priority first, again from the top after each one: the order
     * FreeRTOS would pick. The bound catches a task that never blocks. */
    for (int guard = 0; ; guard++) {
        task_t *best = NULL;
        for (int i = 0; i < ntasks; i++)
            if (due(tasks[i]) && (!best || tasks[i]->prio > best->prio)) best = tasks[i];
        if (!best) return;
        if (guard > 10000) die("a task never blocks");
        cur = best;
        ctx_swap(&main_ctx, &best->ctx);
        cur = NULL;
    }
}

void sim_rtos_tick(void)
{
    now++;
    for (int i = 0; i < ntimers; i++)
        if (timers[i].on && (int32_t)(now - timers[i].next) >= 0) {
            timers[i].next = now + timers[i].period;
            timers[i].cb(&timers[i]);
        }
    run_due();
}

/* ── tasks ──────────────────────────────────────────────────────────── */

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, unsigned stack,
                       void *arg, UBaseType_t prio, TaskHandle_t *out)
{
    (void)name; (void)stack;
    if (ntasks == MAX_TASKS) die("too many tasks");
    task_t *t = calloc(1, sizeof *t);
    if (!t || !(t->stack = aligned_alloc(16, STACK_BYTES))) die("out of memory");
    t->fn = fn; t->arg = arg; t->prio = prio; t->wake = now;
    ctx_make(t);
    tasks[ntasks++] = t;
    if (out) *out = t;
    return pdPASS;
}

TickType_t xTaskGetTickCount(void) { return now; }
void vTaskDelay(TickType_t n) { if (cur) block(n ? n : 1, NULL); }

/* ── queues ─────────────────────────────────────────────────────────── */

QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item)
{
    QueueHandle_t q = calloc(1, sizeof *q);
    if (!q || !(q->buf = calloc(len, item))) die("out of memory");
    q->len = len; q->item = item;
    return q;
}

BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    (void)wait;                         /* every sender in the UI passes 0 */
    if (q->count == q->len) return pdFALSE;
    memcpy(q->buf + ((q->head + q->count) % q->len) * q->item, item, q->item);
    q->count++;
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    if (!q->count && wait && cur) block(wait, q);
    if (!q->count) return pdFALSE;
    memcpy(item, q->buf + q->head * q->item, q->item);
    q->head = (q->head + 1) % q->len;
    q->count--;
    return pdTRUE;
}

/* ── timers, heap ───────────────────────────────────────────────────── */

TimerHandle_t xTimerCreate(const char *name, TickType_t period, UBaseType_t reload,
                           void *id, TimerCallbackFunction_t cb)
{
    (void)name; (void)reload; (void)id;
    if (ntimers == MAX_TIMERS) die("too many timers");
    timers[ntimers] = (sim_timer_t){ .period = period, .cb = cb };
    return &timers[ntimers++];
}
BaseType_t xTimerStart(TimerHandle_t t, TickType_t wait)
{
    (void)wait;
    sim_timer_t *tm = t;
    tm->next = now + tm->period;
    tm->on = true;
    return pdPASS;
}
void  *pvPortMalloc(size_t n) { return malloc(n); }
void   vPortFree(void *p) { free(p); }
size_t xPortGetFreeHeapSize(void) { return 24u * 1024u; }   /* About screen only */
