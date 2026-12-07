/*
 * 교육용 XOR 변환이에요. 같은 키로 두 번 XOR하면 원래 바이트로 돌아오는 성질만 써요.
 * 고정 키 1바이트라서 암호학적 보안은 없어요. 평문 한 바이트만 알면 키가 드러나고
 * 같은 평문은 항상 같은 암호문이 돼요. 인증이나 변조 감지도 하지 않아요.
 */
#include "quarter_killer_xor.h"

static void xor_bytes( uint8_t * data, uint16_t len )
{
    uint16_t i;

    for( i = 0; i < len; i++ )
    {
        data[ i ] ^= ( uint8_t )ORBIT_XOR_KEY;
    }
}

/* 널 포인터나 payload 최대 크기를 넘는 길이는 메모리 범위를 벗어나므로 무시해요. */
static int is_usable( const quarter_killer_msg_t * msg )
{
    return ( msg != NULL ) && ( msg->payload_len <= ORBIT_PAYLOAD_MAX );
}

void quarter_killer_xor_encrypt( quarter_killer_msg_t * msg )
{
    if( is_usable( msg ) && ( msg->encrypted == 0U ) )
    {
        xor_bytes( msg->payload, msg->payload_len );
        msg->encrypted = 1U;
    }
}

void quarter_killer_xor_decrypt( quarter_killer_msg_t * msg )
{
    if( is_usable( msg ) && ( msg->encrypted != 0U ) )
    {
        xor_bytes( msg->payload, msg->payload_len );
        msg->encrypted = 0U;
    }
}
