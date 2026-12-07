/*
 * 메시지 큐 모듈을 쓰는 헤더예요. 초기화한 뒤 콜백을 등록하고, 송신은 mq_send(), 수신은
 * mq_receive()를 써요. 초기화·해제는 큐를 쓰는 다른 태스크가 없을 때 하고 ISR에서는 쓰지 않아요.
 */
#ifndef MSG_QUEUE_H
#define MSG_QUEUE_H

#include <stdint.h>

#include "FreeRTOS.h"
#include "quarter_killer_msg.h"

/*
 * 종류별 큐 길이예요. 비교용 단일 FIFO도 합계 32칸이라 저장 공간은 같고 꺼내는 순서만 달라요.
 */
#define MQ_LEN_EMERGENCY 8
#define MQ_LEN_SYSTEM    8
#define MQ_LEN_NORMAL    16

/* 큐 동작 모드예요. */
typedef enum
{
    MQ_MODE_PRIORITY = 0, /* 유형별 큐 3개이고, 긴급 → 시스템 → 일반 순으로 확인해요. */
    MQ_MODE_SINGLE_FIFO   /* 하나의 큐를 공유하고 도착 순서대로 꺼내요. */
} mq_mode_t;

/* 큐 함수의 반환값이에요. */
typedef enum
{
    MQ_OK = 0,        /* 성공이에요. */
    MQ_ERR_PARAM,     /* 널 포인터, 길이 초과, 잘못된 유형·모드 등 인자가 잘못된 경우예요. */
    MQ_ERR_NOT_INIT,  /* 초기화 전이거나 이미 초기화된 상태예요. */
    MQ_ERR_NO_MEMORY, /* 큐를 만들 메모리가 부족한 경우예요. */
    MQ_ERR_FULL,      /* 정해진 시간 안에 빈자리가 생기지 않은 경우예요. */
    MQ_ERR_EMPTY      /* 정해진 시간 안에 꺼낼 메시지가 없었어요. */
} mq_result_t;

/*
 * 큐가 꽉 차면 mq_send()를 부른 태스크에서 실행해요. msg는 콜백 안에서만 유효하니 보관하려면 복사하고
 * 여기서는 대기하지 않아요.
 */
typedef void ( *mq_full_callback_t )( const quarter_killer_msg_t * msg );

/* 한 메시지 유형의 통계예요. */
typedef struct
{
    uint32_t sent;             /* 큐에 넣은 횟수이고 성공한 재전송도 포함해요. */
    uint32_t received;         /* 큐에서 꺼낸 개수예요. */
    uint32_t failed;           /* 큐가 꽉 차서 넣지 못한 시도 횟수예요. */
    uint32_t length;           /* 현재 대기 중인 개수예요. (*) */
    uint32_t capacity;         /* 큐의 전체 칸 수예요. (*) */
    uint32_t peak_length;      /* 가장 많이 쌓였을 때의 개수예요. (*) */
    uint64_t total_wait_ticks; /* 대기 시간을 틱으로 더한 값이에요. */
    uint32_t max_wait_ticks;   /* 가장 오래 기다린 시간이에요. */
} mq_type_status_t;
/* (*) 단일 FIFO에서는 세 유형 모두 같은 큐의 값이에요. */

/* mq_get_status()가 채우는 상태예요. */
typedef struct
{
    mq_mode_t mode;
    mq_type_status_t type[ QUARTER_KILLER_MSG_TYPE_COUNT ];
} mq_status_t;

/*
 * 큐와 세마포어를 만들고 통계·콜백을 초기화해요. mode는 큐 모드이고 메모리 부족이나 중복 초기화는 오류예요.
 */
mq_result_t mq_init( mq_mode_t mode );

/*
 * 큐와 세마포어를 해제해요. 큐를 쓰는 태스크가 모두 끝난 뒤에 호출해요.
 */
void mq_deinit( void );

/*
 * ID, 순번, 생성 시각, 우선순위를 채워요. payload는 복사하고, len이 0이면 NULL이어도 돼요.
 */
mq_result_t mq_msg_init( quarter_killer_msg_t * msg, quarter_killer_msg_type_t type, const void * payload,
                         uint16_t len );

/*
 * 유형에 맞는 큐에 복사본을 넣어요. timeout은 빈자리를 기다릴 최대 틱이고 0이면 기다리지 않아요. 가득 찼으면
 * MQ_ERR_FULL이고 콜백이 있으면 호출해요.
 */
mq_result_t mq_send( const quarter_killer_msg_t * msg, TickType_t timeout );

/*
 * 대기 중인 유형 중 우선순위가 높은 것부터 꺼내요. 같은 큐는 FIFO이고, portMAX_DELAY면 메시지가 올
 * 때까지 기다려요.
 */
mq_result_t mq_receive( quarter_killer_msg_t * msg, TickType_t timeout );

/*
 * 지정한 유형의 큐에서만 꺼내고, 다른 유형 큐는 그대로 둬요. timeout이 0이면 당장 없을 때
 * MQ_ERR_EMPTY예요.
 */
mq_result_t mq_try_receive_type( quarter_killer_msg_t * msg, quarter_killer_msg_type_t type, TickType_t timeout );

/*
 * 현재 큐 상태와 통계를 복사해요. 인자가 잘못됐거나 초기화 전이면 오류예요.
 */
mq_result_t mq_get_status( mq_status_t * status );

/*
 * 전송 실패 콜백을 등록해요. 초기화가 콜백을 지우므로 mq_init() 뒤에 호출하고, NULL이면 등록을 해제해요.
 */
mq_result_t mq_set_full_callback( mq_full_callback_t callback );

/* 평균 대기 시간이고 단위는 틱이에요. 아직 받은 메시지가 없으면 0이에요. */
static inline double mq_avg_wait_ticks( const mq_type_status_t * status )
{
    return ( status->received == 0U ) ? 0.0 : ( double )status->total_wait_ticks / ( double )status->received;
}

#endif /* MSG_QUEUE_H */
