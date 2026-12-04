// 안병규 담당 파일 (11/13 GameLoop)
#include "GameServer.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <vector>

namespace {
const char* const kPhaseName[] = { "대기실", "카운트다운", "진행", "라운드 결과", "최종 결과" };   // Phase 순서
}

// 1/30초마다 입력 처리 → 게임 한 틱 진행 → 상태 보내기
void GameLoop() {
    using Clock = std::chrono::steady_clock;
    constexpr float dt = 1.0f / 30.0f;
    const auto interval = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / 30.0));
    auto nextTick = Clock::now();
    std::vector<Input> inputs;
    Phase lastPhase = Phase::Title;

    while (true) {
        nextTick += interval;
        std::this_thread::sleep_until(nextTick);
        PopInputs(inputs);
        for (const Input& input : inputs) {
            ProcessPacket(input.slot, input.packet);
        }
        g_world.tick(dt);

        // 단계가 바뀌면 서버 창에 남긴다 (대기실 복귀 점검용)
        if (g_world.phase() != lastPhase) {
            int players = 0;
            for (int slot = 0; slot < MAX_PLAYERS; ++slot) players += g_world.playerInput(slot) ? 1 : 0;
            std::cout << "[단계] " << kPhaseName[static_cast<int>(lastPhase)] << " → " << kPhaseName[static_cast<int>(g_world.phase())]
                      << " (라운드 " << g_world.roundIndex() + 1 << ", 인원 " << players << "명)\n";
            lastPhase = g_world.phase();
        }

        BroadcastState();
    }
}

// 스냅샷·사건 패킷을 입장한 모두에게 보낸다. 보내기에 실패한 자리는 끊김으로 정리한다
void BroadcastState() {
    // 스냅샷: World 상태 → S2C_SNAPSHOT
    S2C_SnapshotPacket snapshot{};
    snapshot.header = { static_cast<uint16_t>(sizeof(S2C_SnapshotPacket)), S2C_SNAPSHOT };
    snapshot.phase = static_cast<uint8_t>(g_world.phase());
    snapshot.roundIndex = static_cast<uint8_t>(g_world.roundIndex());
    snapshot.phaseTimeLeft = g_world.phaseTimeLeft();

    snapshot.teamScore = static_cast<uint16_t>(g_world.score());
    for (int r = 0; r < ROUND_COUNT; ++r) {
        snapshot.roundTeamScore[r] = static_cast<uint16_t>(g_world.roundScore(r));
    }
    snapshot.trackingRemaining = static_cast<uint16_t>(g_world.trackingRemaining());
    snapshot.roundGoal = static_cast<uint16_t>(g_world.roundGoal());
    snapshot.roundCleared = g_world.roundCleared() ? 1 : 0;
    snapshot.failedRound = static_cast<int8_t>(g_world.failedRound());

    // 플레이어: 들어온 자리만 채운다
    for (int slot = 0; slot < MAX_PLAYERS; ++slot) {
        const World::PlayerInput* in = g_world.playerInput(slot);
        if (!in) continue;

        PlayerData& pd = snapshot.players[slot];
        pd.joined = 1;
        std::memcpy(pd.nickname, g_nicknames[slot], NAME_SIZE);
        pd.yaw = in->yaw;
        pd.pitch = in->pitch;
        pd.trigger = in->triggerHeld ? 1 : 0;
        pd.ready = g_world.isReady(slot) ? 1 : 0;
        pd.hits = static_cast<uint16_t>(g_world.playerScore(slot));
        for (int r = 0; r < ROUND_COUNT; ++r) pd.roundHits[r] = static_cast<uint16_t>(in->roundHits[r]);
        // fireCount: World에 쏜 횟수가 없어 0
    }
    snapshot.requiredPlayers = MAX_PLAYERS;   // 세 명 모두 준비해야 시작

    // 보스
    const World::Boss& b = g_world.boss();
    snapshot.boss.alive = b.alive ? 1 : 0;
    snapshot.boss.x = b.pos.x;
    snapshot.boss.y = b.pos.y;
    snapshot.boss.z = b.pos.z;
    snapshot.boss.hp = static_cast<uint16_t>(b.hp);
    snapshot.boss.maxHp = static_cast<uint16_t>(b.maxHp);
    snapshot.boss.shield = b.shield ? 1 : 0;
    snapshot.boss.shieldsLeft = static_cast<uint8_t>(g_world.shieldsLeft());
    snapshot.boss.shieldTracked = g_world.shieldTracked() ? 1 : 0;
    snapshot.boss.shieldProgress = g_world.shieldProgress();

    // 표적: 최대 MAX_TARGETS개
    const std::vector<World::Target>& targets = g_world.targets();
    const int targetCount = std::min(static_cast<int>(targets.size()), MAX_TARGETS);
    static bool overWarned = false;   // 30Hz로 반복되지 않게 한 번만 알린다
    if (static_cast<int>(targets.size()) > MAX_TARGETS && !overWarned) {
        std::cout << "[스냅샷] 표적 " << targets.size() << "개 중 " << MAX_TARGETS << "개만 보냄\n";
        overWarned = true;
    }
    for (int i = 0; i < targetCount; ++i) {
        const World::Target& t = targets[i];
        TargetData& td = snapshot.targets[i];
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
    snapshot.targetCount = static_cast<uint8_t>(targetCount);

    // 사건: 이번 틱 World 사건 → S2C_EVENTS. MAX_EVENTS개를 넘으면 여러 패킷으로 나누고, count개만 보낸다
    static_assert(static_cast<int>(EventKind::BossShieldBroken) <= UINT8_MAX, "EventKind는 EventData::kind(uint8)에 담겨야 한다");
    std::vector<GameEvent> worldEvents;
    g_world.drainEvents(worldEvents);
    std::vector<S2C_EventsPacket> events;
    const int total = static_cast<int>(worldEvents.size());
    for (int start = 0; start < total; start += MAX_EVENTS) {
        S2C_EventsPacket p{};
        const int count = std::min(total - start, MAX_EVENTS);
        for (int i = 0; i < count; ++i) {
            const GameEvent& e = worldEvents[start + i];
            EventData& d = p.events[i];
            d.kind = static_cast<uint8_t>(e.kind);
            d.slot = -1;   // 누가 일으켰는지: World 사건에 자리가 없어 -1
            d.x = e.pos.x;
            d.y = e.pos.y;
            d.z = e.pos.z;
        }
        p.count = static_cast<uint8_t>(count);
        p.header = { static_cast<uint16_t>(sizeof(PacketHeader) + sizeof(p.count) + count * sizeof(EventData)), S2C_EVENTS };
        events.push_back(p);
    }

    // 보낼 소켓: 잠금 안에서는 소켓만 꺼내고 보내기는 밖에서 한다
    SOCKET socks[MAX_PLAYERS];
    clientsMutex.lock();
    for (int slot = 0; slot < MAX_PLAYERS; ++slot) socks[slot] = g_clients[slot] ? g_clients[slot]->sock : INVALID_SOCKET;
    clientsMutex.unlock();

    for (int slot = 0; slot < MAX_PLAYERS; ++slot) {
        if (!snapshot.players[slot].joined) continue;
        bool sent = SendPacket(socks[slot], reinterpret_cast<const char*>(&snapshot), snapshot.header.size);
        for (const S2C_EventsPacket& packet : events) {
            if (!sent) break;
            sent = SendPacket(socks[slot], reinterpret_cast<const char*>(&packet), packet.header.size);
        }
        if (!sent) {   // 전송 실패 → 소켓을 막아 ClientThread가 끊김 알림을 넣게 한다 (정리는 ProcessPacket → RemoveClient)
            shutdown(socks[slot], SD_BOTH);
        }
    }
}
