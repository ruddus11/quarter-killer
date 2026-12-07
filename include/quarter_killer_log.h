// Shushant의 Logger 설계를 송신 태스크가 로그를 기다리지 않는 방식으로 연결했어요. 출력은 Logger만 해요.
#ifndef QUARTER_KILLER_LOG_H
#define QUARTER_KILLER_LOG_H

#include <stdbool.h>
#include <stdint.h>

#include "quarter_killer_msg.h"

/* 스케줄러를 시작하기 전에 로그 큐를 만들어요. */
bool log_init( void );

/*
 * 어느 태스크든 이벤트를 남길 수 있어요. 큐가 꽉 찼으면 기다리지 않고 누락 건수만 올리고, msg가 NULL이면
 * 특정 메시지와 무관한 기록이에요.
 */
void log_event( const char * event, const quarter_killer_msg_t * msg, const char * format, ... )
    __attribute__( ( format( printf, 3, 4 ) ) );

/* 큐에 넣지 못한 로그 개수예요. */
uint32_t log_dropped( void );

/* 마지막 줄은 기다려서 넣어요. Logger가 그 줄을 출력하고 스케줄러를 종료해요. */
void log_finish( const char * text );

/* Logger 태스크 본체이고 우선순위는 가장 낮아요. */
void logger_task( void * param );

#endif /* QUARTER_KILLER_LOG_H */
