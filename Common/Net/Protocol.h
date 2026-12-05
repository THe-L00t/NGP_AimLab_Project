#pragma once
// 서버·클라 공용 패킷 정의. 헤더 3B(크기 2 + 종류 1) + 종류별 본문.
#include <cstddef>
#include <cstdint>

constexpr uint16_t SERVER_PORT = 9000;   // 기본 포트

constexpr int MAX_PLAYERS = 3;
constexpr int NAME_SIZE   = 16;   // 닉네임 최대 12자 + 널
constexpr int ROUND_COUNT = 3;
constexpr int MAX_TARGETS = 8;    // 동시에 떠 있는 표적 최대 (Tracking 3명 기준)
constexpr int MAX_EVENTS  = 16;   // 한 패킷에 담는 사건 최대
constexpr int MAX_PACKET_SIZE = 512;     // 받는 패킷 최대 (struct Packet)

enum PacketType : uint8_t {
    // 클라이언트 → 서버
    C2S_LOGIN = 1,
    C2S_READY,
    C2S_AIM,
    C2S_FIRE,
    C2S_TRIGGER,
    C2S_SKIP,               // 6: 단계 넘기기 (시연용, N 키)

    // 서버 → 클라이언트
    S2C_LOGIN_RESULT = 101,
    S2C_SNAPSHOT,
    S2C_EVENTS,
};

#pragma pack(push, 1)

// 공통 헤더: 모든 패킷 맨 앞에 붙어 패킷의 크기와 종류를 알려 준다
struct PacketHeader {
    uint16_t size;                // 헤더 포함 패킷 전체 크기
    uint8_t  type;                // PacketType
};                                // 3 B

// ---- 클라 → 서버 ----

// 로그인 요청
struct C2S_LoginPacket {
    PacketHeader header;          // type = C2S_LOGIN
    char         nickname[NAME_SIZE];
};                                // 19 B

// 준비 변경
struct C2S_ReadyPacket {
    PacketHeader header;          // type = C2S_READY
    uint8_t      ready;           // 1 = 준비, 0 = 해제
};                                // 4 B

// 시선 갱신
struct C2S_AimPacket {
    PacketHeader header;          // type = C2S_AIM
    float        yaw;             // 좌우 각도 (도)
    float        pitch;           // 위아래 각도 (도)
};                                // 11 B

// 발사
struct C2S_FirePacket {
    PacketHeader header;          // type = C2S_FIRE
    float        yaw;             // 쏜 순간의 시선
    float        pitch;
};                                // 11 B

// 누르기 상태
struct C2S_TriggerPacket {
    PacketHeader header;          // type = C2S_TRIGGER
    uint8_t      held;            // 1 = 누름, 0 = 뗌
    float        yaw;
    float        pitch;
};                                // 12 B

// 단계 넘기기: 본문 없음
struct C2S_SkipPacket {
    PacketHeader header;          // type = C2S_SKIP
};                                // 3 B

// ---- 서버 → 클라 ----

// 로그인 결과
struct S2C_LoginResultPacket {
    PacketHeader header;          // type = S2C_LOGIN_RESULT
    int8_t       slot;            // 자리 번호 0~2, 실패면 -1 (자리 없음 · 게임 중)
};                                // 4 B

// 스냅샷: 자리별 플레이어
struct PlayerData {
    uint8_t  joined;                   // 입장한 자리
    uint8_t  ready;                    // 준비
    char     nickname[NAME_SIZE];
    float    yaw;                      // 시선 (도)
    float    pitch;
    uint8_t  trigger;                  // 1 = 누름
    uint8_t  fireCount;                // 예비
    uint16_t hits;                     // 개인 점수
    uint16_t roundHits[ROUND_COUNT];   // 라운드별 점수
};                                     // 36 B

// 스냅샷: 보스
struct BossData {
    uint8_t  alive;
    float    x, y, z;
    uint16_t hp;
    uint16_t maxHp;
    uint8_t  shield;           // 보호막 켜짐
    uint8_t  shieldsLeft;      // 남은 보호막 수
    uint8_t  shieldTracked;    // 누군가 따라가는 중
    float    shieldProgress;   // 0~1
};                             // 24 B

// 스냅샷: 표적
struct TargetData {
    float   x, y, z;
    float   vx, vy, vz;
    float   radius;
    float   progress;    // Tracking 진행도 (초)
    uint8_t aimedMask;   // 조준 중인 자리 비트
};                       // 33 B

// 스냅샷
struct S2C_SnapshotPacket {
    PacketHeader header;          // type = S2C_SNAPSHOT
    uint8_t    phase;             // Phase
    uint8_t    roundIndex;        // 0~2
    uint8_t    requiredPlayers;   // 모두 준비해야 할 인원
    float      phaseTimeLeft;     // 현재 단계 남은 시간 (초)
    uint16_t   teamScore;         // 팀 점수 (전체)
    uint16_t   roundTeamScore[ROUND_COUNT];
    uint16_t   trackingRemaining; // Tracking 남은 처치 수
    uint16_t   roundGoal;         // 통과 점수
    uint8_t    roundCleared;      // 목표를 넘겼나
    int8_t     failedRound;       // 실패한 라운드 (-1 = 없음)
    PlayerData players[MAX_PLAYERS];
    BossData   boss;
    uint8_t    targetCount;       // targets 중 쓰는 개수
    TargetData targets[MAX_TARGETS];
};                                // 421 B

// 사건 (명중·처치·보스 순간이동·보호막)
struct EventData {
    uint8_t kind;   // EventKind
    int8_t  slot;   // 예비 (-1)
    float   x, y, z;
};                  // 14 B

// 사건 묶음: count개만 보낸다
struct S2C_EventsPacket {
    PacketHeader header;            // type = S2C_EVENTS
    uint8_t      count;
    EventData    events[MAX_EVENTS];
};                                  // 4 + count × 14 B

// 받은 패킷 하나 (헤더 + 본문)
struct Packet {
    PacketHeader header;
    char         body[MAX_PACKET_SIZE - sizeof(PacketHeader)];
};

#pragma pack(pop)

static_assert(sizeof(PacketHeader) == 3, "PacketHeader 3B");
static_assert(sizeof(C2S_LoginPacket) == 19, "C2S_LoginPacket 19B");
static_assert(sizeof(C2S_ReadyPacket) == 4, "C2S_ReadyPacket 4B");
static_assert(sizeof(C2S_AimPacket) == 11, "C2S_AimPacket 11B");
static_assert(sizeof(C2S_FirePacket) == 11, "C2S_FirePacket 11B");
static_assert(sizeof(C2S_TriggerPacket) == 12, "C2S_TriggerPacket 12B");
static_assert(sizeof(C2S_SkipPacket) == 3, "C2S_SkipPacket 3B");
static_assert(sizeof(S2C_LoginResultPacket) == 4, "S2C_LoginResultPacket 4B");
static_assert(sizeof(PlayerData) == 36, "PlayerData 36B");
static_assert(sizeof(BossData) == 24, "BossData 24B");
static_assert(sizeof(TargetData) == 33, "TargetData 33B");
static_assert(sizeof(EventData) == 14, "EventData 14B");
static_assert(sizeof(S2C_SnapshotPacket) == 421, "S2C_SnapshotPacket 421B");
static_assert(sizeof(S2C_EventsPacket) <= MAX_PACKET_SIZE, "S2C_EventsPacket 크기 초과");
// 사건 패킷은 count개만 보내므로 앞부분 위치가 고정이어야 한다
static_assert(offsetof(S2C_EventsPacket, count) == 3, "S2C_EventsPacket count는 3B 위치");
static_assert(offsetof(S2C_EventsPacket, events) == 4, "S2C_EventsPacket events는 4B 위치");
static_assert(sizeof(S2C_EventsPacket) == 4 + MAX_EVENTS * sizeof(EventData), "S2C_EventsPacket 최대 228B");
static_assert(MAX_EVENTS <= UINT8_MAX, "count(uint8)에 MAX_EVENTS가 들어가야 한다");
static_assert(sizeof(Packet) == MAX_PACKET_SIZE, "Packet 512B");
