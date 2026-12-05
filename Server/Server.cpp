#include "Server.h"
#include "Net/SocketOption.h"
#include <mstcpip.h>   // SIO_KEEPALIVE_VALS
#include <iostream>

std::array<std::unique_ptr<Client>, MAX_PLAYERS> g_clients;
std::mutex clientsMutex;

namespace {
SOCKET      g_listenSock = INVALID_SOCKET;
std::thread g_gameLoopThread;
}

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

        // Nagle: 테스트 설정에서만 끈다 (Net/SocketOption.h)
        if (TEST_NO_DELAY) {
            BOOL noDelay = TRUE;
            setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
        }

        // 말없이 끊겨도 감지: 5초 조용하면 1초 간격으로 확인
        BOOL keepAlive = TRUE;
        setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&keepAlive), sizeof(keepAlive));
        tcp_keepalive ka{ 1, 5000, 1000 };   // 켜기, 첫 확인까지(ms), 확인 간격(ms)
        DWORD bytes = 0;
        WSAIoctl(sock, SIO_KEEPALIVE_VALS, &ka, sizeof(ka), nullptr, 0, &bytes, nullptr, nullptr);

        // 끊긴 클라에 보내기가 막혀 GameLoop가 멈추지 않게 (제한 시간 넘으면 실패)
        DWORD sendTimeout = SEND_TIMEOUT_MS;
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sendTimeout), sizeof(sendTimeout));

        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip));
        const int port = ntohs(addr.sin_port);

        // 빈 자리에 넣고 수신 스레드도 잠금 안에서 시작 (RemoveClient와 겹치지 않게)
        Client* client = nullptr;
        int slot = -1;
        clientsMutex.lock();
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            if (g_clients[i]) continue;
            g_clients[i] = std::make_unique<Client>();
            g_clients[i]->sock = sock;
            g_clients[i]->slot = i;
            client = g_clients[i].get();
            client->thread = std::thread(ClientThread, client);
            slot = i;
            break;
        }
        clientsMutex.unlock();

        if (!client) {
            // 자리 없음: 받을 ClientThread가 없으므로 바로 실패(-1)를 보내고 닫는다
            S2C_LoginResultPacket result{ { static_cast<uint16_t>(sizeof(S2C_LoginResultPacket)), S2C_LOGIN_RESULT }, -1 };
            SendPacket(sock, reinterpret_cast<const char*>(&result), sizeof(result));
            closesocket(sock);
            std::cout << "[접속 거부] " << ip << ":" << port << " 자리 없음\n";
            continue;
        }

        std::cout << "[접속] " << ip << ":" << port << " → 자리 " << slot << "\n";
    }
}
