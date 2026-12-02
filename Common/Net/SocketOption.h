#pragma once
// 서버·클라 공용 소켓 설정
#include <winsock2.h>

// true = 테스트 설정: Nagle 끔(TCP_NODELAY). 최종 버전은 false (Nagle 켬)
constexpr bool TEST_NO_DELAY = false;

// 접속 소켓에 부른다. 테스트 설정일 때만 Nagle을 끈다
inline void ApplyNoDelay(SOCKET sock) {
    if (!TEST_NO_DELAY) return;
    BOOL on = TRUE;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
}
