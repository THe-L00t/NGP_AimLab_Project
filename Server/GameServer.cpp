#include "GameServer.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>

World g_world;

namespace {

char g_nicknames[MAX_PLAYERS][NAME_SIZE] = {};   // 자리별 닉네임 (로그인 때 정함)

// 크기가 T와 같으면 T로 본다, 다르면 nullptr
template <typename T>
const T* As(const Packet& packet) {
    if (packet.header.size != sizeof(T)) return nullptr;
    return reinterpret_cast<const T*>(&packet);
}

void LogSizeError(int slot, const Packet& packet) {
    std::cout << "[크기 오류] 자리 " << slot << " 종류 " << static_cast<int>(packet.header.type)
              << " 크기 " << packet.header.size << "\n";
}

const char* PhaseName(Phase p) {
    switch (p) {
    case Phase::Title:        return "대기실";
    case Phase::RoundIntro:   return "카운트다운";
    case Phase::RoundPlaying: return "진행";
    case Phase::RoundSummary: return "라운드 결과";
    case Phase::FinalResult:  return "최종 결과";
    }
    return "?";
}

// 단계가 바뀌면 서버 창에 남긴다 (대기실 복귀 점검용)
void LogPhaseChange() {
    static Phase last = Phase::Title;
    const Phase now = g_world.phase();
    if (now == last) return;
    int players = 0;
    for (int slot = 0; slot < MAX_PLAYERS; ++slot) players += g_world.playerInput(slot) ? 1 : 0;

    std::cout << "[단계] " << PhaseName(last) << " → " << PhaseName(now)
              << " (라운드 " << g_world.roundIndex() + 1 << ", 인원 " << players << "명)\n";
    last = now;
}

// 로그인: 닉네임 정리 후 자리 배정
void HandleLogin(int slot, const C2S_LoginPacket& p) {
    if (g_world.playerInput(slot)) {   // 이미 들어온 자리: 닉네임·자리 그대로
        std::cout << "[중복 로그인 무시] 자리 " << slot << "\n";
        return;
    }
    if (g_world.phase() != Phase::Title) {   // 게임 중에는 입장 불가
        std::cout << "[로그인 실패] 자리 " << slot << " 게임 중\n";
        // 실패 응답 slot -1 (이태형 입장 거부 11/26). 클라는 받으면 연결을 닫는다
        const S2C_LoginResultPacket reject{ MakeHeader<S2C_LoginResultPacket>(S2C_LOGIN_RESULT), -1 };
        SendTo(slot, reinterpret_cast<const char*>(&reject), sizeof(reject));
        return;
    }

    char name[NAME_SIZE] = {};
    std::memcpy(name, p.nickname, NAME_SIZE - 1);   // 끝 널 보장
    if (name[0] == '\0') {   // 비면 PlayerN
        std::memcpy(name, "Player", 6);
        name[6] = static_cast<char>('1' + slot);
    }

    if (!g_world.joinPlayer(slot)) {
        std::cout << "[로그인 실패] 자리 " << slot << "\n";
        // 실패 응답 slot -1 (이태형 입장 거부 11/26)
        const S2C_LoginResultPacket reject{ MakeHeader<S2C_LoginResultPacket>(S2C_LOGIN_RESULT), -1 };
        SendTo(slot, reinterpret_cast<const char*>(&reject), sizeof(reject));
        return;
    }
    std::memcpy(g_nicknames[slot], name, NAME_SIZE);
    std::cout << "[로그인] 자리 " << slot << " " << name << "\n";

    // 입장 결과: 배정한 자리 번호
    S2C_LoginResultPacket result{ MakeHeader<S2C_LoginResultPacket>(S2C_LOGIN_RESULT), static_cast<int8_t>(slot) };
    SendTo(slot, reinterpret_cast<const char*>(&result), sizeof(result));
}

} // namespace

// 한 자리에 보낸다. 잠금 안에서는 소켓만 꺼내고 보내기는 밖에서 한다
bool SendTo(int slot, const char* data, int size) {
    if (slot < 0 || slot >= MAX_PLAYERS) return false;

    SOCKET sock = INVALID_SOCKET;
    clientsMutex.lock();
    if (g_clients[slot]) sock = g_clients[slot]->sock;
    clientsMutex.unlock();

    return SendPacket(sock, data, size);
}

// 입력 큐에서 꺼낸 순서대로 불린다
void ProcessPacket(int slot, const Packet& packet) {
    // 로그인 전에는 로그인·끊김 알림만 받는다
    const uint8_t type = packet.header.type;
    if (type != C2S_LOGIN && type != PKT_DISCONNECT && !g_world.playerInput(slot)) {
        std::cout << "[로그인 전 패킷 무시] 자리 " << slot << " 종류 " << static_cast<int>(type) << "\n";
        return;
    }

    switch (type) {
    case PKT_DISCONNECT: {   // 수신 끊김·전송 실패 모두 이 알림 하나로 정리한다
        uint32_t id = 0;
        std::memcpy(&id, packet.body, sizeof(id));   // PushInput이 담은 연결 번호
        uint32_t current = 0;
        clientsMutex.lock();
        if (slot >= 0 && slot < MAX_PLAYERS && g_clients[slot]) current = g_clients[slot]->id;
        clientsMutex.unlock();

        if (current == id) RemoveClient(slot);
        else if (current != 0) std::cout << "[지난 연결 끊김 알림 무시] 자리 " << slot << " (연결 " << id << ", 지금 연결 " << current << ")\n";
        break;   // current == 0: 이미 정리된 자리
    }

    case C2S_LOGIN:
        if (const auto* p = As<C2S_LoginPacket>(packet)) {
            HandleLogin(slot, *p);
        } else {
            LogSizeError(slot, packet);
        }
        break;

    case C2S_READY:
        if (const auto* p = As<C2S_ReadyPacket>(packet)) {
            if (p->ready <= 1) g_world.setReady(slot, p->ready != 0);   // 준비 반영 (안병규 11/12)
        } else {
            LogSizeError(slot, packet);
        }
        break;

    case C2S_AIM:
        if (const auto* p = As<C2S_AimPacket>(packet)) {
            // 시선 반영 (안병규 11/17)
            if (std::isfinite(p->yaw) && std::isfinite(p->pitch)) {
                g_world.setAim(slot, p->yaw, p->pitch);
            }
        } else {
            LogSizeError(slot, packet);
        }
        break;

    case C2S_FIRE:
        if (const auto* p = As<C2S_FirePacket>(packet)) {
            // 발사 판정·먼저 맞힌 점수 (안병규 11/19)
            if (std::isfinite(p->yaw) && std::isfinite(p->pitch)) {
                g_world.setAim(slot, p->yaw, p->pitch);
                g_world.fire(slot);
            }
        } else {
            LogSizeError(slot, packet);
        }
        break;

    case C2S_TRIGGER:
        if (const auto* p = As<C2S_TriggerPacket>(packet)) {
            // 누르기 반영: Tracking·보호막 (안병규 11/23)
            if (p->held <= 1 && std::isfinite(p->yaw) && std::isfinite(p->pitch)) {
                g_world.setAim(slot, p->yaw, p->pitch);
                g_world.setTrigger(slot, p->held != 0);
            }
        } else {
            LogSizeError(slot, packet);
        }
        break;

    default:
        std::cout << "[알 수 없는 패킷] 자리 " << slot << " 종류 " << static_cast<int>(packet.header.type) << "\n";
        break;
    }
}

// 스냅샷: 진행 단계·시간·라운드·점수
void BuildSnapshot(S2C_SnapshotPacket& out) {
    LogPhaseChange();
    out = {};
    out.header = MakeHeader<S2C_SnapshotPacket>(S2C_SNAPSHOT);

    out.phase = static_cast<uint8_t>(g_world.phase());
    out.roundIndex = static_cast<uint8_t>(g_world.roundIndex());
    out.phaseTimeLeft = g_world.phaseTimeLeft();

    out.teamScore = static_cast<uint16_t>(g_world.score());
    for (int r = 0; r < ROUND_COUNT; ++r) {
        out.roundTeamScore[r] = static_cast<uint16_t>(g_world.roundScore(r));
    }
    out.trackingRemaining = static_cast<uint16_t>(g_world.trackingRemaining());
    out.roundGoal = static_cast<uint16_t>(g_world.roundGoal());
    out.roundCleared = g_world.roundCleared() ? 1 : 0;
    out.failedRound = static_cast<int8_t>(g_world.failedRound());

    // 플레이어: 들어온 자리만 채운다
    uint8_t joinedCount = 0;
    for (int slot = 0; slot < MAX_PLAYERS; ++slot) {
        const World::PlayerInput* in = g_world.playerInput(slot);
        if (!in) continue;

        PlayerData& pd = out.players[slot];
        pd.joined = 1;
        std::memcpy(pd.nickname, g_nicknames[slot], NAME_SIZE);
        pd.yaw = in->yaw;
        pd.pitch = in->pitch;
        pd.trigger = in->triggerHeld ? 1 : 0;
        pd.ready = g_world.isReady(slot) ? 1 : 0;
        pd.hits = static_cast<uint16_t>(g_world.playerScore(slot));
        for (int r = 0; r < ROUND_COUNT; ++r) pd.roundHits[r] = static_cast<uint16_t>(in->roundHits[r]);
        // fireCount: World에 쏜 횟수가 없어 0
        ++joinedCount;
    }
    out.requiredPlayers = joinedCount;   // 들어온 모두가 준비해야 시작

    // 보스
    const World::Boss& b = g_world.boss();
    out.boss.alive = b.alive ? 1 : 0;
    out.boss.x = b.pos.x;
    out.boss.y = b.pos.y;
    out.boss.z = b.pos.z;
    out.boss.hp = static_cast<uint16_t>(b.hp);
    out.boss.maxHp = static_cast<uint16_t>(b.maxHp);
    out.boss.shield = b.shield ? 1 : 0;
    out.boss.shieldsLeft = static_cast<uint8_t>(g_world.shieldsLeft());
    out.boss.shieldTracked = g_world.shieldTracked() ? 1 : 0;
    out.boss.shieldProgress = g_world.shieldProgress();

    // 표적: 최대 MAX_TARGETS개
    const std::vector<World::Target>& targets = g_world.targets();
    const int count = std::min(static_cast<int>(targets.size()), MAX_TARGETS);
    static bool overWarned = false;   // 30Hz로 반복되지 않게 한 번만 알린다
    if (static_cast<int>(targets.size()) > MAX_TARGETS && !overWarned) {
        std::cout << "[스냅샷] 표적 " << targets.size() << "개 중 " << MAX_TARGETS << "개만 보냄\n";
        overWarned = true;
    }
    for (int i = 0; i < count; ++i) {
        const World::Target& t = targets[i];
        TargetData& td = out.targets[i];
        td.x = t.pos.x;
        td.y = t.pos.y;
        td.z = t.pos.z;
        td.vx = t.vel.x;
        td.vy = t.vel.y;
        td.vz = t.vel.z;
        td.radius = t.radius;
        td.progress = t.progress;
        for (int slot = 0; slot < MAX_PLAYERS; ++slot) {
            if (t.playerProgress[slot] > 0.0f) td.aimedMask |= static_cast<uint8_t>(1u << slot);
        }
    }
    out.targetCount = static_cast<uint8_t>(count);
}

// 사건 하나: World 사건 → EventData
static_assert(static_cast<int>(EventKind::BossShieldBroken) <= UINT8_MAX, "EventKind는 EventData::kind(uint8)에 담겨야 한다");
EventData ToEventData(const GameEvent& e) {
    EventData d{};
    d.kind = static_cast<uint8_t>(e.kind);
    d.slot = -1;   // 누가 일으켰는지: 안병규 World 사건에 자리 추가 후 채운다
    d.x = e.pos.x;
    d.y = e.pos.y;
    d.z = e.pos.z;
    return d;
}

// 사건 패킷: 이번 틱 World 사건을 담는다 (사건이 없으면 out은 빈 채로)
// MAX_EVENTS개를 넘으면 여러 패킷으로 나눈다
void BuildEvents(std::vector<S2C_EventsPacket>& out) {
    out.clear();
    std::vector<GameEvent> events;
    g_world.drainEvents(events);

    const int total = static_cast<int>(events.size());
    for (int start = 0; start < total; start += MAX_EVENTS) {
        S2C_EventsPacket p{};
        const int count = std::min(total - start, MAX_EVENTS);
        for (int i = 0; i < count; ++i) p.events[i] = ToEventData(events[start + i]);
        p.count = static_cast<uint8_t>(count);
        p.header.type = S2C_EVENTS;
        p.header.size = static_cast<uint16_t>(sizeof(PacketHeader) + sizeof(p.count) + count * sizeof(EventData));   // count개만 보낸다
        out.push_back(p);
    }
}

// 연결 정리: World 퇴장, 닉네임 비우기, 목록에서 빼기, 소켓 닫기
void RemoveClient(int slot) {
    if (slot < 0 || slot >= MAX_PLAYERS) return;

    g_world.leavePlayer(slot);
    std::memset(g_nicknames[slot], 0, NAME_SIZE);

    clientsMutex.lock();
    Client* c = g_clients[slot].get();   // 지우는 건 이 스레드뿐이라 잠금 밖에서도 유효하다
    clientsMutex.unlock();
    if (!c) return;   // 이미 정리된 자리

    closesocket(c->sock);   // 막힌 recv가 풀려 ClientThread가 끝난다
    if (c->thread.joinable()) c->thread.join();

    // 스레드가 끝난 뒤 자리를 비운다: 그 전에 넣은 끊김 알림은 모두 이 연결 번호를 갖는다
    std::unique_ptr<Client> client;
    clientsMutex.lock();
    client = std::move(g_clients[slot]);
    clientsMutex.unlock();
    std::cout << "[퇴장] 자리 " << slot << " (연결 " << client->id << ")\n";
}
