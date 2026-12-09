/*
 * Spacecraft Communication System  -  Team Quarter Killer
 * FreeRTOS version: Sender / Receiver / Logger tasks, message types,
 * XOR encryption and logging.   (see README.md for the full explanation)
 *
 * Tasks     : sender_task, receiver_task, logger_task
 * Queues    : msg_queue (messages), log_queue (log entries)
 * Placeholder for teammates:
 *   - Cho's priority handling + retry/backoff plugs into queue_send()/queue_receive().
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

/* ---------------- 1. Message types and structures ---------------- */
typedef enum {
    MSG_NORMAL    = 0,   /* routine telemetry / status data           */
    MSG_EMERGENCY = 1,   /* urgent alerts, must be handled first      */
    MSG_SYSTEM    = 2    /* internal housekeeping (heartbeat, sync)   */
} MessageType;

#define PAYLOAD_SIZE   64
#define XOR_KEY        0x5A        /* simulation key only */
#define TOTAL_MSGS     10
#define MSG_QUEUE_LEN  8
#define LOG_QUEUE_LEN  32

typedef struct {
    int          id;
    MessageType  type;
    TickType_t   created_tick;
    size_t       length;
    char         payload[PAYLOAD_SIZE];   /* encrypted while inside msg_queue */
} Message;

typedef struct {
    TickType_t tick;
    char       event[12];
    int        id;                 /* -1 = not tied to a message */
    int        type;               /* -1 = none                  */
    char       info[PAYLOAD_SIZE + 16];
    int        is_last;            /* 1 = final entry, logger stops the program */
} LogEntry;

static QueueHandle_t msg_queue;
static QueueHandle_t log_queue;

static const char *type_name(int t)
{
    switch (t) {
        case MSG_NORMAL:    return "NORMAL";
        case MSG_EMERGENCY: return "EMERGENCY";
        case MSG_SYSTEM:    return "SYSTEM";
        default:            return "-";
    }
}

/* ---------------- 2. XOR encryption (encrypts and decrypts) ---------------- */
static void xor_crypt(char *data, size_t len, unsigned char key)
{
    for (size_t i = 0; i < len; i++)
        data[i] = (char)((unsigned char)data[i] ^ key);
}

/* ---------------- 3. Logging API (any task calls this) ---------------- */
static void log_event(const char *event, const Message *m, const char *info, int is_last)
{
    LogEntry e;
    memset(&e, 0, sizeof e);
    e.tick = xTaskGetTickCount();
    strncpy(e.event, event, sizeof e.event - 1);
    e.id   = m ? m->id : -1;
    e.type = m ? (int)m->type : -1;
    if (info) strncpy(e.info, info, sizeof e.info - 1);
    e.is_last = is_last;
    xQueueSend(log_queue, &e, portMAX_DELAY);    /* logger task prints it */
}

/* ---------------- 4. Queue wrappers (Cho replaces the inside) ---------------- */
static BaseType_t queue_send(const Message *m)    { return xQueueSend(msg_queue, m, portMAX_DELAY); }
static BaseType_t queue_receive(Message *m)       { return xQueueReceive(msg_queue, m, portMAX_DELAY); }

/* ---------------- 5. Logger task ---------------- */
static void logger_task(void *arg)
{
    (void)arg;
    LogEntry e;
    for (;;) {
        if (xQueueReceive(log_queue, &e, portMAX_DELAY) == pdTRUE) {
            printf("[T+%05lu ms] %-9s | id=%02d | type=%-9s | %s\n",
                   (unsigned long)e.tick, e.event, e.id, type_name(e.type), e.info);
            fflush(stdout);
            if (e.is_last) exit(0);   /* simulator only; on real hardware use vTaskEndScheduler()/halt */
        }
    }
}

/* ---------------- 6. Sender task ---------------- */
static void sender_task(void *arg)
{
    (void)arg;
    static const char *samples[] = {
        "Telemetry: battery 87%", "Telemetry: antenna aligned",
        "ALERT: oxygen pressure low", "ALERT: solar panel fault",
        "SYSTEM: clock sync request", "SYSTEM: software heartbeat"
    };

    for (int i = 1; i <= TOTAL_MSGS; i++) {
        Message m;
        memset(&m, 0, sizeof m);
        m.id = i;
        int r = rand() % 10;
        m.type = (r < 6) ? MSG_NORMAL : (r < 8) ? MSG_EMERGENCY : MSG_SYSTEM;
        const char *text = (m.type == MSG_NORMAL)    ? samples[rand() % 2]
                         : (m.type == MSG_EMERGENCY) ? samples[2 + rand() % 2]
                                                     : samples[4 + rand() % 2];
        strncpy(m.payload, text, PAYLOAD_SIZE - 1);
        m.length       = strlen(m.payload);
        m.created_tick = xTaskGetTickCount();
        log_event("CREATED", &m, m.payload, 0);

        xor_crypt(m.payload, m.length, XOR_KEY);
        log_event("ENCRYPTED", &m, "payload encrypted with XOR", 0);

        log_event("SENT", &m, "put into message queue", 0);
        queue_send(&m);

        vTaskDelay(pdMS_TO_TICKS(200));           /* 0.2 s between messages */
    }
    vTaskDelete(NULL);                            /* sender has finished */
}

/* ---------------- 7. Receiver task ---------------- */
static void receiver_task(void *arg)
{
    (void)arg;
    Message m;
    int received = 0;

    while (received < TOTAL_MSGS) {
        if (queue_receive(&m) == pdTRUE) {
            log_event("RECEIVED", &m, "taken from message queue", 0);
            xor_crypt(m.payload, m.length, XOR_KEY);
            m.payload[m.length] = '\0';
            char info[PAYLOAD_SIZE + 16];
            snprintf(info, sizeof info, "message: \"%s\"", m.payload);
            log_event("DECRYPTED", &m, info, 0);
            received++;
        }
    }
    char summary[48];
    snprintf(summary, sizeof summary, "total received = %d", received);
    log_event("DONE", NULL, summary, 1);          /* last entry: logger ends the program */
    vTaskDelete(NULL);
}

/* ---------------- 8. Main: create queues and tasks, start scheduler ---------------- */
int main(void)
{
    srand((unsigned)time(NULL));   /* different message order every run (simulator uses the PC clock) */

    msg_queue = xQueueCreate(MSG_QUEUE_LEN, sizeof(Message));
    log_queue = xQueueCreate(LOG_QUEUE_LEN, sizeof(LogEntry));
    configASSERT(msg_queue != NULL && log_queue != NULL);

    xTaskCreate(logger_task,   "Logger",   configMINIMAL_STACK_SIZE * 4, NULL, 1, NULL);
    xTaskCreate(receiver_task, "Receiver", configMINIMAL_STACK_SIZE * 4, NULL, 2, NULL);
    xTaskCreate(sender_task,   "Sender",   configMINIMAL_STACK_SIZE * 4, NULL, 2, NULL);

    vTaskStartScheduler();       /* never returns while tasks are running */
    return 0;
}

