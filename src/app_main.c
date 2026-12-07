#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "msg_queue.h"
#include "quarter_killer_log.h"
#include "quarter_killer_retry.h"
#include "quarter_killer_xor.h"

#define PRIO_CHECKER   6U
#define PRIO_EMERGENCY 5U
#define PRIO_SENDER    4U
#define PRIO_RECEIVER  3U
#define PRIO_RETRY     2U
#define PRIO_LOGGER    1U
#define MAX_MESSAGES   64U

typedef enum
{
    DEMO_NORMAL,
    DEMO_FIFO,
    DEMO_RECOVERY,
    DEMO_OVERLOAD,
    DEMO_LATE_EMERGENCY
} demo_mode_t;

typedef struct
{
    const char * name;
    demo_mode_t mode;
    mq_mode_t queue_mode;
    unsigned calls[ QUARTER_KILLER_MSG_TYPE_COUNT ];
    TickType_t sender_gap, receiver_gap;
    unsigned recover, exhaust, overflow, emergency_recover;
} scenario_t;

static const scenario_t s_scenarios[] = {
    { .name = "normal",
      .mode = DEMO_NORMAL,
      .queue_mode = MQ_MODE_PRIORITY,
      .calls = { 3, 3, 6 },
      .sender_gap = 10,
      .receiver_gap = 20 },
    { .name = "fifo",
      .mode = DEMO_FIFO,
      .queue_mode = MQ_MODE_SINGLE_FIFO,
      .calls = { 3, 3, 6 },
      .sender_gap = 10,
      .receiver_gap = 20 },
    { .name = "recovery",
      .mode = DEMO_RECOVERY,
      .queue_mode = MQ_MODE_PRIORITY,
      .calls = { 10, 3, 20 },
      .recover = 6,
      .emergency_recover = 2 },
    { .name = "overload",
      .mode = DEMO_OVERLOAD,
      .queue_mode = MQ_MODE_PRIORITY,
      .calls = { 10, 3, 32 },
      .recover = 2,
      .exhaust = 14,
      .overflow = 2,
      .emergency_recover = 2 },
    { .name = "late_emergency",
      .mode = DEMO_LATE_EMERGENCY,
      .queue_mode = MQ_MODE_PRIORITY,
      .calls = { 10, 3, 32 },
      .recover = 16,
      .overflow = 2,
      .emergency_recover = 2 },
};

static const char * s_text[] = {
    "ALERT: oxygen pressure low",
    "SYSTEM: software heartbeat",
    "Telemetry: battery 87%",
};
static const char * s_names[] = { "EMG_TX", "SYS_TX", "NOR_TX" };
static const TickType_t s_start[] = { 40, 20, 0 };
static quarter_killer_msg_type_t s_types[] = { QUARTER_KILLER_MSG_EMERGENCY, QUARTER_KILLER_MSG_SYSTEM,
                                               QUARTER_KILLER_MSG_NORMAL };

static const scenario_t * s_case;
static unsigned s_total;
static quarter_killer_msg_t s_original[ MAX_MESSAGES + 1 ];
static bool s_seen[ MAX_MESSAGES + 1 ];
static unsigned s_senders_finished, s_received, s_bad_identity, s_bad_payload, s_bad_order, s_bad_retry;
static unsigned s_fifo_inversions;
static TickType_t s_last_enqueue_tick;
static unsigned s_rx_retries, s_rx_emergency, s_rx_emergency_retries, s_first_try_full;
static UBaseType_t s_actual_prio[ QUARTER_KILLER_MSG_TYPE_COUNT ];
static SemaphoreHandle_t s_receiver_done, s_all_sent, s_normal_sent, s_allow_retry;
static int s_result = EXIT_FAILURE;

static bool drain_before_retry( void )
{
    return s_case->mode == DEMO_RECOVERY || s_case->mode == DEMO_LATE_EMERGENCY;
}

static void require_queue_ok( const char * operation, mq_result_t result )
{
    if( result != MQ_OK )
    {
        fprintf( stderr, "%s failed: %d\n", operation, ( int )result );
        abort();
    }
}

static void sender_task( void * arg )
{
    quarter_killer_msg_type_t type = *( const quarter_killer_msg_type_t * )arg;
    unsigned i;
    bool last_sender;
    s_actual_prio[ type ] = uxTaskPriorityGet( NULL );
    if( s_case->mode == DEMO_LATE_EMERGENCY && type == QUARTER_KILLER_MSG_EMERGENCY )
    {
        xSemaphoreTake( s_normal_sent, portMAX_DELAY );
    }
    if( s_case->sender_gap && s_start[ type ] )
    {
        vTaskDelay( s_start[ type ] );
    }

    for( i = 0; i < s_case->calls[ type ]; i++ )
    {
        quarter_killer_msg_t msg;
        mq_result_t result;
        require_queue_ok( "mq_msg_init",
                          mq_msg_init( &msg, type, s_text[ type ], ( uint16_t )strlen( s_text[ type ] ) ) );
        quarter_killer_xor_encrypt( &msg );
        if( msg.id == 0U || msg.id > MAX_MESSAGES )
        {
            abort();
        }
        s_original[ msg.id ] = msg;
        result = mq_send( &msg, 0U );
        if( result != MQ_ERR_FULL )
        {
            require_queue_ok( "mq_send", result );
        }
        if( result == MQ_ERR_FULL )
        {
            taskENTER_CRITICAL();
            s_first_try_full++;
            taskEXIT_CRITICAL();
        }
        log_event( result == MQ_OK ? "TX" : "FULL", &msg, "seq=%u encrypted=%u", ( unsigned )msg.seq,
                   ( unsigned )msg.encrypted );
        if( s_case->sender_gap )
        {
            vTaskDelay( s_case->sender_gap );
        }
    }

    taskENTER_CRITICAL();
    last_sender = ++s_senders_finished == QUARTER_KILLER_MSG_TYPE_COUNT;
    taskEXIT_CRITICAL();
    if( s_case->mode == DEMO_LATE_EMERGENCY && type == QUARTER_KILLER_MSG_NORMAL )
    {
        xSemaphoreGive( s_normal_sent );
    }
    if( last_sender )
    {
        xSemaphoreGive( s_all_sent );
    }
    vTaskDelete( NULL );
}

static void accept_received( quarter_killer_msg_t * msg, unsigned * last_seq, quarter_killer_msg_type_t * last_type )
{
    if( msg->id == 0U || msg->id > s_total || s_seen[ msg->id ] )
    {
        s_bad_identity++;
    }
    else
    {
        const quarter_killer_msg_t * original = &s_original[ msg->id ];
        s_seen[ msg->id ] = true;
        if( original->id != msg->id || original->type != msg->type || original->seq != msg->seq ||
            original->timestamp != msg->timestamp || original->payload_len != msg->payload_len ||
            memcmp( original->payload, msg->payload, msg->payload_len ) != 0 )
        {
            s_bad_identity++;
        }
    }

    if( msg->retry_count > RETRY_LIMIT )
    {
        s_bad_retry++;
    }
    if( msg->retry_count )
    {
        s_rx_retries++;
        if( msg->type == QUARTER_KILLER_MSG_EMERGENCY )
        {
            s_rx_emergency_retries++;
        }
    }
    if( msg->type == QUARTER_KILLER_MSG_EMERGENCY )
    {
        s_rx_emergency++;
    }

    if( !msg->encrypted )
    {
        s_bad_payload++;
    }
    quarter_killer_xor_decrypt( msg );
    if( msg->encrypted || msg->payload_len != strlen( s_text[ msg->type ] ) ||
        memcmp( msg->payload, s_text[ msg->type ], msg->payload_len ) != 0 )
    {
        s_bad_payload++;
    }

    /* 전체 수신 순서는 모든 메시지를 먼저 넣어 둔 정상 시나리오에서만 검사해요. 뒤늦게 도착한 메시지는 이미 수신한 메시지보다 앞설 수 없어요.
     */
    if( s_case->queue_mode == MQ_MODE_SINGLE_FIFO )
    {
        /* 단일 FIFO는 도착 순서대로 나와야 하므로 enqueue 시각이 줄어들면 안 돼요.
         * 유형이 거꾸로 나온 횟수는 우선순위 모드와 다르다는 증거로 세요. */
        if( msg->enqueue_tick < s_last_enqueue_tick || msg->seq <= last_seq[ msg->type ] )
        {
            s_bad_order++;
        }
        if( msg->type < *last_type )
        {
            s_fifo_inversions++;
        }
        s_last_enqueue_tick = msg->enqueue_tick;
    }
    else if( msg->type < *last_type || msg->seq <= last_seq[ msg->type ] )
    {
        s_bad_order++;
    }
    *last_type = msg->type;
    last_seq[ msg->type ] = msg->seq;
    s_received++;
    log_event( "RX", msg, "seq=%u retries=%u %.*s", ( unsigned )msg->seq, ( unsigned )msg->retry_count,
               ( int )msg->payload_len, ( const char * )msg->payload );
    if( s_case->receiver_gap != 0U )
    {
        vTaskDelay( s_case->receiver_gap );
    }
}

static void receiver_task( void * arg )
{
    unsigned last_seq[ QUARTER_KILLER_MSG_TYPE_COUNT ] = { 0 };
    quarter_killer_msg_type_t last_type = QUARTER_KILLER_MSG_EMERGENCY;
    quarter_killer_msg_t msg;
    bool first_drain = drain_before_retry();
    ( void )arg;

    xSemaphoreTake( s_all_sent, portMAX_DELAY );
    /* 과부하 시나리오는 재시도가 끝날 때까지 일반·시스템 수신을 미뤄요.
     * 그동안에도 긴급 메시지는 받아서, 긴급 재시도가 큐의 빈자리를 쓰게 해요. */
    if( s_case->mode == DEMO_OVERLOAD )
    {
        while( retry_stats().pending != 0U )
        {
            if( mq_try_receive_type( &msg, QUARTER_KILLER_MSG_EMERGENCY, 0U ) == MQ_OK )
            {
                accept_received( &msg, last_seq, &last_type );
            }
            else
            {
                vTaskDelay( 1U );
            }
        }
    }
    for( ;; )
    {
        mq_result_t result = mq_receive( &msg, first_drain ? 0U : 20U );
        if( result == MQ_ERR_EMPTY )
        {
            if( first_drain )
            {
                first_drain = false;
                xSemaphoreGive( s_allow_retry );
                continue;
            }
            /* 송신은 모두 끝났고, 수신 태스크보다 우선순위가 낮은 Retry는 빈 큐 확인과 대기 건수 확인 사이에 끼어들지 못해요.
             */
            if( retry_stats().pending == 0U )
            {
                break;
            }
            continue;
        }
        require_queue_ok( "mq_receive", result );
        accept_received( &msg, last_seq, &last_type );
    }
    xSemaphoreGive( s_receiver_done );
    vTaskDelete( NULL );
}

static bool check( const char * label, bool ok )
{
    log_event( "CHECK", NULL, "%s: %s", label, ok ? "PASS" : "FAIL" );
    return ok;
}

static void checker_task( void * arg )
{
    retry_stats_t r;
    mq_status_t q;
    uint32_t inserted = 0, received = 0, failed = 0;
    unsigned i;
    bool ok;
    ( void )arg;
    if( xSemaphoreTake( s_receiver_done, 5000U ) != pdTRUE )
    {
        log_finish( "RESULT: FAIL (timeout)" );
        vTaskDelete( NULL );
        return;
    }
    r = retry_stats();
    require_queue_ok( "mq_get_status", mq_get_status( &q ) );
    for( i = 0; i < QUARTER_KILLER_MSG_TYPE_COUNT; i++ )
    {
        const mq_type_status_t * s = &q.type[ i ];
        inserted += s->sent;
        received += s->received;
        failed += s->failed;
        log_event( "QUEUE", NULL, "%s in=%u out=%u failed=%u peak=%u avg_wait=%.1f ticks",
                   quarter_killer_msg_type_name( s_types[ i ] ), s->sent, s->received, s->failed, s->peak_length,
                   mq_avg_wait_ticks( s ) );
    }
    log_event( "SUMMARY", NULL, "scenario=%s created=%u received=%u", s_case->name, s_total, s_received );
    log_event( "RETRY_SUM", NULL, "initial_full=%u pending=%u attempts=%u recovered=%u exhausted=%u overflow=%u",
               s_first_try_full, r.pending, r.attempts, r.recovered, r.exhausted, r.overflow );

    ok = check( "Every message accounted for", r.pending == 0U && s_total == s_received + r.exhausted + r.overflow &&
                                                   s_first_try_full == r.accepted + r.overflow );
    ok &= check( "Queue counts consistent", inserted == s_received && received == s_received &&
                                                failed == s_first_try_full + r.attempts - r.recovered );
    ok &= check( "Original ID, sequence, timestamp and ciphertext preserved; no duplicate RX", s_bad_identity == 0U );
    ok &= check( "Decrypted payload matches original", s_bad_payload == 0U );
    ok &= check( "Emergency Sender priority highest among Senders",
                 s_actual_prio[ 0 ] > s_actual_prio[ 1 ] && s_actual_prio[ 0 ] > s_actual_prio[ 2 ] );
    ok &= check( "Retry results match the scenario", r.recovered == s_case->recover && r.exhausted == s_case->exhaust &&
                                                         r.overflow == s_case->overflow &&
                                                         s_rx_retries == r.recovered && s_bad_retry == 0U &&
                                                         s_rx_emergency_retries == s_case->emergency_recover &&
                                                         r.attempts == r.recovered + r.exhausted * RETRY_LIMIT );
    if( s_case->mode == DEMO_OVERLOAD )
    {
        ok &= check( "Emergency loss is zero", s_rx_emergency == s_case->calls[ QUARTER_KILLER_MSG_EMERGENCY ] );
    }
    if( s_case->mode == DEMO_FIFO )
    {
        ok &= check( "FIFO: arrival order kept across types; same-type order kept",
                     s_bad_order == 0U && s_first_try_full == 0U && r.attempts == 0U );
        ok &= check( "FIFO: Emergency NOT served first (differs from priority mode)", s_fifo_inversions > 0U );
        ok &= check( "FIFO: all types report the shared 32-slot capacity",
                     q.mode == MQ_MODE_SINGLE_FIFO && q.type[ 0 ].capacity == 32U && q.type[ 2 ].capacity == 32U );
    }
    if( s_case->mode == DEMO_NORMAL )
    {
        ok &= check( "Dequeue order Emergency > System > Normal; FIFO within each type",
                     s_bad_order == 0U && s_first_try_full == 0U && r.attempts == 0U );
    }
    ok &= check( "No log lines lost", log_dropped() == 0U );
    s_result = ok ? EXIT_SUCCESS : EXIT_FAILURE;
    log_finish( ok ? "RESULT: PASS" : "RESULT: FAIL" );
    vTaskDelete( NULL );
}

static void run_retry( void * arg )
{
    if( drain_before_retry() )
    {
        xSemaphoreTake( s_allow_retry, portMAX_DELAY );
    }
    retry_task( arg );
}

void vAssertCalled( const char * file, unsigned long line )
{
    fprintf( stderr, "ASSERT failed: %s:%lu\n", file, line );
    abort();
}

int main( int argc, char ** argv )
{
    unsigned i;
    if( argc > 2 )
    {
        fprintf( stderr, "Usage: %s [normal|fifo|recovery|overload|late_emergency]\n", argv[ 0 ] );
        return EXIT_FAILURE;
    }
    for( i = 0; i < sizeof( s_scenarios ) / sizeof( s_scenarios[ 0 ] ); i++ )
    {
        if( argc == 1 || strcmp( argv[ 1 ], s_scenarios[ i ].name ) == 0 )
        {
            s_case = &s_scenarios[ i ];
            break;
        }
    }
    if( s_case == NULL )
    {
        fprintf( stderr, "Unknown scenario: %s\n", argv[ 1 ] );
        return EXIT_FAILURE;
    }
    s_receiver_done = xSemaphoreCreateBinary();
    s_all_sent = xSemaphoreCreateBinary();
    s_normal_sent = xSemaphoreCreateBinary();
    s_allow_retry = xSemaphoreCreateBinary();
    if( s_receiver_done == NULL || s_all_sent == NULL || s_normal_sent == NULL || s_allow_retry == NULL ||
        mq_init( s_case->queue_mode ) != MQ_OK || !log_init() || mq_set_full_callback( retry_on_full ) != MQ_OK )
    {
        fprintf( stderr, "Initialisation failed\n" );
        return EXIT_FAILURE;
    }
    for( i = 0; i < QUARTER_KILLER_MSG_TYPE_COUNT; i++ )
    {
        s_total += s_case->calls[ i ];
        if( xTaskCreate( sender_task, s_names[ i ], configMINIMAL_STACK_SIZE, &s_types[ i ],
                         i == QUARTER_KILLER_MSG_EMERGENCY ? PRIO_EMERGENCY : PRIO_SENDER, NULL ) != pdPASS )
        {
            fprintf( stderr, "Failed to start Sender\n" );
            return EXIT_FAILURE;
        }
    }

    log_event( "START", NULL, "쿼터킬러 | %s | %u messages | simulated telemetry", s_case->name, s_total );
    if( xTaskCreate( receiver_task, "RECEIVER", configMINIMAL_STACK_SIZE, NULL, PRIO_RECEIVER, NULL ) != pdPASS ||
        xTaskCreate( run_retry, "RETRY", configMINIMAL_STACK_SIZE, NULL, PRIO_RETRY, NULL ) != pdPASS ||
        xTaskCreate( logger_task, "LOGGER", configMINIMAL_STACK_SIZE, NULL, PRIO_LOGGER, NULL ) != pdPASS ||
        xTaskCreate( checker_task, "CHECKER", configMINIMAL_STACK_SIZE, NULL, PRIO_CHECKER, NULL ) != pdPASS )
    {
        fprintf( stderr, "Failed to start a task\n" );
        return EXIT_FAILURE;
    }
    vTaskStartScheduler();
    return s_result;
}
