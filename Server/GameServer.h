#pragma once
// 패킷 처리 (GameLoop 스레드 전용, World도 여기서만 만진다)
#include "Server.h"
#include "Game/World.h"

extern World g_world;                                  // GameLoop 스레드 전용
extern char g_nicknames[MAX_PLAYERS][NAME_SIZE];       // 자리별 닉네임 (로그인 때 정함, GameLoop 스레드 전용)

void ProcessPacket(int slot, const Packet& packet);
