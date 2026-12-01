#pragma once
// 프로그램 뼈대: GLUT 창·메인 루프, 각 시스템 소유
#include "Core/Settings.h"
#include "Effects/DebrisSystem.h"
#include "Game/GameTypes.h"
#include "Game/World.h"
#include "Input/InputManager.h"
#include "LocalSession.h"
#include "NetSession.h"
#include "Render/Camera.h"
#include "Render/Renderer.h"
#include "Scene/SceneManager.h"
#include <chrono>
#include <memory>
#include <vector>

class App {
public:
    int run(int argc, char** argv);
    void quit();
    void fire() {
        if (net_) net_->SendFire(camera_.yaw(), camera_.pitch());
        else world_.fire();
    }

    void setTrigger(bool held) {
        if (net_) net_->SendTrigger(held, camera_.yaw(), camera_.pitch());
        else world_.setTrigger(held);
    }

    InputManager& input() { return input_; }
    Renderer& renderer() { return renderer_; }
    World& world() { return world_; }
    // 네트워크 모드면 받은 스냅샷, 1인 모드면 LocalSession
    Session& session() { return net_ ? static_cast<Session&>(*net_) : session_; }
    NetSession* net() { return net_.get(); }   // 1인 모드면 nullptr
    Camera& camera() { return camera_; }
    DebrisSystem& debris() { return debris_; }
    Settings& settings() { return settings_; }
    SceneManager& scenes() { return scenes_; }
    const std::vector<GameEvent>& frameEvents() const { return frameEvents_; }

private:
    static void displayCallback();
    static void reshapeCallback(int w, int h);
    static void timerCallback(int);
    static void closeCallback();

    void frame();
    void render();
    void handleEvents();
    void releaseGraphics();

    static App* s_app;

    InputManager input_;
    Renderer renderer_;
    World world_;
    LocalSession session_{ world_ };
    std::unique_ptr<NetSession> net_;
    Camera camera_;
    DebrisSystem debris_;
    Settings settings_;
    SceneManager scenes_;
    std::vector<GameEvent> frameEvents_;

    std::chrono::steady_clock::time_point lastTime_;
    bool quitting_ = false;
    bool graphicsReleased_ = false;
};
