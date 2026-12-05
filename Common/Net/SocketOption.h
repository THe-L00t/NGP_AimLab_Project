#pragma once
// 서버·클라 공용 소켓 설정 값

// true = 테스트 설정: 접속 소켓에 TCP_NODELAY를 걸어 Nagle을 끈다 (서버 AcceptLoop, 클라 RecvThread)
// 최종 버전은 false (Nagle 켬)
constexpr bool TEST_NO_DELAY = false;

// 서버 접속 소켓 보내기 제한 시간 (SO_SNDTIMEO, ms). 넘기면 보내기 실패 → shutdown → 퇴장
constexpr unsigned long SEND_TIMEOUT_MS = 200;
