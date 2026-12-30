#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace tv {

// True when the ViGEmBus driver is installed and its bus device is present.
bool gamepadSupported();

// XINPUT_GAMEPAD-compatible layout, submitted to the virtual Xbox 360 pad as is.
struct GamepadState {
    uint16_t buttons = 0;
    uint8_t leftTrigger = 0;
    uint8_t rightTrigger = 0;
    int16_t leftX = 0;
    int16_t leftY = 0;
    int16_t rightX = 0;
    int16_t rightY = 0;
};

struct GamepadFrame {
    bool connected = false;
    GamepadState state{};
};

// Wire: type(u8=10), index(u8=0), flags(u8: bit0=connected), reserved(u8),
// buttons(u16le), lt(u8), rt(u8), lx/ly/rx/ry(i16le, +y is up).
bool decodeGamepadFrame(const uint8_t* data, size_t len, GamepadFrame& out);

class GamepadBackend {
public:
    virtual bool plug() = 0;
    virtual void submit(const GamepadState& state) = 0;
    virtual void unplug() = 0;
protected:
    ~GamepadBackend() = default;
};

class Gamepad {
public:
    // A null backend selects ViGEmBus and plugs on the thread pool, because
    // device arrival can take seconds and handle() runs on the transport thread.
    // An injected backend (tests) is plugged synchronously.
    explicit Gamepad(GamepadBackend* backend = nullptr, DWORD inactivityTimeoutMs = 1500);
    ~Gamepad();

    Gamepad(const Gamepad&) = delete;
    Gamepad& operator=(const Gamepad&) = delete;

    void handle(const uint8_t* data, size_t len);
    void neutralize();
    void close();

private:
    enum class Plug { Idle, Pending, Ready };

    static VOID CALLBACK onPlugWork(PTP_CALLBACK_INSTANCE, PVOID context, PTP_WORK);
    static VOID CALLBACK onTimer(PTP_CALLBACK_INSTANCE, PVOID context, PTP_TIMER);

    void startPlugLocked();
    void finishPlugLocked(bool ok);
    void armTimerLocked();

    std::mutex mu_;
    GamepadBackend* backend_ = nullptr;
    void* owned_ = nullptr;
    PTP_WORK work_ = nullptr;
    PTP_TIMER timer_ = nullptr;
    const DWORD timeoutMs_;
    ULONGLONG lastFrameMs_ = 0;
    ULONGLONG retryAfterMs_ = 0;
    GamepadState latest_{};
    Plug plug_ = Plug::Idle;
    bool wanted_ = false;
    bool closed_ = false;
};

} // namespace tv
