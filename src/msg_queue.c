/*
 * 메시지를 유형별 큐에 넣고 긴급 → 시스템 → 일반 순서로 확인해요. s_msg_count가 모든 큐의 대기 메시지
 * 수를 세기 때문에 수신 태스크는 빈 큐를 계속 확인하지 않아도 돼요. 큐 검사 순서와 태스크 우선순위는 별개예요.
 */

#include "msg_queue.h"

#include <string.h>

#include "queue.h"
#include "semphr.h"
#include "task.h"

#define PRIORITY_QUEUE_COUNT QUARTER_KILLER_MSG_TYPE_COUNT /* 우선순위 모드의 큐 개수예요. */
#define TOTAL_CAPACITY       ( MQ_LEN_EMERGENCY + MQ_LEN_SYSTEM + MQ_LEN_NORMAL )

/* 유형 번호를 큐 길이 배열의 인덱스로 써요. */
static const uint32_t s_queue_length[ PRIORITY_QUEUE_COUNT ] = { MQ_LEN_EMERGENCY, MQ_LEN_SYSTEM, MQ_LEN_NORMAL };

/* 다른 파일에서는 mq_* 함수로만 접근해요. */
static int s_initialized; /* mq_init()이 성공하면 1이에요. */
static mq_mode_t s_mode;
static UBaseType_t s_queue_count; /* 실제로 만든 큐 개수이고 우선순위 모드는 3개, FIFO는 1개예요. */
static QueueHandle_t s_queues[ PRIORITY_QUEUE_COUNT ];
static SemaphoreHandle_t s_msg_count;

/* 여러 태스크가 공유하므로 임계 구역 안에서 읽고 써요. */
static mq_type_status_t s_stats[ QUARTER_KILLER_MSG_TYPE_COUNT ];
static uint32_t s_peak[ PRIORITY_QUEUE_COUNT ]; /* 각 큐에 가장 많이 쌓였을 때의 개수예요. */
static uint32_t s_next_id;
static uint32_t s_next_seq[ QUARTER_KILLER_MSG_TYPE_COUNT ];
static mq_full_callback_t s_full_callback;

/* 단일 FIFO에서는 유형과 관계없이 0번 큐를 써요. */
static UBaseType_t queue_index( quarter_killer_msg_type_t type )
{
    return ( s_mode == MQ_MODE_SINGLE_FIFO ) ? 0U : ( UBaseType_t )type;
}

/* enum에도 범위 밖 정수가 들어올 수 있어서 먼저 확인해요. */
static int is_valid_type( quarter_killer_msg_type_t type )
{
    return ( ( int )type >= 0 ) && ( ( int )type < ( int )QUARTER_KILLER_MSG_TYPE_COUNT );
}

mq_result_t mq_init( mq_mode_t mode )
{
    UBaseType_t i;

    if( ( mode != MQ_MODE_PRIORITY ) && ( mode != MQ_MODE_SINGLE_FIFO ) )
    {
        return MQ_ERR_PARAM;
    }

    if( s_initialized )
    {
        return MQ_ERR_NOT_INIT;
    }

    s_mode = mode;
    s_queue_count = ( mode == MQ_MODE_SINGLE_FIFO ) ? 1U : PRIORITY_QUEUE_COUNT;

    memset( s_queues, 0, sizeof( s_queues ) );
    memset( s_stats, 0, sizeof( s_stats ) );
    memset( s_peak, 0, sizeof( s_peak ) );
    memset( s_next_seq, 0, sizeof( s_next_seq ) );
    s_next_id = 1U;
    s_full_callback = NULL;

    for( i = 0; i < s_queue_count; i++ )
    {
        uint32_t length = ( mode == MQ_MODE_SINGLE_FIFO ) ? TOTAL_CAPACITY : s_queue_length[ i ];

        s_queues[ i ] = xQueueCreate( length, sizeof( quarter_killer_msg_t ) );

        if( s_queues[ i ] == NULL )
        {
            break;
        }
    }

    /* 최대치는 전체 큐 용량이고, 초기 대기 건수는 0이에요. */
    s_msg_count = ( i == s_queue_count ) ? xSemaphoreCreateCounting( TOTAL_CAPACITY, 0 ) : NULL;

    if( s_msg_count == NULL )
    {
        /* 일부만 만들었어도 이미 만든 큐는 정리해요. */
        for( i = 0; i < s_queue_count; i++ )
        {
            if( s_queues[ i ] != NULL )
            {
                vQueueDelete( s_queues[ i ] );
                s_queues[ i ] = NULL;
            }
        }

        return MQ_ERR_NO_MEMORY;
    }

    s_initialized = 1;

    return MQ_OK;
}

void mq_deinit( void )
{
    UBaseType_t i;

    if( !s_initialized )
    {
        return;
    }

    s_initialized = 0;

    for( i = 0; i < s_queue_count; i++ )
    {
        vQueueDelete( s_queues[ i ] );
        s_queues[ i ] = NULL;
    }

    vSemaphoreDelete( s_msg_count );
    s_msg_count = NULL;
}

mq_result_t mq_msg_init( quarter_killer_msg_t * msg, quarter_killer_msg_type_t type, const void * payload,
                         uint16_t len )
{
    if( !s_initialized )
    {
        return MQ_ERR_NOT_INIT;
    }

    if( ( msg == NULL ) || !is_valid_type( type ) || ( len > ORBIT_PAYLOAD_MAX ) ||
        ( ( payload == NULL ) && ( len > 0U ) ) )
    {
        return MQ_ERR_PARAM;
    }

    memset( msg, 0, sizeof( *msg ) );
    msg->type = type;
    msg->priority = quarter_killer_msg_priority_of( type );
    msg->timestamp = xTaskGetTickCount();
    msg->payload_len = len;

    if( len > 0U )
    {
        memcpy( msg->payload, payload, len );
    }

    /* 송신 태스크들이 번호를 공유해서 임계 구역에서 번호를 붙여요. */
    taskENTER_CRITICAL();
    {
        msg->id = s_next_id++;
        msg->seq = ++s_next_seq[ type ];
    }
    taskEXIT_CRITICAL();

    return MQ_OK;
}

mq_result_t mq_send( const quarter_killer_msg_t * msg, TickType_t timeout )
{
    quarter_killer_msg_t copy;
    UBaseType_t index;
    mq_full_callback_t callback;

    if( !s_initialized )
    {
        return MQ_ERR_NOT_INIT;
    }

    if( ( msg == NULL ) || !is_valid_type( msg->type ) || ( msg->payload_len > ORBIT_PAYLOAD_MAX ) )
    {
        return MQ_ERR_PARAM;
    }

    /*
     * 원본은 const라서 복사본만 바꿔요. mq_send()를 부른 시점부터 재므로 빈자리를 기다린 시간도 포함돼요.
     *
     *
     */
    copy = *msg;
    copy.priority = quarter_killer_msg_priority_of( msg->type );
    copy.enqueue_tick = xTaskGetTickCount();
    index = queue_index( msg->type );

    if( xQueueSend( s_queues[ index ], &copy, timeout ) == pdPASS )
    {
        taskENTER_CRITICAL();
        {
            uint32_t length = ( uint32_t )uxQueueMessagesWaiting( s_queues[ index ] );

            s_stats[ msg->type ].sent++;

            if( length > s_peak[ index ] )
            {
                s_peak[ index ] = length;
            }
        }
        taskEXIT_CRITICAL();

        /* 큐에 넣고 나서 세마포어를 올려요. */
        ( void )xSemaphoreGive( s_msg_count );

        return MQ_OK;
    }

    taskENTER_CRITICAL();
    {
        s_stats[ msg->type ].failed++;
        callback = s_full_callback;
    }
    taskEXIT_CRITICAL();

    /* 콜백에서 큐 API를 쓸 수 있도록 임계 구역 밖에서 호출해요. */
    if( callback != NULL )
    {
        callback( &copy );
    }

    return MQ_ERR_FULL;
}

mq_result_t mq_receive( quarter_killer_msg_t * msg, TickType_t timeout )
{
    UBaseType_t index;
    uint32_t waited;

    if( !s_initialized )
    {
        return MQ_ERR_NOT_INIT;
    }

    if( msg == NULL )
    {
        return MQ_ERR_PARAM;
    }

    /* 메시지가 하나라도 생길 때까지 대기해요. */
    if( xSemaphoreTake( s_msg_count, timeout ) != pdTRUE )
    {
        return MQ_ERR_EMPTY;
    }

    /*
     * 항상 0번 긴급 큐부터 봐요. 지금 보는 큐가 비었으면 기다리지 않고 다음 큐로 넘어가요.
     *
     *
     */
    for( index = 0; index < s_queue_count; index++ )
    {
        if( xQueueReceive( s_queues[ index ], msg, 0 ) == pdPASS )
        {
            break;
        }
    }

    /* 큐에 넣은 뒤 신호를 주므로 세마포어를 하나 가져왔다면 꺼낼 메시지가 있어요. */
    configASSERT( index < s_queue_count );

    waited = ( uint32_t )( xTaskGetTickCount() - msg->enqueue_tick );

    taskENTER_CRITICAL();
    {
        mq_type_status_t * stat = &s_stats[ msg->type ];

        stat->received++;
        stat->total_wait_ticks += waited;

        if( waited > stat->max_wait_ticks )
        {
            stat->max_wait_ticks = waited;
        }
    }
    taskEXIT_CRITICAL();

    return MQ_OK;
}

mq_result_t mq_try_receive_type( quarter_killer_msg_t * msg, quarter_killer_msg_type_t type, TickType_t timeout )
{
    UBaseType_t index;
    uint32_t waited;
    BaseType_t got;

    if( !s_initialized )
    {
        return MQ_ERR_NOT_INIT;
    }

    if( ( msg == NULL ) || !is_valid_type( type ) )
    {
        return MQ_ERR_PARAM;
    }

    /*
     * 먼저 세마포어를 가져와서 mq_receive()와 같은 순서로 움직여요. 그러면 다른 수신 태스크가
     * 이미 세마포어를 가져간 메시지를 여기서 가로채는 일이 없어요.
     */
    if( xSemaphoreTake( s_msg_count, timeout ) != pdTRUE )
    {
        return MQ_ERR_EMPTY;
    }

    index = queue_index( type );

    if( s_mode == MQ_MODE_SINGLE_FIFO )
    {
        /* 단일 FIFO는 맨 앞 메시지가 해당 유형일 때만 꺼내고, 아니면 순서를 지키려고 그대로 둬요. */
        quarter_killer_msg_t head;

        taskENTER_CRITICAL();
        {
            got = xQueuePeek( s_queues[ index ], &head, 0 );

            if( ( got == pdPASS ) && ( head.type == type ) )
            {
                got = xQueueReceive( s_queues[ index ], msg, 0 );
            }
            else
            {
                got = pdFAIL;
            }
        }
        taskEXIT_CRITICAL();
    }
    else
    {
        got = xQueueReceive( s_queues[ index ], msg, 0 );
    }

    if( got != pdPASS )
    {
        /* 꺼내지 못했으니 가져온 신호를 돌려놔서 대기 건수를 그대로 유지해요. */
        ( void )xSemaphoreGive( s_msg_count );
        return MQ_ERR_EMPTY;
    }

    waited = ( uint32_t )( xTaskGetTickCount() - msg->enqueue_tick );

    taskENTER_CRITICAL();
    {
        mq_type_status_t * stat = &s_stats[ msg->type ];

        stat->received++;
        stat->total_wait_ticks += waited;

        if( waited > stat->max_wait_ticks )
        {
            stat->max_wait_ticks = waited;
        }
    }
    taskEXIT_CRITICAL();

    return MQ_OK;
}

mq_result_t mq_get_status( mq_status_t * status )
{
    int type;

    if( !s_initialized )
    {
        return MQ_ERR_NOT_INIT;
    }

    if( status == NULL )
    {
        return MQ_ERR_PARAM;
    }

    status->mode = s_mode;

    /* 송신·수신 통계가 서로 다른 시점의 값이 되지 않도록 한 번에 복사해요. */
    taskENTER_CRITICAL();
    {
        for( type = 0; type < ( int )QUARTER_KILLER_MSG_TYPE_COUNT; type++ )
        {
            UBaseType_t index = queue_index( ( quarter_killer_msg_type_t )type );

            status->type[ type ] = s_stats[ type ];
            status->type[ type ].length = ( uint32_t )uxQueueMessagesWaiting( s_queues[ index ] );
            status->type[ type ].capacity = ( s_mode == MQ_MODE_SINGLE_FIFO ) ? TOTAL_CAPACITY : s_queue_length[ type ];
            status->type[ type ].peak_length = s_peak[ index ];
        }
    }
    taskEXIT_CRITICAL();

    return MQ_OK;
}

mq_result_t mq_set_full_callback( mq_full_callback_t callback )
{
    if( !s_initialized )
    {
        return MQ_ERR_NOT_INIT;
    }

    taskENTER_CRITICAL();
    {
        s_full_callback = callback;
    }
    taskEXIT_CRITICAL();

    return MQ_OK;
}
