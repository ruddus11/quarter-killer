/*
 * 모듈들이 공유하는 메시지 형식이에요. mq_msg_init()이 ID·순번·생성 틱·payload를 채우고,
 * mq_send()는 큐에 넣을 복사본의 우선순위와 enqueue_tick을 기록해요. Retry는 시도 횟수를,
 * XOR은 payload와 encrypted를 바꿔요.
 */
#ifndef QUARTER_KILLER_MSG_H
#define QUARTER_KILLER_MSG_H

#include <stdint.h>

#include "FreeRTOS.h"

/* payload 최대 크기이고 단위는 바이트예요. */
#define ORBIT_PAYLOAD_MAX 64

/*
 * 큐 배열의 인덱스로도 쓰기 때문에 0부터 빈 번호 없이 이어져야 해요. 유형을 추가하면 큐 길이와
 * quarter_killer_msg_type_name()도 바꿔요.
 */
typedef enum
{
    QUARTER_KILLER_MSG_EMERGENCY = 0, /* 긴급 메시지예요. 먼저 꺼내요. */
    QUARTER_KILLER_MSG_SYSTEM,        /* 시스템 상태나 heartbeat 메시지예요. */
    QUARTER_KILLER_MSG_NORMAL,        /* 일반 텔레메트리예요. */
    QUARTER_KILLER_MSG_TYPE_COUNT     /* 유형의 개수이고 메시지 유형으로 쓰진 않아요. */
} quarter_killer_msg_type_t;

/*
 * 메시지 우선순위는 숫자가 작을수록 높고, FreeRTOS 태스크 우선순위는 반대로 숫자가 클수록 높아요.
 */
typedef enum
{
    ORBIT_PRIO_HIGHEST = 0, /* 긴급이에요. */
    ORBIT_PRIO_MEDIUM = 1,  /* 시스템이에요. */
    ORBIT_PRIO_LOWEST = 2   /* 일반이에요. */
} quarter_killer_msg_prio_t;

/* 공용 메시지 구조체예요. */
typedef struct
{
    quarter_killer_msg_type_t type;       /* 들어갈 큐를 정하는 유형이에요. */
    quarter_killer_msg_prio_t priority;   /* 유형에서 정하는 우선순위예요. */
    uint32_t id;                          /* 전체 메시지에서 고유한 ID예요. */
    uint32_t seq;                         /* 같은 유형끼리 순서를 확인하는 번호예요. */
    TickType_t timestamp;                 /* 처음 만든 시각이고 재전송해도 유지해요. */
    TickType_t enqueue_tick;              /* 마지막 mq_send()를 부른 시각이에요. */
    uint8_t retry_count;                  /* 재전송한 횟수이고 첫 전송이면 0이에요. */
    uint8_t encrypted;                    /* 암호문이면 1이고 평문이면 0이에요. */
    uint16_t payload_len;                 /* 실제로 담긴 데이터의 바이트 수예요. */
    uint8_t payload[ ORBIT_PAYLOAD_MAX ]; /* XOR 결과에 0x00이 나올 수 있어서 문자열처럼 읽지 않아요. */
} quarter_killer_msg_t;

/* 유형을 우선순위로 바꿔요. 모르는 유형은 가장 낮게 봐요. */
static inline quarter_killer_msg_prio_t quarter_killer_msg_priority_of( quarter_killer_msg_type_t type )
{
    switch( type )
    {
        case QUARTER_KILLER_MSG_EMERGENCY:
            return ORBIT_PRIO_HIGHEST;
        case QUARTER_KILLER_MSG_SYSTEM:
            return ORBIT_PRIO_MEDIUM;
        default:
            return ORBIT_PRIO_LOWEST;
    }
}

/* 로그에 찍을 유형 이름이에요. */
static inline const char * quarter_killer_msg_type_name( quarter_killer_msg_type_t type )
{
    switch( type )
    {
        case QUARTER_KILLER_MSG_EMERGENCY:
            return "EMERGENCY";
        case QUARTER_KILLER_MSG_SYSTEM:
            return "SYSTEM";
        case QUARTER_KILLER_MSG_NORMAL:
            return "NORMAL";
        default:
            return "UNKNOWN";
    }
}

#endif /* QUARTER_KILLER_MSG_H */
