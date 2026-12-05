#pragma once
// 서버 접속 Session
#include "Session.h"
#include "Snapshot.h"
#include "Net/Protocol.h"
#include "Render/Camera.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class NetSession : public Session {
public:
    // Failed: 접속·입장 실패, Disconnected: 접속한 뒤 서버와 끊김
    enum class State { Connecting, Connected, LoggedIn, Failed, Disconnected };

    NetSession(std::string nickname, Camera& camera);
    ~NetSession() override;

    const Snapshot& snapshot() const override { return snapshot_; }
    void drainEvents(std::vector<GameEvent>& out) override;   // 받은 사건 (Main)

    // ---- 이태형 (NetSession.cpp · PacketQueue.cpp) ----
    bool StartNetwork(const char* ip, uint16_t port);   // 재접속에도 사용
    void CloseNetwork();
    void ProcessServerPacket();   // 매 프레임 패킷 큐를 꺼내 로그인 결과·스냅샷·사건·끊김 반영 (Main)

    State state() const { return state_; }
    int slot() const { return slot_; }                  // 내 자리 (0~2), 입장 전 -1
    const std::string& ip() const { return ip_; }       // 접속한 서버 주소 (재접속용)
    const std::string& nickname() const { return nickname_; }   // 로그인 화면에 미리 채울 닉네임 (실행 인수, 이후 마지막 입장 요청)
    // ---- 안병규 (NetSend.cpp) ----
    void SendLogin(const char* nickname);   // 로그인 화면에서 Enter (Main)
    void SendReady(bool ready);
    void SendAim(float yaw, float pitch);
    void SendFire(float yaw, float pitch);
    void SendTrigger(bool held, float yaw, float pitch);
    void SendSkip();   // N: 단계 넘기기 (시연용)

private:
    std::string nickname_;
    Snapshot snapshot_;
    Camera& camera_;   // 내 자리 위치로 시점 설정 (Main)

    // ---- 이태형 ----
    void RecvThread();
    void PushPacket(const Packet& packet);       // 패킷 큐에 넣기 (RecvThread)
    void PopPackets(std::vector<Packet>& out);   // 패킷 큐를 통째로 꺼내기 (Main)

    std::string ip_;
    uint16_t port_ = 0;
    bool wsaReady_ = false;
    int slot_ = -1;   // 입장 결과로 받은 내 자리 (Main만 씀)
    std::chrono::steady_clock::time_point joinDeadline_{};   // 입장 결과를 기다리는 끝 시각, 입장 요청 때 정함 (Main만 씀)

    // RecvThread가 만든 소켓을 Main이 보내기·닫기에 쓴다. 막힌 connect·recv를 Main이 닫아 깨워야 해서 atomic
    std::atomic<uintptr_t> sock_{ ~uintptr_t(0) };  // SOCKET, ~0 = INVALID_SOCKET
    std::atomic<bool> closing_{ false };            // CloseNetwork 중: RecvThread가 끊김을 알리지 않는다
    State state_ = State::Connecting;   // Main만 바꾼다 (RecvThread는 패킷 큐에 표시만 넣는다)
    std::thread recvThread_;

    std::mutex packetMutex_;        // packets_ 보호
    std::vector<Packet> packets_;   // 클라 패킷 큐: RecvThread가 넣고 Main이 꺼낸다

    // 받은 사건 큐: Main이 넣고(ProcessServerPacket) 화면이 꺼낸다. 스레드 사이 잠금은 패킷 큐가 맡는다
    std::vector<GameEvent> events_;

    // ---- 안병규 ----
    std::chrono::steady_clock::time_point nextAimSend_{};
    float lastAimYaw_ = 0.0f;
    float lastAimPitch_ = 0.0f;
    bool aimSent_ = false;
};
