#include "Server.h"
//#include "Game/World.h"
//#include <chrono>
#include <mstcpip.h>   // SIO_KEEPALIVE_VALS
#include <iostream>

std::array<std::unique_ptr<Client>, MAX_PLAYERS> g_clients;
std::mutex clientsMutex;
//World g_world;

namespace {
SOCKET      g_listenSock = INVALID_SOCKET;
std::thread g_gameLoopThread;
uint32_t    g_lastClientId = 0;   // AcceptLoop만 쓴다
}

//bool ProcessReadyPacket(World& world, int slot, const Packet& packet) {
//    if (packet.header.type != C2S_READY || packet.header.size != sizeof(C2S_ReadyPacket)) return false;
//
//    const uint8_t ready = static_cast<uint8_t>(packet.body[0]);
//    if (ready > 1) return false;
//    return world.setReady(slot, ready != 0);
//}
//
//void GameLoop() {
//    using Clock = std::chrono::steady_clock;
//    constexpr float dt = 1.0f / 30.0f;
//    const auto interval = std::chrono::duration_cast<Clock::duration>(
//        std::chrono::duration<double>(1.0 / 30.0));
//    auto nextTick = Clock::now();
//    std::vector<Input> inputs;
//
//    while (true) {
//        nextTick += interval;
//        std::this_thread::sleep_until(nextTick);
//        PopInputs(inputs);
//        for (const Input& input : inputs) {
//            if (input.disconnected) g_world.leavePlayer(input.slot);
//            else ProcessPacket(input.slot, input.packet);
//        }
//        g_world.tick(dt);
//    }
//}

bool InitServer(uint16_t port) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WSAStartup 실패\n";
        return false;
    }

    g_listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listenSock == INVALID_SOCKET) {
        std::cerr << "socket() 실패: " << WSAGetLastError() << "\n";
        WSACleanup();
        return false;
    }

    // 서버를 껐다 바로 다시 켜도 같은 포트에 bind 되게 (bind 전에 설정)
    BOOL reuse = TRUE;
    setsockopt(g_listenSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(g_listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        std::cerr << "bind() 실패: " << WSAGetLastError() << "\n";
        closesocket(g_listenSock);
        WSACleanup();
        return false;
    }
    if (listen(g_listenSock, SOMAXCONN) == SOCKET_ERROR) {
        std::cerr << "listen() 실패: " << WSAGetLastError() << "\n";
        closesocket(g_listenSock);
        WSACleanup();
        return false;
    }

    g_gameLoopThread = std::thread(GameLoop);

    std::cout << "포트 " << port << "에서 접속 대기 (최대 " << MAX_PLAYERS << "명)\n";
    return true;
}

void AcceptLoop() {
    while (true) {
        sockaddr_in addr{};
        int addrLen = sizeof(addr);
        SOCKET sock = accept(g_listenSock, reinterpret_cast<sockaddr*>(&addr), &addrLen);
        if (sock == INVALID_SOCKET) {
            std::cerr << "accept() 실패: " << WSAGetLastError() << "\n";
            continue;
        }

        // Nagle 알고리즘을 끈다
        BOOL noDelay = TRUE;
        setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

        // 상대가 말없이 사라져도 끊김으로 감지. 기본 2시간 → 5초 조용하면 1초 간격으로 확인
        BOOL keepAlive = TRUE;
        setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&keepAlive), sizeof(keepAlive));
        tcp_keepalive ka{ 1, 5000, 1000 };   // 켜기, 첫 확인까지(ms), 확인 간격(ms)
        DWORD bytes = 0;
        WSAIoctl(sock, SIO_KEEPALIVE_VALS, &ka, sizeof(ka), nullptr, 0, &bytes, nullptr, nullptr);

        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip));
        const int port = ntohs(addr.sin_port);

        // 빈 자리에 넣고 수신 스레드도 잠금 안에서 시작한다
        // (목록에 넣은 Client는 GameLoop의 RemoveClient도 만지므로 잠금 밖에서 고치지 않는다)
        Client* client = nullptr;
        int slot = -1;
        clientsMutex.lock();
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            if (g_clients[i]) continue;
            g_clients[i] = std::make_unique<Client>();
            g_clients[i]->sock = sock;
            g_clients[i]->slot = i;
            g_clients[i]->id = ++g_lastClientId;
            client = g_clients[i].get();
            client->thread = std::thread(ClientThread, client);
            slot = i;
            break;
        }
        clientsMutex.unlock();

        if (!client) {
            // 입장 거부: 결과(-1)를 보내고, 클라가 닫을 때까지 기다렸다가 닫는다
            S2C_LoginResultPacket result{ MakeHeader<S2C_LoginResultPacket>(S2C_LOGIN_RESULT), -1 };
            SendPacket(sock, reinterpret_cast<const char*>(&result), sizeof(result));

            std::cout << "[접속 거부] " << ip << ":" << port << " 자리 없음\n";
            // 바로 닫으면 클라가 보낸 패킷(로그인 등) 때문에 RST가 나서 클라가 거부 결과를 못 받는다
            shutdown(sock, SD_SEND);
            DWORD wait = 1000;   // 1초 동안 소식이 없으면 그냥 닫는다
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
            char buf[MAX_PACKET_SIZE];
            while (recv(sock, buf, sizeof(buf), 0) > 0) {}   // 받은 건 버린다
            closesocket(sock);
            continue;
        }

        std::cout << "[접속] " << ip << ":" << port << " → 자리 " << slot << "\n";
    }
}
