// 서버: 클라마다 하나씩 도는 수신 스레드 (이태형)
#include "Server.h"
#include "Net/RecvPacket.h"
#include <iostream>

void ClientThread(Client* client) {
    // 소켓·자리는 복사해 두고 client는 다시 읽지 않는다 (RemoveClient가 지운 뒤 접근 방지)
    const SOCKET sock = client->sock;
    const int slot = client->slot;

    Packet packet;
    while (RecvPacket(sock, packet)) {
        // 종류별 크기가 다른 패킷은 버린다
        size_t expected = 0;   // 모르는 종류는 0
        switch (packet.header.type) {
        case C2S_LOGIN:   expected = sizeof(C2S_LoginPacket);   break;
        case C2S_READY:   expected = sizeof(C2S_ReadyPacket);   break;
        case C2S_AIM:     expected = sizeof(C2S_AimPacket);     break;
        case C2S_FIRE:    expected = sizeof(C2S_FirePacket);    break;
        case C2S_TRIGGER: expected = sizeof(C2S_TriggerPacket); break;
        case C2S_SKIP:    expected = sizeof(C2S_SkipPacket);    break;
        }
        if (packet.header.size != expected) {
            std::cout << "[잘못된 패킷] 자리 " << slot << " 종류 " << int(packet.header.type)
                << " " << packet.header.size << "B\n";
            continue;
        }
        // 받은 패킷 → 입력 큐(꺼내서 처리하는 건 GameLoop)
        Input input;
        input.slot = slot;
        input.packet = packet;
        PushInput(input);
    }
    std::cout << "[끊김] 자리 " << slot << "\n";

    // 끊김 알림 → 입력 큐 (이태형). 정리는 GameLoop의 RemoveClient
    Input notice;
    notice.slot = slot;
    notice.packet.header = { static_cast<uint16_t>(sizeof(PacketHeader)), PKT_DISCONNECT };
    PushInput(notice);
}