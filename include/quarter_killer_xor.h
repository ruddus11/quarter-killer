// Shushant의 xor_crypt를 공용 메시지 구조체에 맞췄어요.
#ifndef QUARTER_KILLER_XOR_H
#define QUARTER_KILLER_XOR_H

#include "quarter_killer_msg.h"

/*
 * 과제 시뮬레이션용 고정 키예요. XOR은 암호화가 아니라 "payload가 큐를 지나는 동안 읽기 어렵게 만드는
 * 흉내"예요. 기밀성, 무결성, 인증을 보장하지 않아요. 실제 시스템에는 AES-GCM 같은 검증된 방식을 써요.
 */
#define ORBIT_XOR_KEY 0x5AU

/* payload_len만큼만 바꿔요. 큐가 유형을 구분할 수 있게 헤더는 그대로 둬요. NULL이나 잘못된 길이는 무시해요. */
void quarter_killer_xor_encrypt( quarter_killer_msg_t * msg ); /* 이미 암호문이면 그대로 둬요. */
void quarter_killer_xor_decrypt( quarter_killer_msg_t * msg ); /* 이미 평문이면 그대로 둬요. */

#endif /* QUARTER_KILLER_XOR_H */
