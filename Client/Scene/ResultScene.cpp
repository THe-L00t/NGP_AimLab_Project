#include "Scene/ResultScene.h"
#include "Core/App.h"
#include "Core/Palette.h"
#include "Scene/SceneCommon.h"
#include "Scene/TitleScene.h"
#include "Snapshot.h"
#include <cmath>
#include <iostream>

void ResultScene::onEnter(App& app) {
    const Snapshot& s = app.session().snapshot();
    std::cout << "===== 최종 결과: "
        << (s.failedRound < 0 ? std::string("모두 통과") : "라운드 " + std::to_string(s.failedRound + 1) + " 실패")
        << " · 점수 " << s.score << " =====\n";
    std::cout << "  라운드별: " << s.roundScore[0] << " / " << s.roundScore[1] << " / " << s.roundScore[2] << "\n";
}

void ResultScene::update(App& app, float) {
    const Snapshot& s = app.session().snapshot();
    if (s.phase == Phase::Title) {
        app.scenes().change(std::make_unique<TitleScene>());
        return;
    }
    scene::updateLook(app);
    scene::handleCommonKeys(app, true);
}

void ResultScene::render(App& app) {
    Renderer& r = app.renderer();
    const Snapshot& s = app.session().snapshot();
    scene::drawWorld(app);
    r.begin2D();

    const float cx = r.width() / 2.0f, cy = r.height() / 2.0f;
    const bool net = app.net() != nullptr;
    const float pw = 520.0f, ph = net ? 440.0f : 300.0f;
    const float left = cx - pw / 2.0f;
    scene::drawPanel(app, left, cy - ph / 2.0f, pw, ph, 0.7f);

    float y = cy + ph / 2.0f - 45.0f;
    const bool allClear = s.failedRound < 0;
    if (allClear) {
        r.drawTextCentered(cx, y, "ALL CLEAR", palette::kGreen, Font::Large);
    } else {
        const int fr = s.failedRound;
        r.drawTextCentered(cx, y, scene::format("FAILED AT ROUND %d - %s", fr + 1, roundName(kRoundOrder[fr])),
                           palette::kRed, Font::Large);
    }
    y -= 40.0f;
    r.drawTextCentered(cx, y, scene::format("SCORE  %d", s.score), palette::kWhite, Font::Large);
    y -= 45.0f;

    // 라운드별 점수
    for (int rr = 0; rr < cfg::kRoundCount; ++rr) {
        const bool played = allClear || rr <= s.failedRound;
        r.drawText(left + 130.0f, y, scene::format("R%d  %s", rr + 1, roundName(kRoundOrder[rr])), palette::kGray);
        r.drawText(left + 360.0f, y, played ? scene::format("%d", s.roundScore[rr]) : std::string("-"),
                   played ? palette::kWhite : palette::kGray);
        y -= 30.0f;
    }

    // 개인 기여도·MVP (네트워크 모드). 계산은 서버 World::contribution·mvpSlot과 같다
    if (net) {
        y -= 10.0f;
        int mvp = -1, best = 0;
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            if (s.players[i].joined && s.players[i].hits > best) { best = s.players[i].hits; mvp = i; }
        }
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            const PlayerState& p = s.players[i];
            if (!p.joined) continue;
            const float pct = s.score > 0 ? 100.0f * p.hits / s.score : 0.0f;
            const bool me = app.net()->slot() == i;
            r.drawText(left + 70.0f, y, scene::format("P%d  %s%s", i + 1, p.nickname.c_str(), me ? " (YOU)" : ""),
                       me ? palette::kYellow : palette::kGray);
            r.drawText(left + 300.0f, y, scene::format("%d  (%.0f%%)", p.hits, pct), palette::kWhite);
            if (i == mvp) r.drawText(left + 430.0f, y, "MVP", palette::kYellow);
            y -= 30.0f;
        }
    }

    y -= 15.0f;
    const int sec = (int)std::ceil(s.phaseTimeLeft);
    r.drawTextCentered(cx, y, scene::format("Back to title in %d", sec < 1 ? 1 : sec), palette::kGray);

    scene::drawCrosshair(app);
    scene::drawInfoOverlay(app);
    scene::drawHint(app, "2: crosshair color    3: crosshair shape    M: info    Esc: release mouse    Q: quit");
}
