#include "Scene/SceneCommon.h"
#include "Game/AimMath.h"
#include "Core/App.h"
#include "Core/Palette.h"
#include "Snapshot.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <iostream>

namespace {
constexpr float kOtherGunScale = 3.0f;   // 멀리서도 보이게 키운 다른 사람 총
const glm::vec3 kPlayerColor[MAX_PLAYERS] = {             // 자리별 총 색
    { 1.0f, 0.55f, 0.1f }, { 0.4f, 1.0f, 0.3f }, { 0.85f, 0.45f, 1.0f }
};
} // namespace

namespace scene {

std::string format(const char* fmt, ...) {
    char buf[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return buf;
}

glm::vec3 seatEye(int slot) {
    return aim::seatEye(slot);
}

int mySlot(App& app) {
    const NetSession* net = app.net();
    return net && net->slot() >= 0 ? net->slot() : 0;
}

glm::vec3 myEye(App& app) {
    return seatEye(mySlot(app));
}

void updateLook(App& app) {
    const glm::vec2 d = app.input().lookDelta();
    Camera& cam = app.camera();
    if (d.x != 0.0f || d.y != 0.0f) cam.addLook(d.x, d.y);
    // 위치: 1인 모드는 자리 0 (App), 네트워크 모드는 입장 결과로 받은 내 자리 (ProcessServerPacket)
    if (!app.net()) app.world().setAim(cam.yaw(), cam.pitch());
    // 네트워크 모드의 시선 전송은 App::frame의 SendAim (안병규)
}

void handleCommonKeys(App& app, bool allowSettings) {
    InputManager& in = app.input();
    Settings& st = app.settings();
    if (in.keyPressed('q')) {
        app.quit();
        return;
    }
    // 대기실과 첫 카운트다운에서 R로 준비/해제한다.
    if (in.keyPressed('r') && app.net()) {
        NetSession& net = *app.net();
        const Snapshot& s = net.snapshot();
        const int slot = net.slot();
        const bool canReady = s.phase == Phase::Title ||
                              (s.phase == Phase::RoundIntro && s.roundIndex == 0);
        if (net.state() == NetSession::State::LoggedIn && slot >= 0 && slot < MAX_PLAYERS &&
            s.players[slot].joined && canReady) {
            net.SendReady(!s.players[slot].ready);
        }
    }
    // N: 지금 단계 넘기기 (시연용, 진행 중인 라운드는 통과로 본다)
    if (in.keyPressed('n')) {
        if (NetSession* net = app.net()) {
            if (net->snapshot().phase != Phase::Title) net->SendSkip();
        } else {
            app.world().skipPhase();
        }
    }
    if (in.keyPressed('m')) {
        st.infoTimer = 3.0f;
        std::cout << "조준점: " << st.colorName() << " / " << st.shapeName() << "\n";
    }
    if (!allowSettings) return;   // 게임 중에는 변경 불가
    if (in.keyPressed('2')) {
        st.cycleColor();
        st.infoTimer = 3.0f;
        std::cout << "조준점 색: " << st.colorName() << "\n";
    }
    if (in.keyPressed('3')) {
        st.cycleShape();
        st.infoTimer = 3.0f;
        std::cout << "조준점 모양: " << st.shapeName() << "\n";
    }
}

void drawWorld(App& app, float bossFlash) {
    Renderer& r = app.renderer();
    const Snapshot& s = app.session().snapshot();

    r.beginFrame(app.camera());
    r.drawRoom();

    // 표적
    for (const TargetState& t : s.targets) {
        r.drawSphere(t.pos, t.radius, t.progress > 0.0f ? palette::kTracked : palette::kTarget);
    }

    // 보스
    const BossState& boss = s.boss;
    if (boss.alive) {
        const glm::vec3 base = boss.shield ? palette::kShield : palette::kBoss;
        const glm::vec3 color = glm::mix(base, palette::kWhite, std::clamp(bossFlash, 0.0f, 1.0f));
        r.drawSphere(boss.pos, boss.radius, color);
    }

    // 다른 플레이어: 자리의 총 (네트워크 모드, 스냅샷의 yaw·pitch)
    if (const NetSession* net = app.net()) {
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            const PlayerState& p = s.players[i];
            if (!p.joined || i == net->slot()) continue;
            const glm::vec3 eye = seatEye(i);
            const glm::vec3 front = aim::direction(p.yaw, p.pitch);
            glm::mat4 eyeToWorld = glm::inverse(glm::lookAt(eye, eye + front, glm::vec3(0.0f, 1.0f, 0.0f)));
            eyeToWorld = glm::scale(eyeToWorld, glm::vec3(kOtherGunScale));
            r.drawGunWorld(eyeToWorld, glm::mix(palette::kWhite, kPlayerColor[i], 0.5f));
        }
    }

    // 파편
    for (const auto& p : app.debris().pieces()) {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), p.pos);
        m = glm::rotate(m, glm::radians(p.rot.x), glm::vec3(1, 0, 0));
        m = glm::rotate(m, glm::radians(p.rot.y), glm::vec3(0, 1, 0));
        m = glm::rotate(m, glm::radians(p.rot.z), glm::vec3(0, 0, 1));
        m = glm::scale(m, glm::vec3(p.size));
        r.drawCube(m, p.color);
    }

    // 따라가는 표적 위 타이머 바
    for (const TargetState& t : s.targets) {
        if (t.progress <= 0.0f) continue;
        const float done = std::min(1.0f, t.progress / cfg::kTrackHoldTime);
        const glm::vec3 pos = t.pos + glm::vec3(0.0f, t.radius + 0.3f, 0.0f);
        r.drawBar3D(pos, t.radius * 2.0f, 0.1f, 1.0f - done, glm::vec3(done, 1.0f - done, 0.0f));
    }

    r.drawGunFirstPerson(palette::kGun);
}

void drawCrosshair(App& app) {
    const Settings& st = app.settings();
    app.renderer().drawCrosshair(st.shape == CrosshairShape::Circle, st.colorVec());
}

void drawInfoOverlay(App& app) {
    const Settings& st = app.settings();
    if (st.infoTimer <= 0.0f) return;
    Renderer& r = app.renderer();
    const float cx = r.width() / 2.0f;
    const float y = r.height() / 2.0f + 120.0f;
    r.drawTextCentered(cx, y, format("Crosshair Color: %s", st.colorName()), palette::kWhite);
    r.drawTextCentered(cx, y - 30.0f, format("Crosshair Shape: %s", st.shapeName()), palette::kWhite);
}

void drawHint(App& app, const std::string& text) {
    Renderer& r = app.renderer();
    r.drawRect(0.0f, 0.0f, (float)r.width(), 30.0f, glm::vec4(0.0f, 0.0f, 0.0f, 0.5f));
    r.drawTextCentered(r.width() / 2.0f, 10.0f, text, palette::kGray, Font::Small);
}

void drawPanel(App& app, float x, float y, float w, float h, float alpha) {
    app.renderer().drawRect(x, y, w, h, glm::vec4(0.0f, 0.0f, 0.0f, alpha));
}

} // namespace scene
