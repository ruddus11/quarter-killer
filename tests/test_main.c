/*
 * Unit, FIFO-mode and concurrency tests for the message queue and XOR modules.
 * The tests run inside the FreeRTOS POSIX scheduler because the queue needs it.
 * Exit code is 0 only when every check passes.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "msg_queue.h"
#include "quarter_killer_xor.h"

#define TOTAL_CAP    ( MQ_LEN_EMERGENCY + MQ_LEN_SYSTEM + MQ_LEN_NORMAL )
#define PRODUCERS    3U
#define CONSUMERS    2U
#define PER_PRODUCER 400U
#define STRESS_TOTAL ( PRODUCERS * PER_PRODUCER )

static unsigned s_checks;
static unsigned s_failed;
static int s_exit = EXIT_FAILURE;

static void check( bool ok, const char * name )
{
    s_checks++;

    if( !ok )
    {
        s_failed++;
    }

    printf( "  [%s] %s\n", ok ? "PASS" : "FAIL", name );
    fflush( stdout );
}

void vAssertCalled( const char * file, unsigned long line )
{
    fprintf( stderr, "ASSERT failed: %s:%lu\n", file, line );
    abort();
}

static void make_msg( quarter_killer_msg_t * m, quarter_killer_msg_type_t t )
{
    const char text[] = "unit";

    if( mq_msg_init( m, t, text, ( uint16_t )strlen( text ) ) != MQ_OK )
    {
        abort();
    }
}

static void init_or_die( mq_mode_t mode )
{
    if( mq_init( mode ) != MQ_OK )
    {
        abort();
    }
}

/* ------------------------------------------------------------------ XOR */

static void test_xor( void )
{
    quarter_killer_msg_t m;
    quarter_killer_msg_t ref;
    unsigned v;
    bool all_ok = true;
    bool differs = true;
    uint8_t buf[ ORBIT_PAYLOAD_MAX ];

    printf( "XOR module\n" );

    memset( &m, 0, sizeof( m ) );
    memcpy( m.payload, "Hello", 5 );
    m.payload_len = 5;
    ref = m;

    quarter_killer_xor_encrypt( &m );
    check( m.encrypted == 1U, "encrypt sets the encrypted flag" );
    check( m.payload[ 0 ] == ( uint8_t )( 'H' ^ ORBIT_XOR_KEY ), "known answer: first byte == 'H' ^ key" );
    check( memcmp( m.payload, ref.payload, 5 ) != 0, "ciphertext differs from plaintext" );

    quarter_killer_xor_encrypt( &m );
    quarter_killer_xor_decrypt( &ref );
    check( memcmp( m.payload, "Hello", 5 ) != 0, "second encrypt is a no-op (no double XOR)" );
    check( ref.encrypted == 0U && memcmp( ref.payload, "Hello", 5 ) == 0, "decrypt of plaintext is a no-op" );

    quarter_killer_xor_decrypt( &m );
    check( m.encrypted == 0U && memcmp( m.payload, "Hello", 5 ) == 0, "encrypt then decrypt restores plaintext" );

    /* Every possible byte value, including 0x00 and the key itself, must round-trip. */
    memset( &m, 0, sizeof( m ) );

    for( v = 0; v < 256U; v++ )
    {
        buf[ v % ORBIT_PAYLOAD_MAX ] = ( uint8_t )v;

        if( ( v % ORBIT_PAYLOAD_MAX ) == ORBIT_PAYLOAD_MAX - 1U )
        {
            memcpy( m.payload, buf, ORBIT_PAYLOAD_MAX );
            m.payload_len = ORBIT_PAYLOAD_MAX;
            m.encrypted = 0U;
            quarter_killer_xor_encrypt( &m );
            quarter_killer_xor_decrypt( &m );
            all_ok = all_ok && ( memcmp( m.payload, buf, ORBIT_PAYLOAD_MAX ) == 0 );
        }
    }

    check( all_ok, "all 256 byte values round-trip (64-byte payloads)" );

    /* Only payload_len bytes may change; the rest of the buffer and header stay put. */
    memset( &m, 0xA5, sizeof( m ) );
    m.encrypted = 0U;
    m.payload_len = 3;
    m.type = QUARTER_KILLER_MSG_SYSTEM;
    m.id = 77;
    ref = m;
    quarter_killer_xor_encrypt( &m );
    check( memcmp( &m.payload[ 3 ], &ref.payload[ 3 ], ORBIT_PAYLOAD_MAX - 3U ) == 0,
           "bytes beyond payload_len untouched" );
    check( m.type == ref.type && m.id == ref.id, "header fields untouched" );

    /* Zero length payload. */
    memset( &m, 0, sizeof( m ) );
    quarter_killer_xor_encrypt( &m );
    check( m.encrypted == 1U && m.payload_len == 0U, "zero-length payload encrypts without touching data" );

    /* XOR with a fixed key is NOT secure: a known plaintext byte reveals the key. */
    memset( &m, 0, sizeof( m ) );
    m.payload[ 0 ] = 'A';
    m.payload_len = 1;
    quarter_killer_xor_encrypt( &m );
    check( ( uint8_t )( m.payload[ 0 ] ^ 'A' ) == ORBIT_XOR_KEY,
           "known-plaintext recovers the key (XOR is not secure)" );

    /* Equal plaintext bytes give equal ciphertext bytes: patterns leak. */
    memset( &m, 0, sizeof( m ) );
    memset( m.payload, 'Z', 8 );
    m.payload_len = 8;
    quarter_killer_xor_encrypt( &m );

    for( v = 1; v < 8U; v++ )
    {
        differs = differs && ( m.payload[ v ] == m.payload[ 0 ] );
    }

    check( differs, "repeated plaintext produces repeated ciphertext (pattern leak)" );

    /* Defensive behaviour: NULL and oversize length must not crash or write out of bounds. */
    quarter_killer_xor_encrypt( NULL );
    quarter_killer_xor_decrypt( NULL );
    check( true, "NULL message pointer is ignored" );

    memset( &m, 0x11, sizeof( m ) );
    m.encrypted = 0U;
    m.payload_len = ( uint16_t )( ORBIT_PAYLOAD_MAX + 100U );
    quarter_killer_xor_encrypt( &m );
    check( m.encrypted == 0U, "oversize payload_len is rejected, flag unchanged" );
}

/* ----------------------------------------------------- init / parameters */

static void test_state_and_params( void )
{
    quarter_killer_msg_t m;
    quarter_killer_msg_t out;
    mq_status_t st;

    memset( &m, 0, sizeof( m ) );
    printf( "Queue state and parameter validation\n" );

    check( mq_send( &m, 0 ) == MQ_ERR_NOT_INIT, "send before init -> NOT_INIT" );
    check( mq_receive( &out, 0 ) == MQ_ERR_NOT_INIT, "receive before init -> NOT_INIT" );
    check( mq_get_status( &st ) == MQ_ERR_NOT_INIT, "status before init -> NOT_INIT" );
    check( mq_set_full_callback( NULL ) == MQ_ERR_NOT_INIT, "set callback before init -> NOT_INIT" );
    check( mq_try_receive_type( &out, QUARTER_KILLER_MSG_NORMAL, 0 ) == MQ_ERR_NOT_INIT,
           "try_receive_type before init -> NOT_INIT" );

    check( mq_init( ( mq_mode_t )2 ) == MQ_ERR_PARAM, "invalid mode 2 -> PARAM" );
    check( mq_init( ( mq_mode_t )-1 ) == MQ_ERR_PARAM, "invalid mode -1 -> PARAM" );
    check( mq_init( ( mq_mode_t )99 ) == MQ_ERR_PARAM, "invalid mode 99 -> PARAM" );
    check( mq_send( &m, 0 ) == MQ_ERR_NOT_INIT, "invalid-mode init leaves queue uninitialised" );

    check( mq_init( MQ_MODE_PRIORITY ) == MQ_OK, "init PRIORITY -> OK" );
    check( mq_init( MQ_MODE_PRIORITY ) == MQ_ERR_NOT_INIT, "double init -> NOT_INIT" );
    check( mq_init( ( mq_mode_t )7 ) == MQ_ERR_PARAM, "invalid mode while running -> PARAM, state kept" );

    check( mq_get_status( &st ) == MQ_OK && st.mode == MQ_MODE_PRIORITY, "status reports PRIORITY mode" );
    check( st.type[ 0 ].capacity == MQ_LEN_EMERGENCY && st.type[ 1 ].capacity == MQ_LEN_SYSTEM &&
               st.type[ 2 ].capacity == MQ_LEN_NORMAL,
           "per-type capacities 8 / 8 / 16" );

    check( mq_msg_init( NULL, QUARTER_KILLER_MSG_NORMAL, NULL, 0 ) == MQ_ERR_PARAM, "msg_init NULL msg -> PARAM" );
    check( mq_msg_init( &m, QUARTER_KILLER_MSG_TYPE_COUNT, NULL, 0 ) == MQ_ERR_PARAM,
           "msg_init type == COUNT -> PARAM" );
    check( mq_msg_init( &m, ( quarter_killer_msg_type_t )-1, NULL, 0 ) == MQ_ERR_PARAM,
           "msg_init negative type -> PARAM" );
    check( mq_msg_init( &m, QUARTER_KILLER_MSG_NORMAL, NULL, 1 ) == MQ_ERR_PARAM,
           "msg_init NULL payload with len>0 -> PARAM" );
    check( mq_msg_init( &m, QUARTER_KILLER_MSG_NORMAL, "x", ORBIT_PAYLOAD_MAX + 1U ) == MQ_ERR_PARAM,
           "msg_init len > max -> PARAM" );
    check( mq_msg_init( &m, QUARTER_KILLER_MSG_NORMAL, NULL, 0 ) == MQ_OK && m.payload_len == 0U,
           "msg_init empty payload with NULL -> OK" );

    make_msg( &m, QUARTER_KILLER_MSG_SYSTEM );
    check( m.priority == ORBIT_PRIO_MEDIUM, "msg_init sets priority from type" );
    check( mq_send( NULL, 0 ) == MQ_ERR_PARAM, "send NULL -> PARAM" );
    m.payload_len = ORBIT_PAYLOAD_MAX + 1U;
    check( mq_send( &m, 0 ) == MQ_ERR_PARAM, "send oversize payload_len -> PARAM" );
    m.payload_len = 1;
    m.type = ( quarter_killer_msg_type_t )9;
    check( mq_send( &m, 0 ) == MQ_ERR_PARAM, "send invalid type -> PARAM" );
    check( mq_receive( NULL, 0 ) == MQ_ERR_PARAM, "receive NULL -> PARAM" );
    check( mq_get_status( NULL ) == MQ_ERR_PARAM, "status NULL -> PARAM" );
    check( mq_try_receive_type( &out, ( quarter_killer_msg_type_t )5, 0 ) == MQ_ERR_PARAM,
           "try_receive_type invalid type -> PARAM" );
    check( mq_try_receive_type( NULL, QUARTER_KILLER_MSG_NORMAL, 0 ) == MQ_ERR_PARAM,
           "try_receive_type NULL -> PARAM" );
    check( mq_receive( &out, 0 ) == MQ_ERR_EMPTY, "receive on empty queue, timeout 0 -> EMPTY" );

    mq_deinit();
    mq_deinit();
    check( mq_send( &m, 0 ) == MQ_ERR_NOT_INIT, "after deinit (and double deinit) -> NOT_INIT" );

    check( mq_init( MQ_MODE_SINGLE_FIFO ) == MQ_OK, "re-init after deinit with the other mode -> OK" );
    check( mq_get_status( &st ) == MQ_OK && st.mode == MQ_MODE_SINGLE_FIFO, "status reports SINGLE_FIFO mode" );
    mq_deinit();
}

/* ------------------------------------------------------- priority mode */

static unsigned s_cb_calls;
static quarter_killer_msg_type_t s_cb_last_type;

static void count_cb( const quarter_killer_msg_t * msg )
{
    s_cb_calls++;
    s_cb_last_type = msg->type;
}

static void test_priority_mode( void )
{
    quarter_killer_msg_t m;
    quarter_killer_msg_t out;
    mq_status_t st;
    unsigned i;
    unsigned last_seq[ 3 ] = { 0, 0, 0 };
    bool order_ok = true;
    bool fifo_ok = true;
    int last_type = 0;

    printf( "PRIORITY mode\n" );
    init_or_die( MQ_MODE_PRIORITY );

    /* Send N, S, E, N, S, E, N so arrival order is the opposite of priority order. */
    {
        const quarter_killer_msg_type_t seq[] = { QUARTER_KILLER_MSG_NORMAL,    QUARTER_KILLER_MSG_SYSTEM,
                                                  QUARTER_KILLER_MSG_EMERGENCY, QUARTER_KILLER_MSG_NORMAL,
                                                  QUARTER_KILLER_MSG_SYSTEM,    QUARTER_KILLER_MSG_EMERGENCY,
                                                  QUARTER_KILLER_MSG_NORMAL };

        for( i = 0; i < sizeof( seq ) / sizeof( seq[ 0 ] ); i++ )
        {
            make_msg( &m, seq[ i ] );
            check( mq_send( &m, 0 ) == MQ_OK, "send mixed-order message" );
        }
    }

    for( i = 0; i < 7U; i++ )
    {
        if( mq_receive( &out, 0 ) != MQ_OK )
        {
            order_ok = false;
            break;
        }

        if( ( int )out.type < last_type )
        {
            order_ok = false;
        }

        if( out.seq <= last_seq[ out.type ] )
        {
            fifo_ok = false;
        }

        last_type = ( int )out.type;
        last_seq[ out.type ] = out.seq;
    }

    check( order_ok, "dequeue order is Emergency, then System, then Normal" );
    check( fifo_ok, "FIFO order preserved within each type" );
    check( mq_receive( &out, 0 ) == MQ_ERR_EMPTY, "drained -> EMPTY" );

    /* Independent capacity per queue. */
    for( i = 0; i < MQ_LEN_EMERGENCY; i++ )
    {
        make_msg( &m, QUARTER_KILLER_MSG_EMERGENCY );
        ( void )mq_send( &m, 0 );
    }

    make_msg( &m, QUARTER_KILLER_MSG_EMERGENCY );
    s_cb_calls = 0;
    ( void )mq_set_full_callback( count_cb );
    check( mq_send( &m, 0 ) == MQ_ERR_FULL, "emergency queue full after 8 -> FULL" );
    check( s_cb_calls == 1U && s_cb_last_type == QUARTER_KILLER_MSG_EMERGENCY,
           "full callback called once with the failed message" );

    make_msg( &m, QUARTER_KILLER_MSG_NORMAL );
    check( mq_send( &m, 0 ) == MQ_OK, "normal queue still accepts while emergency is full" );
    make_msg( &m, QUARTER_KILLER_MSG_SYSTEM );
    check( mq_send( &m, 0 ) == MQ_OK, "system queue still accepts while emergency is full" );

    ( void )mq_set_full_callback( NULL );
    make_msg( &m, QUARTER_KILLER_MSG_EMERGENCY );
    s_cb_calls = 0;
    check( mq_send( &m, 0 ) == MQ_ERR_FULL && s_cb_calls == 0U, "callback unregistered with NULL" );

    check( mq_get_status( &st ) == MQ_OK, "status readable" );
    check( st.type[ 0 ].sent == 8U + 2U && st.type[ 0 ].failed == 2U && st.type[ 0 ].length == 8U &&
               st.type[ 0 ].peak_length == 8U,
           "emergency stats: sent, failed, length, peak" );
    check( st.type[ 1 ].length == 1U && st.type[ 2 ].length == 1U, "other types unaffected by emergency overflow" );

    /* Targeted receive leaves other types alone. */
    check( mq_try_receive_type( &out, QUARTER_KILLER_MSG_NORMAL, 0 ) == MQ_OK && out.type == QUARTER_KILLER_MSG_NORMAL,
           "try_receive_type(NORMAL) returns the normal message" );
    check( mq_try_receive_type( &out, QUARTER_KILLER_MSG_NORMAL, 0 ) == MQ_ERR_EMPTY,
           "try_receive_type on empty type -> EMPTY" );
    ( void )mq_get_status( &st );
    check( st.type[ 0 ].length == 8U && st.type[ 1 ].length == 1U, "other queues untouched by try_receive_type" );

    /* Semaphore and queue counts stay in step: drain exactly what is left. */
    for( i = 0; i < 9U; i++ )
    {
        if( mq_receive( &out, 0 ) != MQ_OK )
        {
            break;
        }
    }

    check( i == 9U && mq_receive( &out, 0 ) == MQ_ERR_EMPTY, "receive count matches queue contents exactly (9 left)" );

    /* Timeout behaviour: should wait about the requested ticks, not return instantly. */
    {
        TickType_t before = xTaskGetTickCount();
        mq_result_t r = mq_receive( &out, 20 );
        TickType_t waited = xTaskGetTickCount() - before;

        check( r == MQ_ERR_EMPTY && waited >= 15U && waited < 200U,
               "receive timeout 20 ticks waits then returns EMPTY" );
    }

    /* Unique IDs, per-type seq. */
    {
        quarter_killer_msg_t a;
        quarter_killer_msg_t b;
        quarter_killer_msg_t c;

        make_msg( &a, QUARTER_KILLER_MSG_NORMAL );
        make_msg( &b, QUARTER_KILLER_MSG_NORMAL );
        make_msg( &c, QUARTER_KILLER_MSG_SYSTEM );
        check( a.id != b.id && b.id != c.id && a.id != c.id, "message IDs are unique" );
        check( b.seq == a.seq + 1U, "per-type seq increments by one" );
    }

    /* Stats reset on re-init. */
    mq_deinit();
    init_or_die( MQ_MODE_PRIORITY );
    ( void )mq_get_status( &st );
    check( st.type[ 0 ].sent == 0U && st.type[ 2 ].failed == 0U, "stats cleared by re-init" );
    make_msg( &m, QUARTER_KILLER_MSG_NORMAL );
    check( m.id == 1U && m.seq == 1U, "ID and seq counters restart after re-init" );
    mq_deinit();
}

/* ----------------------------------------------------------- FIFO mode */

static void test_fifo_mode( void )
{
    quarter_killer_msg_t m;
    quarter_killer_msg_t out;
    mq_status_t st;
    unsigned i;
    uint32_t sent_ids[ 9 ];
    bool order_ok = true;

    printf( "SINGLE_FIFO mode\n" );
    init_or_die( MQ_MODE_SINGLE_FIFO );

    {
        const quarter_killer_msg_type_t seq[ 9 ] = {
            QUARTER_KILLER_MSG_NORMAL, QUARTER_KILLER_MSG_SYSTEM,    QUARTER_KILLER_MSG_EMERGENCY,
            QUARTER_KILLER_MSG_NORMAL, QUARTER_KILLER_MSG_EMERGENCY, QUARTER_KILLER_MSG_SYSTEM,
            QUARTER_KILLER_MSG_NORMAL, QUARTER_KILLER_MSG_SYSTEM,    QUARTER_KILLER_MSG_EMERGENCY };

        for( i = 0; i < 9U; i++ )
        {
            make_msg( &m, seq[ i ] );
            sent_ids[ i ] = m.id;
            ( void )mq_send( &m, 0 );
        }
    }

    ( void )mq_get_status( &st );
    check( st.mode == MQ_MODE_SINGLE_FIFO, "status mode is SINGLE_FIFO" );
    check( st.type[ 0 ].length == 9U && st.type[ 1 ].length == 9U && st.type[ 2 ].length == 9U,
           "length is the shared queue length for every type" );
    check( st.type[ 0 ].capacity == ( uint32_t )TOTAL_CAP && st.type[ 2 ].capacity == ( uint32_t )TOTAL_CAP,
           "capacity is 32 for every type" );

    for( i = 0; i < 9U; i++ )
    {
        if( ( mq_receive( &out, 0 ) != MQ_OK ) || ( out.id != sent_ids[ i ] ) )
        {
            order_ok = false;
        }
    }

    check( order_ok, "receive order equals arrival order (no priority reordering)" );
    check( mq_receive( &out, 0 ) == MQ_ERR_EMPTY, "drained -> EMPTY" );

    /* Priority is NOT applied: an old Normal comes out before a newer Emergency. */
    make_msg( &m, QUARTER_KILLER_MSG_NORMAL );
    ( void )mq_send( &m, 0 );
    make_msg( &m, QUARTER_KILLER_MSG_EMERGENCY );
    ( void )mq_send( &m, 0 );
    ( void )mq_receive( &out, 0 );
    check( out.type == QUARTER_KILLER_MSG_NORMAL, "older Normal is received before newer Emergency" );
    ( void )mq_receive( &out, 0 );

    /* Shared capacity: 32 messages of any mix fit, the 33rd fails whatever its type. */
    s_cb_calls = 0;
    ( void )mq_set_full_callback( count_cb );

    for( i = 0; i < ( unsigned )TOTAL_CAP; i++ )
    {
        make_msg( &m, QUARTER_KILLER_MSG_NORMAL );
        if( mq_send( &m, 0 ) != MQ_OK )
        {
            break;
        }
    }

    check( i == ( unsigned )TOTAL_CAP, "32 Normal messages fit (Normal can use the whole shared queue)" );
    make_msg( &m, QUARTER_KILLER_MSG_EMERGENCY );
    check( mq_send( &m, 0 ) == MQ_ERR_FULL, "33rd message (Emergency) is rejected: no reserved space for Emergency" );
    check( s_cb_calls == 1U && s_cb_last_type == QUARTER_KILLER_MSG_EMERGENCY,
           "full callback called with the Emergency message" );
    ( void )mq_get_status( &st );
    check( st.type[ 0 ].failed == 1U && st.type[ 2 ].failed == 0U, "failure counted against the rejected type" );
    check( st.type[ 2 ].peak_length == ( uint32_t )TOTAL_CAP, "peak length reaches 32" );

    /* Targeted receive only takes the head, never skips ahead. */
    check( mq_try_receive_type( &out, QUARTER_KILLER_MSG_EMERGENCY, 0 ) == MQ_ERR_EMPTY,
           "try_receive_type(EMERGENCY) does not skip past Normal head" );
    ( void )mq_get_status( &st );
    check( st.type[ 0 ].length == ( uint32_t )TOTAL_CAP, "queue untouched by the failed targeted receive" );
    check( mq_try_receive_type( &out, QUARTER_KILLER_MSG_NORMAL, 0 ) == MQ_OK,
           "try_receive_type(NORMAL) takes the Normal head" );

    /* Count stays consistent after the failed targeted receive (semaphore restored). */
    for( i = 0; i < ( unsigned )TOTAL_CAP - 1U; i++ )
    {
        if( mq_receive( &out, 0 ) != MQ_OK )
        {
            break;
        }
    }

    check( i == ( unsigned )TOTAL_CAP - 1U && mq_receive( &out, 0 ) == MQ_ERR_EMPTY,
           "remaining 31 received, then EMPTY (counts consistent)" );

    /* Wait statistics exist in FIFO mode too. */
    make_msg( &m, QUARTER_KILLER_MSG_SYSTEM );
    ( void )mq_send( &m, 0 );
    vTaskDelay( 30 );
    ( void )mq_receive( &out, 0 );
    ( void )mq_get_status( &st );
    check( st.type[ 1 ].max_wait_ticks >= 25U, "max wait recorded in FIFO mode" );

    mq_deinit();
}

/* --------------------------------------------------------- concurrency */

typedef struct
{
    mq_mode_t mode;
    quarter_killer_msg_type_t type;
    unsigned sent;
    unsigned dropped;
} producer_arg_t;

static SemaphoreHandle_t s_prod_done;
static SemaphoreHandle_t s_cons_done;
static volatile unsigned s_rx_total;
static volatile unsigned s_rx_dup;
static volatile unsigned s_rx_bad_order;
static volatile unsigned s_rx_bad_data;
static bool s_seen_id[ STRESS_TOTAL + 8U ];
static unsigned s_last_seq_per_type[ CONSUMERS ][ 3 ];
static volatile bool s_stop;
static bool s_typed_consumer; /* consumer 1 uses mq_try_receive_type() instead of mq_receive() */

static void producer_task( void * p )
{
    producer_arg_t * a = ( producer_arg_t * )p;
    unsigned i;

    for( i = 0; i < PER_PRODUCER; i++ )
    {
        quarter_killer_msg_t m;
        mq_result_t r;

        make_msg( &m, a->type );
        quarter_killer_xor_encrypt( &m );

        /* Block for space so nothing is lost: any loss in the result is a real bug. */
        r = mq_send( &m, portMAX_DELAY );

        if( r == MQ_OK )
        {
            a->sent++;
        }
        else
        {
            a->dropped++;
        }

        if( ( i % 37U ) == 0U )
        {
            taskYIELD();
        }
    }

    xSemaphoreGive( s_prod_done );
    vTaskDelete( NULL );
}

static void consumer_task( void * p )
{
    unsigned me = ( unsigned )( uintptr_t )p;
    quarter_killer_msg_t m;

    unsigned rr = 0;

    for( ;; )
    {
        mq_result_t r;

        if( s_typed_consumer && ( me == 1U ) )
        {
            /* Rotates through the types so it competes with mq_receive() on every queue. */
            r = mq_try_receive_type( &m, ( quarter_killer_msg_type_t )( rr++ % 3U ), 0 );

            if( r == MQ_ERR_EMPTY )
            {
                vTaskDelay( 1 );
            }
        }
        else
        {
            r = mq_receive( &m, 20 );
        }

        if( r == MQ_ERR_EMPTY )
        {
            if( s_stop )
            {
                break;
            }

            continue;
        }

        if( r != MQ_OK )
        {
            s_rx_bad_data++;
            continue;
        }

        taskENTER_CRITICAL();
        {
            if( m.id == 0U || m.id >= sizeof( s_seen_id ) / sizeof( s_seen_id[ 0 ] ) || s_seen_id[ m.id ] )
            {
                s_rx_dup++;
            }
            else
            {
                s_seen_id[ m.id ] = true;
            }

            s_rx_total++;
        }
        taskEXIT_CRITICAL();

        /* Messages of one type that one consumer sees must never go backwards in seq. */
        if( m.seq <= s_last_seq_per_type[ me ][ m.type ] )
        {
            s_rx_bad_order++;
        }

        s_last_seq_per_type[ me ][ m.type ] = m.seq;

        quarter_killer_xor_decrypt( &m );

        if( m.payload_len != 4U || memcmp( m.payload, "unit", 4 ) != 0 )
        {
            s_rx_bad_data++;
        }
    }

    xSemaphoreGive( s_cons_done );
    vTaskDelete( NULL );
}

static void run_concurrency( mq_mode_t mode, const char * label, bool typed )
{
    producer_arg_t args[ PRODUCERS ];
    unsigned i;
    unsigned sent = 0;
    unsigned dropped = 0;
    mq_status_t st;
    uint32_t in = 0;
    uint32_t out = 0;
    bool all_seen = true;

    printf( "Concurrency: %s (%u producers, %u consumers, %u messages)\n", label, PRODUCERS, CONSUMERS, STRESS_TOTAL );
    init_or_die( mode );

    s_rx_total = s_rx_dup = s_rx_bad_order = s_rx_bad_data = 0;
    s_stop = false;
    s_typed_consumer = typed;
    memset( s_seen_id, 0, sizeof( s_seen_id ) );
    memset( s_last_seq_per_type, 0, sizeof( s_last_seq_per_type ) );

    for( i = 0; i < CONSUMERS; i++ )
    {
        ( void )xTaskCreate( consumer_task, "CONS", configMINIMAL_STACK_SIZE, ( void * )( uintptr_t )i, 3, NULL );
    }

    for( i = 0; i < PRODUCERS; i++ )
    {
        args[ i ].mode = mode;
        args[ i ].type = ( quarter_killer_msg_type_t )i;
        args[ i ].sent = 0;
        args[ i ].dropped = 0;
        ( void )xTaskCreate( producer_task, "PROD", configMINIMAL_STACK_SIZE, &args[ i ], 3, NULL );
    }

    for( i = 0; i < PRODUCERS; i++ )
    {
        ( void )xSemaphoreTake( s_prod_done, portMAX_DELAY );
    }

    /* Producers are done; let consumers drain, then stop them. */
    while( s_rx_total < STRESS_TOTAL )
    {
        vTaskDelay( 5 );

        if( xTaskGetTickCount() > 20000U )
        {
            break;
        }
    }

    s_stop = true;

    for( i = 0; i < CONSUMERS; i++ )
    {
        ( void )xSemaphoreTake( s_cons_done, portMAX_DELAY );
    }

    for( i = 0; i < PRODUCERS; i++ )
    {
        sent += args[ i ].sent;
        dropped += args[ i ].dropped;
    }

    ( void )mq_get_status( &st );

    for( i = 0; i < 3U; i++ )
    {
        in += st.type[ i ].sent;
        out += st.type[ i ].received;
    }

    for( i = 1; i <= STRESS_TOTAL; i++ )
    {
        all_seen = all_seen && s_seen_id[ i ];
    }

    check( sent == STRESS_TOTAL && dropped == 0U, "every blocking send succeeded (no producer-side loss)" );
    check( s_rx_total == STRESS_TOTAL, "consumers received exactly the number of messages sent" );
    check( s_rx_dup == 0U, "no duplicate delivery" );
    check( all_seen, "every ID 1..N delivered (no lost message)" );
    check( s_rx_bad_data == 0U, "payload intact after concurrent XOR + decrypt" );
    check( s_rx_bad_order == 0U, "per-type sequence never goes backwards for a consumer" );
    check( in == STRESS_TOTAL && out == STRESS_TOTAL, "queue statistics match: in == out == N" );
    check( st.type[ 0 ].length == 0U, "queue empty at the end" );

    mq_deinit();
}

/* Many tasks stamp IDs at once: all must be unique. */
static volatile uint32_t s_ids[ 4 ][ 200 ];
static SemaphoreHandle_t s_id_done;

static void id_task( void * p )
{
    unsigned me = ( unsigned )( uintptr_t )p;
    unsigned i;
    quarter_killer_msg_t m;

    for( i = 0; i < 200U; i++ )
    {
        make_msg( &m, ( quarter_killer_msg_type_t )( i % 3U ) );
        s_ids[ me ][ i ] = m.id;

        if( ( i % 11U ) == 0U )
        {
            taskYIELD();
        }
    }

    xSemaphoreGive( s_id_done );
    vTaskDelete( NULL );
}

static void test_id_uniqueness( void )
{
    static bool seen[ 801 ];
    unsigned i;
    unsigned j;
    bool unique = true;

    printf( "Concurrent ID assignment\n" );
    init_or_die( MQ_MODE_PRIORITY );

    for( i = 0; i < 4U; i++ )
    {
        ( void )xTaskCreate( id_task, "IDT", configMINIMAL_STACK_SIZE, ( void * )( uintptr_t )i, 3, NULL );
    }

    for( i = 0; i < 4U; i++ )
    {
        ( void )xSemaphoreTake( s_id_done, portMAX_DELAY );
    }

    memset( seen, 0, sizeof( seen ) );

    for( i = 0; i < 4U; i++ )
    {
        for( j = 0; j < 200U; j++ )
        {
            uint32_t id = s_ids[ i ][ j ];

            if( id == 0U || id > 800U || seen[ id ] )
            {
                unique = false;
            }
            else
            {
                seen[ id ] = true;
            }
        }
    }

    check( unique, "800 IDs stamped by 4 tasks at once are unique and gap-free" );
    mq_deinit();
}

/* A blocked sender must wake when a receiver frees a slot. */
static SemaphoreHandle_t s_block_done;
static volatile mq_result_t s_block_result;

static void blocked_sender( void * p )
{
    quarter_killer_msg_t m;

    ( void )p;
    make_msg( &m, QUARTER_KILLER_MSG_EMERGENCY );
    s_block_result = mq_send( &m, 500 );
    xSemaphoreGive( s_block_done );
    vTaskDelete( NULL );
}

static void test_blocking_send( void )
{
    quarter_killer_msg_t m;
    quarter_killer_msg_t out;
    unsigned i;

    printf( "Blocking send wake-up\n" );
    init_or_die( MQ_MODE_PRIORITY );

    for( i = 0; i < MQ_LEN_EMERGENCY; i++ )
    {
        make_msg( &m, QUARTER_KILLER_MSG_EMERGENCY );
        ( void )mq_send( &m, 0 );
    }

    ( void )xTaskCreate( blocked_sender, "BLK", configMINIMAL_STACK_SIZE, NULL, 4, NULL );
    vTaskDelay( 20 );
    ( void )mq_receive( &out, 0 );
    ( void )xSemaphoreTake( s_block_done, portMAX_DELAY );
    check( s_block_result == MQ_OK, "sender blocked on a full queue completes once a slot is freed" );

    for( i = 0; i < MQ_LEN_EMERGENCY; i++ )
    {
        ( void )mq_receive( &out, 0 );
    }

    check( mq_receive( &out, 0 ) == MQ_ERR_EMPTY, "no extra or missing message after the wake-up" );
    mq_deinit();
}

/* ---------------------------------------------------------------- main */

static void test_runner( void * arg )
{
    ( void )arg;

    s_prod_done = xSemaphoreCreateCounting( PRODUCERS, 0 );
    s_cons_done = xSemaphoreCreateCounting( CONSUMERS, 0 );
    s_id_done = xSemaphoreCreateCounting( 4, 0 );
    s_block_done = xSemaphoreCreateBinary();

    test_xor();
    test_state_and_params();
    test_priority_mode();
    test_fifo_mode();
    test_blocking_send();
    test_id_uniqueness();
    run_concurrency( MQ_MODE_PRIORITY, "PRIORITY mode", false );
    run_concurrency( MQ_MODE_SINGLE_FIFO, "SINGLE_FIFO mode", false );
    run_concurrency( MQ_MODE_PRIORITY, "PRIORITY mode, mixed receive/try_receive_type", true );
    run_concurrency( MQ_MODE_SINGLE_FIFO, "SINGLE_FIFO mode, mixed receive/try_receive_type", true );

    printf( "\n%u checks, %u failed\n", s_checks, s_failed );
    printf( "RESULT: %s\n", s_failed == 0U ? "PASS" : "FAIL" );
    fflush( stdout );

    s_exit = ( s_failed == 0U ) ? EXIT_SUCCESS : EXIT_FAILURE;
    vTaskEndScheduler();
}

int main( void )
{
    ( void )xTaskCreate( test_runner, "TESTS", configMINIMAL_STACK_SIZE, NULL, 2, NULL );
    vTaskStartScheduler();
    return s_exit;
}
