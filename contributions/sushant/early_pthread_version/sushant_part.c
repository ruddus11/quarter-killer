/*
 * Spacecraft Communication System  -  Team Quarter Killer
 * Part: Sender / Receiver tasks, Message types, XOR encryption, Logging
 *
 * Build : gcc -Wall -Wextra -pthread -o spacecraft sushant_part.c
 * Run   : ./spacecraft
 *
 * NOTE: The queue below is a SIMPLE PLACEHOLDER (plain FIFO) so this file
 * runs on its own. Cho's priority queue + retry/backoff should replace
 * queue_push() and queue_pop() (same function names, same arguments).
 */

#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* 1. Message types and message structure                              */
/* ------------------------------------------------------------------ */
typedef enum {
    MSG_NORMAL = 0,
    MSG_EMERGENCY = 1,
    MSG_SYSTEM = 2
} MessageType;

#define PAYLOAD_SIZE 128
#define XOR_KEY      0x5A          /* shared secret key (simulation only) */
#define TOTAL_MSGS   10            /* how many messages the sender creates */

typedef struct {
    int         id;
    MessageType type;
    time_t      timestamp;
    size_t      length;
    char        payload[PAYLOAD_SIZE];   /* encrypted while in the queue */
} Message;

static const char *type_name(MessageType t)
{
    switch (t) {
        case MSG_NORMAL:    return "NORMAL";
        case MSG_EMERGENCY: return "EMERGENCY";
        case MSG_SYSTEM:    return "SYSTEM";
        default:            return "UNKNOWN";
    }
}

/* ------------------------------------------------------------------ */
/* 2. XOR encryption (same function encrypts AND decrypts)             */
/* ------------------------------------------------------------------ */
static void xor_crypt(char *data, size_t len, unsigned char key)
{
    for (size_t i = 0; i < len; i++)
        data[i] = (char)((unsigned char)data[i] ^ key);
}

/* ------------------------------------------------------------------ */
/* 3. Logger (thread-safe, timestamps, writes to screen + file)        */
/* ------------------------------------------------------------------ */
static FILE           *log_file = NULL;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;

static int logger_init(const char *filename)
{
    log_file = fopen(filename, "a");
    return log_file ? 0 : -1;
}

static void logger_close(void)
{
    if (log_file) fclose(log_file);
    log_file = NULL;
}

/* event: "SENT", "RECEIVED", "DECRYPTED", ...   info: extra text */
static void log_event(const char *event, const Message *m, const char *info)
{
    char stamp[32];
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tmv);

    pthread_mutex_lock(&log_lock);
    char line[256];
    snprintf(line, sizeof line, "[%s] %-9s | id=%02d | type=%-9s | %s\n",
             stamp, event, m ? m->id : -1, m ? type_name(m->type) : "-",
             info ? info : "");
    fputs(line, stdout);
    if (log_file) { fputs(line, log_file); fflush(log_file); }
    pthread_mutex_unlock(&log_lock);
}

/* ------------------------------------------------------------------ */
/* 4. PLACEHOLDER queue (replace with Cho's priority queue)            */
/* ------------------------------------------------------------------ */
#define QUEUE_CAP 32

static Message         q_buf[QUEUE_CAP];
static int             q_head = 0, q_tail = 0, q_count = 0, q_closed = 0;
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  q_not_empty = PTHREAD_COND_INITIALIZER;
static pthread_cond_t  q_not_full  = PTHREAD_COND_INITIALIZER;

static void queue_push(const Message *m)
{
    pthread_mutex_lock(&q_lock);
    while (q_count == QUEUE_CAP)
        pthread_cond_wait(&q_not_full, &q_lock);
    q_buf[q_tail] = *m;
    q_tail = (q_tail + 1) % QUEUE_CAP;
    q_count++;
    pthread_cond_signal(&q_not_empty);
    pthread_mutex_unlock(&q_lock);
}

/* returns 1 if a message was taken, 0 if queue is closed and empty */
static int queue_pop(Message *out)
{
    pthread_mutex_lock(&q_lock);
    while (q_count == 0 && !q_closed)
        pthread_cond_wait(&q_not_empty, &q_lock);
    if (q_count == 0) {
        pthread_mutex_unlock(&q_lock);
        return 0;
    }
    *out = q_buf[q_head];
    q_head = (q_head + 1) % QUEUE_CAP;
    q_count--;
    pthread_cond_signal(&q_not_full);
    pthread_mutex_unlock(&q_lock);
    return 1;
}

static void queue_close(void)
{
    pthread_mutex_lock(&q_lock);
    q_closed = 1;
    pthread_cond_broadcast(&q_not_empty);
    pthread_mutex_unlock(&q_lock);
}

/* ------------------------------------------------------------------ */
/* 5. Sender task                                                      */
/* ------------------------------------------------------------------ */
static void *sender_task(void *arg)
{
    (void)arg;
    static const char *samples[] = {
        "Telemetry: battery 87%",
        "Telemetry: antenna aligned",
        "ALERT: oxygen pressure low",
        "ALERT: solar panel fault",
        "SYSTEM: clock sync request",
        "SYSTEM: software heartbeat"
    };

    for (int i = 1; i <= TOTAL_MSGS; i++) {
        Message m;
        memset(&m, 0, sizeof m);
        m.id = i;

        /* pick a type: mostly NORMAL, some EMERGENCY and SYSTEM */
        int r = rand() % 10;
        m.type = (r < 6) ? MSG_NORMAL : (r < 8) ? MSG_EMERGENCY : MSG_SYSTEM;

        const char *text = (m.type == MSG_NORMAL)    ? samples[rand() % 2]
                         : (m.type == MSG_EMERGENCY) ? samples[2 + rand() % 2]
                                                     : samples[4 + rand() % 2];
        strncpy(m.payload, text, PAYLOAD_SIZE - 1);
        m.length    = strlen(m.payload);
        m.timestamp = time(NULL);

        log_event("CREATED", &m, m.payload);

        xor_crypt(m.payload, m.length, XOR_KEY);        /* encrypt */
        log_event("ENCRYPTED", &m, "payload encrypted with XOR");

        log_event("SENT", &m, "pushed to message queue");
        queue_push(&m);                                  /* send into queue */

        usleep(200000);                                  /* 0.2 s between messages */
    }

    queue_close();      /* tell the receiver no more messages are coming */
    return NULL;
}

/* ------------------------------------------------------------------ */
/* 6. Receiver task                                                    */
/* ------------------------------------------------------------------ */
static void *receiver_task(void *arg)
{
    (void)arg;
    Message m;
    int received = 0;

    while (queue_pop(&m)) {
        log_event("RECEIVED", &m, "taken from message queue");

        xor_crypt(m.payload, m.length, XOR_KEY);         /* decrypt */
        m.payload[m.length] = '\0';

        char info[PAYLOAD_SIZE + 16];
        snprintf(info, sizeof info, "message: \"%s\"", m.payload);
        log_event("DECRYPTED", &m, info);
        received++;
    }

    char summary[64];
    snprintf(summary, sizeof summary, "total received = %d", received);
    log_event("DONE", NULL, summary);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* 7. Main                                                             */
/* ------------------------------------------------------------------ */
int main(void)
{
    srand((unsigned)time(NULL));

    if (logger_init("spacecraft_log.txt") != 0) {
        perror("cannot open log file");
        return 1;
    }
    log_event("START", NULL, "Spacecraft Communication System started");

    pthread_t sender, receiver;
    pthread_create(&receiver, NULL, receiver_task, NULL);
    pthread_create(&sender,   NULL, sender_task,   NULL);

    pthread_join(sender, NULL);
    pthread_join(receiver, NULL);

    log_event("STOP", NULL, "System finished");
    logger_close();
    return 0;
}
