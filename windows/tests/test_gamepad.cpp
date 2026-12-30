#include "../host/input/Gamepad.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace tv;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

namespace {

struct FakePad final : GamepadBackend {
    int plugs = 0;
    int unplugs = 0;
    bool plugOk = true;
    std::vector<GamepadState> reports;
    bool plug() override { ++plugs; return plugOk; }
    void submit(const GamepadState& s) override { reports.push_back(s); }
    void unplug() override { ++unplugs; }
};

// A, LT=10, RT=255, LX=-32768, LY=32767, RX=1, RY=-1
const uint8_t kPressed[16] = {0x0A, 0, 1, 0, 0x00, 0x10, 10, 255,
                              0x00, 0x80, 0xFF, 0x7F, 0x01, 0x00, 0xFF, 0xFF};
const uint8_t kGone[16] = {0x0A, 0, 0};

void testDecode() {
    GamepadFrame f;
    CHECK(decodeGamepadFrame(kPressed, sizeof(kPressed), f));
    CHECK(f.connected);
    CHECK(f.state.buttons == 0x1000);
    CHECK(f.state.leftTrigger == 10 && f.state.rightTrigger == 255);
    CHECK(f.state.leftX == -32768 && f.state.leftY == 32767);
    CHECK(f.state.rightX == 1 && f.state.rightY == -1);
    CHECK(!decodeGamepadFrame(kPressed, 15, f));
    CHECK(!decodeGamepadFrame(nullptr, 16, f));
}

void testLifecycle() {
    FakePad pad;
    {
        Gamepad gamepad(&pad, 60000);
        gamepad.handle(kPressed, sizeof(kPressed));
        gamepad.handle(kPressed, sizeof(kPressed));
        CHECK(pad.plugs == 1);
        CHECK(!pad.reports.empty() && pad.reports.back().buttons == 0x1000);
        gamepad.neutralize();
        CHECK(pad.reports.back().buttons == 0 && pad.reports.back().leftX == 0);
        gamepad.handle(kGone, sizeof(kGone));
        CHECK(pad.unplugs == 1);
        gamepad.handle(kPressed, sizeof(kPressed));
        CHECK(pad.plugs == 2);
        gamepad.close();
        CHECK(pad.unplugs == 2);
        CHECK(pad.reports.back().buttons == 0);
        gamepad.handle(kPressed, sizeof(kPressed));
        CHECK(pad.plugs == 2);
    }
    CHECK(pad.unplugs == 2);
}

void testFailedPlugBacksOff() {
    FakePad pad;
    pad.plugOk = false;
    Gamepad gamepad(&pad, 60000);
    gamepad.handle(kPressed, sizeof(kPressed));
    gamepad.handle(kPressed, sizeof(kPressed));
    CHECK(pad.plugs == 1);
    CHECK(pad.reports.empty());
}

void testStallReleasesButtons() {
    FakePad pad;
    Gamepad gamepad(&pad, 100);
    gamepad.handle(kPressed, sizeof(kPressed));
    Sleep(400);
    gamepad.close(); // joins the timer before reports are read
    CHECK(pad.reports.size() >= 3); // press, timeout release, close release
    CHECK(pad.reports[1].buttons == 0 && pad.reports[1].rightTrigger == 0);
}

} // namespace

int main() {
    testDecode();
    testLifecycle();
    testFailedPlugBacksOff();
    testStallReleasesButtons();
    std::printf("test_gamepad: ok\n");
    return 0;
}
