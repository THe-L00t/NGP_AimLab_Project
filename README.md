# AimLab — 3인 네트워크 에임 트레이너 (C++ / OpenGL / Winsock)

네트워크 게임 프로그래밍 텀 프로젝트. CG 텀 프로젝트 AimLab을 TCP 3인 멀티플레이로 바꿨다.
판정·계산은 서버만 하고, 클라이언트는 입력을 보내고 받은 상태를 그린다.

## 빌드

1. `CG_Term_Project.sln`을 VS 2022 또는 VS 2026으로 연다 (툴셋 v143/v145 자동 선택, x64, C++17).
2. 솔루션 빌드 → `x64\Debug\`에 `AimLabServer.exe`, `AimLabClient.exe`, DLL, `Shaders\`, `Resources\`가 생긴다.

라이브러리(freeglut·GLEW·GLM·stb_image)는 `External/`에 들어 있다 → `External/README.md`.

## 실행

```
AimLabServer.exe [포트]          기본 포트 9000
AimLabClient.exe <서버 IP> [닉네임]  인수가 없으면 1인 모드
```

예: `AimLabClient.exe 192.168.0.12 Player1` — 서버 PC의 IPv4 주소로 접속한다 (방화벽에서 TCP 9000 허용).

## 게임 흐름

```
접속 → 로그인 화면(닉네임 입력, Enter) → 대기실(R 준비, 3명 모두 준비하면 3초 카운트다운)
  → 1라운드 Shooting (30초, 멈춘 표적 클릭)
  → 2라운드 Tracking (40초, 움직이는 표적을 누른 채 1초 따라가면 처치)
  → 3라운드 Boss     (75초, 순간이동 보스 처치. HP 2/3·1/3에서 보호막 → 누른 채 따라가 깨기)
  → 최종 결과 10초 (팀 점수·개인 기여도·MVP) → 대기실
```

- 라운드마다 팀 점수가 통과 점수를 넘겨야 다음 라운드로 간다 (라운드 결과 5초). 못 넘기면 최종 결과로 간다.
- 표적은 모두가 공유하고 먼저 맞힌 사람이 점수를 얻는다.
- 인원에 따른 수치: Shooting 표적 3 + (인원 − 1)·목표 인원 × 12, Tracking 표적 6 + (인원 − 1)·목표 인원 × 10, 보스 HP 100 × 인원 ÷ 3 (올림).
- 세 명은 맵 중앙을 둘러싼 원 위(정삼각형 꼭짓점)에 서서 중앙을 본다. 다른 플레이어는 자리의 총으로 보인다.

## 조작

| 키 | 동작 |
|---|---|
| 마우스 | 시점 |
| 좌클릭 | 사격 (Tracking·보스 보호막은 누르고 있기) |
| Enter | 닉네임으로 입장 (실패·끊김이면 재접속) |
| R | 준비 / 해제 (대기실), 1인 모드는 시작 |
| N | 단계 넘기기 (시연용) |
| 2 / 3 | 조준점 색 / 모양 (대기실·결과 화면) |
| M | 조준점 설정 표시 |
| Esc | 마우스 놓기 / 다시 잡기 |
| Q | 종료 (로그인 화면에서는 창 닫기) |

## 네트워크 구조

- TCP, 블로킹 소켓. 패킷 = 헤더 3B(크기 2 + 종류 1) + 본문, `recv(MSG_WAITALL)`로 헤더 → 본문 순서로 받는다 (`Common/Net/Protocol.h`).
- 서버 스레드: Main(접속 받기) · ClientThread × 3(받은 패킷 → 입력 큐) · GameLoop(1/30초마다 입력 처리 → 한 틱 진행 → 스냅샷·사건 전송).
- 클라 스레드: Main(그리기·보내기, 패킷 큐 반영) · RecvThread(받은 패킷 → 패킷 큐).
- 잠금: inputMutex(입력 큐) · clientsMutex(클라이언트 목록) · packetMutex(클라 패킷 큐). 게임 상태(World)는 GameLoop만 만진다.
- 소켓 옵션: SO_REUSEADDR(대기 소켓), SO_KEEPALIVE(접속 소켓, 5초 뒤 1초 간격 확인), SO_SNDTIMEO 0.2초(서버 접속 소켓), TCP_NODELAY는 테스트 설정에서만 (`Common/Net/SocketOption.h`).

## 폴더 구조

```
Server/    Server(InitServer·AcceptLoop) · ClientThread · InputQueue · GameLoop(BroadcastState) · GameServer(ProcessPacket·RemoveClient)
Client/    NetSession(StartNetwork·RecvThread·ProcessServerPacket·Send*·CloseNetwork) · PacketQueue
           Core · Scene · Render · Input · Effects · Shaders · Resources
Common/    Net(Protocol·RecvPacket·SendPacket·SocketOption), Game(World·GameConfig·AimMath) — 서버·클라가 함께 컴파일
External/  freeglut 3.6.0 · GLEW 2.2.0 · GLM 1.0.1 · stb_image 2.30 (x64)
```
