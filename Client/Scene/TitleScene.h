#pragma once
// 시작 화면: 1인 모드 R 시작, 네트워크 모드 로그인 화면(닉네임·Enter)·대기실(R 준비)
#include "Scene/Scene.h"
#include <string>

class TitleScene : public Scene {
public:
    void onEnter(App& app) override;
    void update(App& app, float dt) override;
    void render(App& app) override;
    const char* name() const override { return "Title"; }

private:
    void updateLogin(App& app);   // 닉네임 입력, Enter로 입장 요청·재접속

    std::string name_;            // 입력 중인 닉네임
    bool loginSent_ = false;      // 이번 접속에서 입장 요청을 보냈나
    bool reconnecting_ = false;   // 다시 접속되면 바로 입장 요청
};
