// 클라 패킷 큐: RecvThread가 넣고 Main(update)이 꺼낸다 (이태형)
// 잠금 안에서는 넣기·꺼내기만 한다
#include "NetSession.h"

void NetSession::PushPacket(const Packet& packet) {
    packetMutex_.lock();
    packets_.push_back(packet);
    packetMutex_.unlock();
}

void NetSession::PopPackets(std::vector<Packet>& out) {
    out.clear();
    packetMutex_.lock();
    out.swap(packets_);   // 통째로 바꿔치기: 잠금을 짧게 잡는다
    packetMutex_.unlock();
}
