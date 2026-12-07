#include <stdbool.h>
#include <stdlib.h>
#include "FreeRTOS.h"
#include "task.h"
#include "msg_queue.h"
#include "quarter_killer_retry.h"
#include "quarter_killer_log.h"

typedef struct
{
    bool used;
    TimeOut_t started;
    TickType_t remaining;
    quarter_killer_msg_t message;
} pending_t;

static pending_t s_slots[ RETRY_SLOTS ];
static retry_stats_t s_stats;
static const TickType_t s_backoff[ RETRY_LIMIT ] = { 10U, 20U, 40U };

/* 첫 전송이 실패했을 때만 새 자리를 써요. 재시도에 실패하면 기존 자리를 그대로 써요.
 */
void retry_on_full( const quarter_killer_msg_t * msg )
{
    unsigned i;
    /* 긴급 메시지는 전용 칸부터 보고, 다 찼으면 공용 칸을 봐요. */
    const unsigned shared = RETRY_SLOTS - RETRY_EMERGENCY_RESERVED;
    const bool emergency = msg->type == QUARTER_KILLER_MSG_EMERGENCY;
    const unsigned limit = emergency ? RETRY_SLOTS : shared;
    if( msg->retry_count != 0U )
    {
        return;
    }
    taskENTER_CRITICAL();
    for( i = 0; i < limit; i++ )
    {
        unsigned index = emergency ? ( i + shared ) % RETRY_SLOTS : i;
        pending_t * slot = &s_slots[ index ];
        if( !slot->used )
        {
            slot->message = *msg;
            slot->remaining = s_backoff[ 0 ];
            vTaskSetTimeOutState( &slot->started );
            slot->used = true;
            s_stats.accepted++;
            s_stats.pending++;
            break;
        }
    }
    if( i == limit )
    {
        s_stats.overflow++;
    }
    taskEXIT_CRITICAL();
    if( i == limit )
    {
        log_event( "OVERFLOW", msg, "No retry slot available for this message type" );
    }
}

retry_stats_t retry_stats( void )
{
    retry_stats_t value;
    taskENTER_CRITICAL();
    value = s_stats;
    taskEXIT_CRITICAL();
    return value;
}

void retry_task( void * param )
{
    ( void )param;
    for( ;; )
    {
        pending_t * next = NULL;
        quarter_killer_msg_t msg;
        unsigned i;
        taskENTER_CRITICAL();
        for( i = 0; i < RETRY_SLOTS; i++ )
        {
            pending_t * item = &s_slots[ i ];
            if( !item->used || ( xTaskCheckForTimeOut( &item->started, &item->remaining ) != pdTRUE ) )
            {
                continue;
            }
            if( next == NULL || item->message.type < next->message.type ||
                ( item->message.type == next->message.type && item->message.seq < next->message.seq ) )
            {
                next = item;
            }
        }
        if( next != NULL )
        {
            msg = next->message;
            msg.retry_count++;
            s_stats.attempts++;
        }
        taskEXIT_CRITICAL();

        if( next == NULL )
        {
            vTaskDelay( 1U );
        }
        else
        {
            mq_result_t result = mq_send( &msg, 0U );
            if( result != MQ_OK && result != MQ_ERR_FULL )
            {
                abort();
            }
            taskENTER_CRITICAL();
            if( result == MQ_OK || msg.retry_count == RETRY_LIMIT )
            {
                next->used = false;
                s_stats.pending--;
                if( result == MQ_OK )
                {
                    s_stats.recovered++;
                }
                else
                {
                    s_stats.exhausted++;
                }
            }
            else
            {
                next->message = msg;
                next->remaining = s_backoff[ msg.retry_count ];
                vTaskSetTimeOutState( &next->started );
            }
            taskEXIT_CRITICAL();
            log_event( result == MQ_OK ? "RETRY_OK" : ( msg.retry_count == RETRY_LIMIT ? "EXHAUSTED" : "RETRY_FULL" ),
                       &msg, "seq=%u attempt=%u", ( unsigned )msg.seq, ( unsigned )msg.retry_count );
        }
    }
}
