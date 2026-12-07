#ifndef QUARTER_KILLER_RETRY_H
#define QUARTER_KILLER_RETRY_H

#include "quarter_killer_msg.h"

#define RETRY_LIMIT              3U
#define RETRY_SLOTS              16U
#define RETRY_EMERGENCY_RESERVED 2U

typedef struct
{
    uint32_t accepted, attempts, recovered, exhausted, overflow, pending;
} retry_stats_t;

void retry_on_full( const quarter_killer_msg_t * msg );
void retry_task( void * param );
retry_stats_t retry_stats( void );

#endif
