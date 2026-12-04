#include "Scene/TitleScene.h"
#include "Game/AimMath.h"
#include "Core/App.h"
#include "Core/Palette.h"
#include "Scene/GameScene.h"
#include "Scene/SceneCommon.h"
#include "Snapshot.h"
#include <iostream>

namespace {
constexpr size_t kMaxNameLength = 12;   // 닉네임 최대 12자 (Protocol.h NAME_SIZE 주석)

// 대기실 (네트워크 모드): 로그인 화면, 자리별 닉네임·준비
void drawLobby(App& app, const std::string& name, bool loginSent) {
    Renderer& r = app.renderer();
    const NetSession& net = *app.net();
    const float cx = r.width() / 2.0f;
    const float cy = r.height() / 2.0f;

    // 로그인 화면: 서버 접속 → 닉네임 입력 → Enter로 입장 요청, 실패하면 안내 후 다시 입력
    const NetSession::State st = net.state();
    if (st == NetSession::State::Connecting || (st == NetSession::State::Connected && loginSent)) {
        r.drawTextCentered(cx, cy + 72.0f, st == NetSession::State::Connecting ? "Connecting to server..." : "Joining...",
                           palette::kGray);
        return;
    }
    if (st != NetSession::State::LoggedIn) {
        if (st == NetSession::State::Failed) {
            r.drawTextCentered(cx, cy + 72.0f, "Could not join the server (no seat, game in progress or no answer)", palette::kRed);
        } else if (st == NetSession::State::Disconnected) {
            r.drawTextCentered(cx, cy + 72.0f, "Disconnected from server", palette::kRed);
        } else {
            r.drawTextCentered(cx, cy + 72.0f, "Enter your nickname", palette::kGreen);
        }
        scene::drawPanel(app, cx - 260.0f, cy - 40.0f, 520.0f, 70.0f, 0.6f);
        r.drawTextCentered(cx, cy - 5.0f, scene::format("Nickname: %s_", name.c_str()), palette::kYellow);
        r.drawTextCentered(cx, cy - 30.0f, "Press Enter to join", palette::kGray, Font::Small);
        return;
    }

    const Snapshot& s = net.snapshot();
    int ready = 0;
    for (const PlayerState& p : s.players) {
        if (p.joined && p.ready) ++ready;
    }
    r.drawTextCentered(cx, cy + 72.0f, scene::format("Ready %d / %d    Press R when ready", ready, s.requiredPlayers),
                       palette::kGreen);

    // 자리별 닉네임·준비
    scene::drawPanel(app, cx - 260.0f, cy - 90.0f, 520.0f, 125.0f, 0.6f);
    float y = cy + 5.0f;
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        const PlayerState& p = s.players[i];
        const bool me = i == net.slot();
        r.drawText(cx - 220.0f, y, scene::format("P%d  %s%s", i + 1, p.joined ? p.nickname.c_str() : "-", me ? "  (YOU)" : ""),
                   me ? palette::kYellow : palette::kWhite);
        if (p.joined) {
            r.drawText(cx + 120.0f, y, p.ready ? "READY" : "WAITING", p.ready ? palette::kGreen : palette::kGray);
        }
        y -= 32.0f;
    }
}
} // namespace

void TitleScene::onEnter(App& app) {
    float yaw = 0.0f, pitch = 0.0f;
    aim::lookAngles(scene::myEye(app), aim::arenaCenter(), yaw, pitch);
    app.camera().setAngles(yaw, pitch);
    if (app.net()) name_ = app.net()->nickname().substr(0, kMaxNameLength);
}

void TitleScene::update(App& app, float) {
    const Snapshot& s = app.session().snapshot();
    if (s.phase != Phase::Title) {
        app.scenes().change(std::make_unique<GameScene>());
        return;
    }

    scene::updateLook(app);
    if (app.net() && app.net()->state() != NetSession::State::LoggedIn) {
        updateLogin(app);   // 닉네임 입력 중에는 글자 키를 단축키로 쓰지 않는다
        return;
    }
    scene::handleCommonKeys(app, true);

    if (app.input().keyPressed('r')) {
        if (!app.net()) {   // 1인 모드: 바로 시작
            app.world().start();
            std::cout << "게임 시작\n";
        }
        // 네트워크 모드의 준비/해제는 scene::handleCommonKeys에서 처리한다.
    }
}

// 로그인 화면 (이태형 11/25 재접속 포함): 닉네임 입력, Enter로 입장 요청
// 입장 실패·끊김이면 Enter로 같은 서버에 다시 접속한 뒤 입장 요청한다
void TitleScene::updateLogin(App& app) {
    NetSession& net = *app.net();
    const NetSession::State st = net.state();
    if (st == NetSession::State::Connected && reconnecting_) {   // 다시 접속됨 → 바로 입장 요청
        reconnecting_ = false;
        loginSent_ = true;
        net.SendLogin(name_.c_str());
        return;
    }
    if (st == NetSession::State::Connecting || (st == NetSession::State::Connected && loginSent_)) return;

    for (const char c : app.input().typedText()) {
        if (c == '\b') {
            if (!name_.empty()) name_.pop_back();
        } else if (c == '\r') {
            if (name_.empty()) continue;
            if (st == NetSession::State::Connected) {
                loginSent_ = true;
                net.SendLogin(name_.c_str());
            } else if (!net.ip().empty()) {   // Failed·Disconnected
                std::cout << "[재접속] " << net.ip() << ":" << SERVER_PORT << "\n";
                reconnecting_ = true;
                loginSent_ = false;
                net.StartNetwork(net.ip().c_str(), SERVER_PORT);
            }
            return;
        } else if (c >= 0x20 && c <= 0x7E && name_.size() < kMaxNameLength) {
            name_ += c;
        }
    }
}

void TitleScene::render(App& app) {
    Renderer& r = app.renderer();
    scene::drawWorld(app);

    r.begin2D();
    const float cx = r.width() / 2.0f;
    const float cy = r.height() / 2.0f;
    scene::drawPanel(app, cx - 260.0f, cy + 50.0f, 520.0f, 170.0f, 0.6f);
    r.drawTextCentered(cx, cy + 175.0f, "AIMLAB", palette::kYellow, Font::Large);
    r.drawTextCentered(cx, cy + 148.0f, "Aim trainer", palette::kGray, Font::Small);
    r.drawTextCentered(cx, cy + 110.0f, "1. SHOOTING    2. TRACKING    3. BOSS", palette::kWhite);
    if (app.net()) {
        drawLobby(app, name_, loginSent_);
    } else {
        r.drawTextCentered(cx, cy + 72.0f, "Press R to start", palette::kGreen);
    }

    scene::drawCrosshair(app);
    scene::drawInfoOverlay(app);
    // 로그인 화면에서는 글자 키가 입력이므로 Enter만 알려 준다
    if (app.net() && app.net()->state() != NetSession::State::LoggedIn) {
        scene::drawHint(app, "Enter: join    Backspace: erase    Esc: release mouse");
        return;
    }
    const char* key = app.net() ? "R: ready" : "R: start";
    scene::drawHint(app, scene::format("%s    2: crosshair color    3: crosshair shape    M: info    Esc: release mouse    Q: quit", key));
}
