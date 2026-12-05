#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>   // SIO_KEEPALIVE_VALS
#include "NetSession.h"
#include "Net/RecvPacket.h"
#include "Net/SendPacket.h"
#include "Net/SocketOption.h"
#include "Game/AimMath.h"
#include <cmath>
#include <cstring>
#include <iostream>

#pragma comment(lib, "ws2_32.lib")

namespace {
// RecvThread가 패킷 큐에 넣는 접속 상태 표시 (PacketType에 0은 없다). 본문 첫 바이트가 종류
// 상태는 Main만 바꾸고 RecvThread는 큐에 넣기만 한다 (동기화 표: 클라 패킷 큐)
constexpr uint8_t kNetNotice = 0;
enum NoticeKind : uint8_t { kConnected, kConnectFailed, kRecvEnded };

// 접속한 뒤 입장 결과를 기다리는 시간
constexpr auto kJoinTimeout = std::chrono::seconds(5);
}

NetSession::NetSession(std::string nickname, Camera& camera)
    : nickname_(std::move(nickname)), camera_(camera) {
}

NetSession::~NetSession() {
    CloseNetwork();
}

// 받아 둔 사건을 화면에 넘기고 비운다 (Main)
void NetSession::drainEvents(std::vector<GameEvent>& out) {
    out.insert(out.end(), events_.begin(), events_.end());
    events_.clear();
}

// 매 프레임 (Main): RecvThread가 넣어 둔 패킷을 통째로 꺼내 종류별로 반영한다
// Main 스레드에서만 불리므로 snapshot_·events_에는 잠금이 없다 (잠금은 패킷 큐가 맡는다)
void NetSession::ProcessServerPacket() {
    std::vector<Packet> packets;
    PopPackets(packets);

    for (const Packet& packet : packets) {
        switch (packet.header.type) {
        case S2C_LOGIN_RESULT: {   // 입장 결과 반영
            if (packet.header.size != sizeof(S2C_LoginResultPacket)) {
                std::cout << "[크기 오류] 입장 결과 " << packet.header.size << "B\n";
                break;
            }
            if (state_ != State::Connected) {   // 입장 결과는 한 번만 반영한다
                std::cout << "[무시] 입장 결과 (이미 받음)\n";
                break;
            }
            const auto& result = reinterpret_cast<const S2C_LoginResultPacket&>(packet);
            if (result.slot < 0) {   // 입장 거부: 자리 없음·게임 중
                std::cout << "[입장 거부] 자리가 없거나 게임 중입니다\n";
                state_ = State::Failed;
                CloseNetwork();   // 서버가 기다리지 않도록 바로 닫는다
                break;
            }
            slot_ = result.slot;
            state_ = State::LoggedIn;
            std::cout << "[입장] 자리 " << slot_ << "\n";

            // 내 자리 위치로 시점 설정: 서버 명중 판정도 이 자리에서 쏜 것으로 본다 (aim::seatEye)
            {
                float yaw = 0.0f, pitch = 0.0f;
                camera_.setPosition(aim::seatEye(slot_));
                aim::lookAngles(aim::seatEye(slot_), aim::arenaCenter(), yaw, pitch);
                camera_.setAngles(yaw, pitch);
            }
            break;
        }

        case S2C_SNAPSHOT: {   // 받은 스냅샷 → snapshot_ (이태형 11/16)
            if (packet.header.size != sizeof(S2C_SnapshotPacket)) {
                std::cout << "[크기 오류] 스냅샷 " << packet.header.size << "B\n";
                break;
            }
            const auto& p = reinterpret_cast<const S2C_SnapshotPacket&>(packet);
            // 화면이 배열 칸 번호로 쓰는 값이 범위 밖이면 통째로 버린다
            if (p.phase > static_cast<uint8_t>(Phase::FinalResult) || p.roundIndex >= ROUND_COUNT ||
                p.failedRound < -1 || p.failedRound >= ROUND_COUNT || p.targetCount > MAX_TARGETS) {
                std::cout << "[잘못된 스냅샷] 단계 " << int(p.phase) << " 라운드 " << int(p.roundIndex)
                          << " 실패 라운드 " << int(p.failedRound) << " 표적 " << int(p.targetCount) << "\n";
                break;
            }

            Snapshot& s = snapshot_;
            s.phase = static_cast<Phase>(p.phase);
            s.phaseTimeLeft = p.phaseTimeLeft;
            s.roundIndex = p.roundIndex;

            s.score = p.teamScore;
            for (int r = 0; r < ROUND_COUNT; ++r) s.roundScore[r] = p.roundTeamScore[r];
            s.roundGoal = p.roundGoal;
            s.roundCleared = p.roundCleared != 0;
            s.failedRound = p.failedRound;
            s.trackingRemaining = p.trackingRemaining;

            // 표적
            s.targets.clear();
            for (int i = 0; i < p.targetCount; ++i) {
                const TargetData& t = p.targets[i];
                s.targets.push_back({ glm::vec3(t.x, t.y, t.z), t.radius, t.progress });
            }

            // 보스 (크기는 늘 같아서 서버가 보내지 않는다)
            const BossData& b = p.boss;
            s.boss.alive = b.alive != 0;
            s.boss.pos = glm::vec3(b.x, b.y, b.z);
            s.boss.radius = cfg::kBossRadius;
            s.boss.hp = b.hp;
            s.boss.maxHp = b.maxHp;
            s.boss.shield = b.shield != 0;
            s.shieldsLeft = b.shieldsLeft;
            s.shieldTracked = b.shieldTracked != 0;
            s.shieldProgress = b.shieldProgress;

            // 자리별 플레이어
            s.requiredPlayers = p.requiredPlayers;
            for (int i = 0; i < MAX_PLAYERS; ++i) {
                const PlayerData& d = p.players[i];
                PlayerState& ps = s.players[i];
                ps.joined = d.joined != 0;
                ps.ready = d.ready != 0;
                char name[NAME_SIZE] = {};
                std::memcpy(name, d.nickname, NAME_SIZE - 1);   // 끝 널 보장
                ps.nickname = name;
                ps.yaw = d.yaw;
                ps.pitch = d.pitch;
                ps.trigger = d.trigger != 0;
                ps.fireCount = d.fireCount;
                ps.hits = d.hits;
                for (int r = 0; r < ROUND_COUNT; ++r) ps.roundHits[r] = d.roundHits[r];
            }
            break;
        }

        case S2C_EVENTS: {   // 받은 사건 → events_ (이태형 11/18). 개수만큼만 오므로 크기는 4 + 개수 × 14
            constexpr size_t kHeadSize = sizeof(PacketHeader) + 1;   // 헤더 + 개수
            const size_t size = packet.header.size;
            const auto& p = reinterpret_cast<const S2C_EventsPacket&>(packet);
            if (size < kHeadSize || size > sizeof(S2C_EventsPacket) ||
                p.count > MAX_EVENTS || size != kHeadSize + p.count * sizeof(EventData)) {
                std::cout << "[크기 오류] 사건 " << size << "B\n";
                break;
            }
            // 없는 종류가 섞여 있으면 통째로 버린다
            bool valid = true;
            for (int i = 0; i < p.count; ++i) {
                if (p.events[i].kind > static_cast<uint8_t>(EventKind::BossShieldBroken)) {
                    std::cout << "[잘못된 사건] 종류 " << int(p.events[i].kind) << "\n";
                    valid = false;
                    break;
                }
            }
            if (!valid) break;
            for (int i = 0; i < p.count; ++i) {
                const EventData& e = p.events[i];
                events_.push_back({ static_cast<EventKind>(e.kind), glm::vec3(e.x, e.y, e.z) });
            }
            break;
        }

        case kNetNotice: {   // RecvThread의 접속 상태 표시
            const uint8_t kind = static_cast<uint8_t>(packet.body[0]);
            if (kind == kConnected) {   // 서버 접속 → 로그인 화면 (입장 요청은 Main이 Enter로 보낸다)
                if (state_ == State::Connecting) state_ = State::Connected;
                break;
            }
            if (kind == kConnectFailed) {   // 접속 실패 표시
                if (state_ != State::Connecting) break;
                state_ = State::Failed;
                CloseNetwork();   // 끝난 RecvThread를 join한다
                break;
            }

            // 서버와 끊김 (이태형 11/23): 입장 거부처럼 이미 끝낸 접속이면 무시한다
            // 입장한 뒤 전송이 먼저 실패해 Failed가 된 경우는 끊김으로 본다 (이태형 12/2): 그대로 두면 게임 화면에 멈춘다
            const State current = state_;
            const bool sendFailedAfterJoin = current == State::Failed && slot_ >= 0;
            if (current != State::Connected && current != State::LoggedIn && !sendFailedAfterJoin) break;

            std::cout << "[끊김] 서버와 연결이 끊겼습니다\n";
            state_ = State::Disconnected;
            CloseNetwork();           // 소켓을 닫고 끝난 RecvThread를 join한다
            slot_ = -1;
            snapshot_ = Snapshot{};   // 끊긴 판의 상태는 버린다 → 화면은 대기실로 돌아간다
            camera_.setPosition(aim::seatEye(0));   // 자리가 없어졌으니 기본 자리로
            break;
        }

        default:
            std::cout << "[알 수 없는 패킷] 종류 " << int(packet.header.type) << "\n";
            break;
        }
    }

    // 입장 결과 기다리기 (이태형 11/27): 입장 요청을 보냈는데 결과가 오지 않으면
    // (서버 멈춤·다른 프로그램 등) Joining...에 묶이지 않게 실패로 보고 로그인 화면에서 다시 입장할 수 있게 한다
    if (state_ != State::Connected) return;
    if (joinDeadline_ == std::chrono::steady_clock::time_point{}) return;   // 아직 입장 요청 전 (닉네임 입력 중)
    if (std::chrono::steady_clock::now() < joinDeadline_) return;
    std::cout << "[입장 실패] 입장 결과가 오지 않습니다\n";
    state_ = State::Failed;
    CloseNetwork();   // 늦게 오는 결과는 받지 않는다
}

// 처음 접속과 재접속(이태형 11/25) 모두 여기서 한다. 이전 접속 정리(CloseNetwork)를 먼저 한다
bool NetSession::StartNetwork(const char* ip, uint16_t port) {
    const std::string address = ip;   // 재접속 때 ip가 ip_를 가리킬 수 있어 먼저 복사한다
    CloseNetwork();
    aimSent_ = false;
    nextAimSend_ = {};

    // 이전 접속에서 남은 것을 비운다. 이전 RecvThread는 위 CloseNetwork에서 끝났다
    std::vector<Packet> stale;
    PopPackets(stale);   // 꺼내지 않은 끊김 표시가 새 접속에 처리되지 않게
    slot_ = -1;
    snapshot_ = Snapshot{};
    events_.clear();
    joinDeadline_ = {};

    ip_ = address;
    port_ = port;

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cout << "WSAStartup 실패\n";
        state_ = State::Failed;
        return false;
    }
    wsaReady_ = true;

    state_ = State::Connecting;
    recvThread_ = std::thread(&NetSession::RecvThread, this);
    return true;
}

void NetSession::RecvThread() {
    // 접속 상태는 패킷 큐로 Main에 알린다
    auto notify = [this](uint8_t kind) {
        Packet notice{};
        notice.header = { static_cast<uint16_t>(sizeof(PacketHeader) + 1), kNetNotice };
        notice.body[0] = static_cast<char>(kind);
        PushPacket(notice);
    };

    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        std::cout << "socket() 실패: " << WSAGetLastError() << "\n";
        notify(kConnectFailed);
        return;
    }
    // Nagle: 테스트 설정에서만 끈다 (Net/SocketOption.h)
    if (TEST_NO_DELAY) {
        BOOL noDelay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
    }

    // 서버가 말없이 사라져도 끊김으로 감지 (이태형 12/2). 서버와 같은 값: 5초 조용하면 1초 간격으로 확인
    BOOL keepAlive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&keepAlive), sizeof(keepAlive));
    tcp_keepalive ka{ 1, 5000, 1000 };   // 켜기, 첫 확인까지(ms), 확인 간격(ms)
    DWORD bytes = 0;
    WSAIoctl(s, SIO_KEEPALIVE_VALS, &ka, sizeof(ka), nullptr, 0, &bytes, nullptr, nullptr);
    sock_ = static_cast<uintptr_t>(s);
    if (closing_) {   // CloseNetwork가 먼저 불렸으면 직접 닫는다
        const SOCKET mine = static_cast<SOCKET>(sock_.exchange(static_cast<uintptr_t>(INVALID_SOCKET)));
        if (mine != INVALID_SOCKET) closesocket(mine);
        return;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    if (inet_pton(AF_INET, ip_.c_str(), &addr.sin_addr) != 1) {
        std::cout << "잘못된 서버 주소: " << ip_ << "\n";
        notify(kConnectFailed);
        return;
    }
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        std::cout << "서버 접속 실패: " << ip_ << ":" << port_ << " (오류 " << WSAGetLastError() << ")\n";
        if (!closing_) notify(kConnectFailed);   // CloseNetwork로 직접 닫은 경우는 알리지 않는다
        return;
    }
    std::cout << "서버 접속: " << ip_ << ":" << port_ << "\n";

    notify(kConnected);

    // 수신 반복: 패킷 하나씩 받아 패킷 큐에 넣는다 (처리는 Main의 ProcessServerPacket)
    Packet packet;
    while (RecvPacket(s, packet)) {
        PushPacket(packet);
    }

    // 끊김 감지 (이태형 11/23): 서버가 닫았거나 오류. CloseNetwork로 직접 닫은 경우는 알리지 않는다
    // 패킷 큐 끝에 표시를 넣어, 먼저 받은 패킷(입장 거부 등)부터 처리되게 한다
    if (!closing_) notify(kRecvEnded);
}

// 보내기 실패는 모두 같게 처리한다: 실패 표시 → 소켓을 막아 RecvThread가 끊김을 알리게 한다
void NetSession::SendLogin(const char* nickname) {
    const size_t len = std::strlen(nickname);
    if (state_ != State::Connected || len == 0 || len >= NAME_SIZE) return;
    nickname_ = nickname;   // 재접속 때 로그인 화면에 다시 채운다
    joinDeadline_ = std::chrono::steady_clock::now() + kJoinTimeout;

    C2S_LoginPacket packet{};
    packet.header = { static_cast<uint16_t>(sizeof(C2S_LoginPacket)), C2S_LOGIN };
    std::memcpy(packet.nickname, nickname, len);

    const SOCKET sock = static_cast<SOCKET>(sock_.load());
    if (!SendPacket(sock, reinterpret_cast<const char*>(&packet), sizeof(packet))) {
        state_ = State::Failed;
        shutdown(sock, SD_BOTH);
        std::cout << "패킷 전송 실패\n";
    }
}

void NetSession::SendReady(bool ready) {
    const State current = state_;
    if (current != State::Connected && current != State::LoggedIn) return;

    C2S_ReadyPacket packet{ { static_cast<uint16_t>(sizeof(C2S_ReadyPacket)), C2S_READY }, static_cast<uint8_t>(ready) };
    const SOCKET sock = static_cast<SOCKET>(sock_.load());
    if (!SendPacket(sock, reinterpret_cast<const char*>(&packet), sizeof(packet))) {
        state_ = State::Failed;
        shutdown(sock, SD_BOTH);
        std::cout << "패킷 전송 실패\n";
    }
}

void NetSession::SendAim(float yaw, float pitch) {
    if (state_ != State::LoggedIn || !std::isfinite(yaw) || !std::isfinite(pitch)) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < nextAimSend_ || (aimSent_ && yaw == lastAimYaw_ && pitch == lastAimPitch_)) return;

    C2S_AimPacket packet{ { static_cast<uint16_t>(sizeof(C2S_AimPacket)), C2S_AIM }, yaw, pitch };
    const SOCKET sock = static_cast<SOCKET>(sock_.load());
    if (SendPacket(sock, reinterpret_cast<const char*>(&packet), sizeof(packet))) {
        aimSent_ = true;
        lastAimYaw_ = yaw;
        lastAimPitch_ = pitch;
    } else {
        state_ = State::Failed;
        shutdown(sock, SD_BOTH);
        std::cout << "패킷 전송 실패\n";
    }
    nextAimSend_ = std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(1.0 / 30.0));
}

void NetSession::SendFire(float yaw, float pitch) {
    if (state_ != State::LoggedIn || !std::isfinite(yaw) || !std::isfinite(pitch)) return;
    C2S_FirePacket packet{ { static_cast<uint16_t>(sizeof(C2S_FirePacket)), C2S_FIRE }, yaw, pitch };
    const SOCKET sock = static_cast<SOCKET>(sock_.load());
    if (SendPacket(sock, reinterpret_cast<const char*>(&packet), sizeof(packet))) {
        aimSent_ = true;
        lastAimYaw_ = yaw;
        lastAimPitch_ = pitch;
    } else {
        state_ = State::Failed;
        shutdown(sock, SD_BOTH);
        std::cout << "패킷 전송 실패\n";
    }
}

void NetSession::SendSkip() {
    if (state_ != State::LoggedIn) return;
    C2S_SkipPacket packet{ { static_cast<uint16_t>(sizeof(C2S_SkipPacket)), C2S_SKIP } };
    const SOCKET sock = static_cast<SOCKET>(sock_.load());
    if (!SendPacket(sock, reinterpret_cast<const char*>(&packet), sizeof(packet))) {
        state_ = State::Failed;
        shutdown(sock, SD_BOTH);
        std::cout << "패킷 전송 실패\n";
    }
}

void NetSession::SendTrigger(bool held, float yaw, float pitch) {
    if (state_ != State::LoggedIn || !std::isfinite(yaw) || !std::isfinite(pitch)) return;
    C2S_TriggerPacket packet{ { static_cast<uint16_t>(sizeof(C2S_TriggerPacket)), C2S_TRIGGER }, static_cast<uint8_t>(held), yaw, pitch };
    const SOCKET sock = static_cast<SOCKET>(sock_.load());
    if (SendPacket(sock, reinterpret_cast<const char*>(&packet), sizeof(packet))) {
        aimSent_ = true;
        lastAimYaw_ = yaw;
        lastAimPitch_ = pitch;
    } else {
        state_ = State::Failed;
        shutdown(sock, SD_BOTH);
        std::cout << "패킷 전송 실패\n";
    }
}

void NetSession::CloseNetwork() {
    closing_ = true;
    const SOCKET s = static_cast<SOCKET>(sock_.exchange(static_cast<uintptr_t>(INVALID_SOCKET)));
    if (s != INVALID_SOCKET) closesocket(s);   // 막힌 connect·recv를 깨운다

    if (recvThread_.joinable()) recvThread_.join();

    if (wsaReady_) {
        WSACleanup();
        wsaReady_ = false;
    }
    closing_ = false;
}
