#include "GameServer.h"
#include <cmath>
#include <cstring>
#include <iostream>

World g_world;
char g_nicknames[MAX_PLAYERS][NAME_SIZE] = {};

// 입력 큐에서 꺼낸 순서대로 불린다
// 종류별 크기는 ClientThread가 이미 확인했으므로 그 종류로 읽는다
void ProcessPacket(int slot, const Packet& packet) {
    // 로그인 전에는 로그인·끊김 알림만 받는다
    const uint8_t type = packet.header.type;
    if (type != C2S_LOGIN && type != PKT_DISCONNECT && !g_world.playerInput(slot)) {
        std::cout << "[로그인 전 패킷 무시] 자리 " << slot << " 종류 " << static_cast<int>(type) << "\n";
        return;
    }

    switch (type) {
    case PKT_DISCONNECT:   // 끊김 알림 → 연결 정리
        // 알림은 연결마다 ClientThread가 마지막에 한 번만 넣으므로 그 자리의 지금 연결이다
        RemoveClient(slot);
        break;

    case C2S_LOGIN: {   // 로그인: 닉네임 정리 후 자리 배정, 입장 결과 보내기
        const auto& p = reinterpret_cast<const C2S_LoginPacket&>(packet);
        if (g_world.playerInput(slot)) {   // 이미 들어온 자리: 닉네임·자리 그대로
            std::cout << "[중복 로그인 무시] 자리 " << slot << "\n";
            break;
        }

        // 실패면 slot -1 (이태형 입장 거부 11/26). 클라는 받으면 연결을 닫는다
        S2C_LoginResultPacket result{ { static_cast<uint16_t>(sizeof(S2C_LoginResultPacket)), S2C_LOGIN_RESULT }, -1 };
        if (g_world.phase() != Phase::Title) {   // 게임 중에는 입장 불가
            std::cout << "[로그인 실패] 자리 " << slot << " 게임 중\n";
        } else if (!g_world.joinPlayer(slot)) {
            std::cout << "[로그인 실패] 자리 " << slot << "\n";
        } else {
            char name[NAME_SIZE] = {};
            std::memcpy(name, p.nickname, NAME_SIZE - 1);   // 끝 널 보장
            if (name[0] == '\0') {   // 비면 PlayerN
                std::memcpy(name, "Player", 6);
                name[6] = static_cast<char>('1' + slot);
            }
            std::memcpy(g_nicknames[slot], name, NAME_SIZE);
            std::cout << "[로그인] 자리 " << slot << " " << name << "\n";
            result.slot = static_cast<int8_t>(slot);   // 배정한 자리 번호
        }

        // 잠금 안에서는 소켓만 꺼내고 보내기는 밖에서 한다
        SOCKET sock = INVALID_SOCKET;
        clientsMutex.lock();
        if (g_clients[slot]) sock = g_clients[slot]->sock;
        clientsMutex.unlock();
        SendPacket(sock, reinterpret_cast<const char*>(&result), sizeof(result));
        break;
    }

    case C2S_READY: {   // 준비 반영 (안병규 11/12)
        const auto& p = reinterpret_cast<const C2S_ReadyPacket&>(packet);
        if (p.ready <= 1) g_world.setReady(slot, p.ready != 0);
        break;
    }

    case C2S_AIM: {   // 시선 반영 (안병규 11/17)
        const auto& p = reinterpret_cast<const C2S_AimPacket&>(packet);
        if (std::isfinite(p.yaw) && std::isfinite(p.pitch)) g_world.setAim(slot, p.yaw, p.pitch);
        break;
    }

    case C2S_FIRE: {   // 발사 판정·먼저 맞힌 점수 (안병규 11/19)
        const auto& p = reinterpret_cast<const C2S_FirePacket&>(packet);
        if (std::isfinite(p.yaw) && std::isfinite(p.pitch)) {
            g_world.setAim(slot, p.yaw, p.pitch);
            g_world.fire(slot);
        }
        break;
    }

    case C2S_TRIGGER: {   // 누르기 반영: Tracking·보호막 (안병규 11/23)
        const auto& p = reinterpret_cast<const C2S_TriggerPacket&>(packet);
        if (p.held <= 1 && std::isfinite(p.yaw) && std::isfinite(p.pitch)) {
            g_world.setAim(slot, p.yaw, p.pitch);
            g_world.setTrigger(slot, p.held != 0);
        }
        break;
    }

    case C2S_SKIP:   // 단계 넘기기 (시연용)
        std::cout << "[넘기기] 자리 " << slot << "\n";
        g_world.skipPhase();
        break;

    default:
        std::cout << "[알 수 없는 패킷] 자리 " << slot << " 종류 " << static_cast<int>(type) << "\n";
        break;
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

    // 스레드가 끝난 뒤 자리를 비운다: 이 연결이 넣은 입력은 끊김 알림 앞에서 모두 처리됐다
    std::unique_ptr<Client> client;
    clientsMutex.lock();
    client = std::move(g_clients[slot]);
    clientsMutex.unlock();
    std::cout << "[퇴장] 자리 " << slot << "\n";
}
