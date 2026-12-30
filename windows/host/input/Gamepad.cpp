#include "input/Gamepad.h"
#include <setupapi.h>
#include <winioctl.h>
#include <new>

// The ViGEmBus structures and control codes below follow ViGEmClient's
// BusShared.h (MIT, Nefarius Software Solutions e.U.). See THIRD_PARTY_LICENSES.md.

namespace tv {
namespace {

const GUID kBusInterface = {0x96E42B22, 0xF5E9, 0x42F8, {0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01, 0x4F}};

constexpr DWORD busIoctl(DWORD function) {
    return CTL_CODE(FILE_DEVICE_BUS_EXTENDER, function, METHOD_BUFFERED, FILE_WRITE_DATA);
}
constexpr DWORD kIoctlPlugin = busIoctl(0x801);
constexpr DWORD kIoctlUnplug = busIoctl(0x802);
constexpr DWORD kIoctlCheckVersion = busIoctl(0x803);
constexpr DWORD kIoctlWaitReady = busIoctl(0x804);
constexpr DWORD kIoctlSubmitXusb = busIoctl(0xA02);

constexpr ULONG kBusVersion = 1;
constexpr ULONG kMaxTargets = 16;
constexpr DWORD kIoTimeoutMs = 5000;
constexpr DWORD kRetryDelayMs = 10000;

struct PluginRequest {
    ULONG size;
    ULONG serial;
    ULONG type; // 0 = wired Xbox 360
    USHORT vendorId;
    USHORT productId;
};
struct SizeValue { ULONG size; ULONG value; }; // unplug, version check, wait-ready
struct SubmitRequest {
    ULONG size;
    ULONG serial;
    GamepadState report;
};
static_assert(sizeof(GamepadState) == 12);
static_assert(sizeof(PluginRequest) == 16);
static_assert(sizeof(SubmitRequest) == 20);

// The bus handle is overlapped; wait for completion with a bound.
bool control(HANDLE bus, DWORD code, void* in, DWORD size, DWORD* error = nullptr) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(bus, code, in, size, nullptr, 0, &bytes, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, kIoTimeoutMs) != WAIT_OBJECT_0) CancelIoEx(bus, &ov);
        ok = GetOverlappedResult(bus, &ov, &bytes, TRUE);
    }
    if (error) *error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(ov.hEvent);
    return ok != FALSE;
}

// Returns the path of the first present bus interface, opening it when asked.
bool findBus(HANDLE* opened) {
    HDEVINFO set = SetupDiGetClassDevsW(&kBusInterface, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    for (DWORD i = 0; !found && SetupDiEnumDeviceInterfaces(set, nullptr, &kBusInterface, i, &iface); ++i) {
        if (!opened) {
            found = true;
            break;
        }
        alignas(SP_DEVICE_INTERFACE_DETAIL_DATA_W) unsigned char buffer[2048];
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer);
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, sizeof(buffer), nullptr, nullptr)) continue;
        HANDLE bus = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (bus == INVALID_HANDLE_VALUE) continue;
        SizeValue version{sizeof(SizeValue), kBusVersion};
        if (control(bus, kIoctlCheckVersion, &version, sizeof(version))) {
            *opened = bus;
            found = true;
        } else {
            CloseHandle(bus);
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

// Closing the bus handle also removes any pad it created, so a crashed or
// killed host cannot leave a stuck controller behind.
class VigemBackend final : public GamepadBackend {
public:
    ~VigemBackend() { unplug(); }

    bool plug() override {
        if (!findBus(&bus_)) return false;
        for (ULONG serial = 1; serial <= kMaxTargets; ++serial) {
            PluginRequest request{sizeof(PluginRequest), serial, 0, 0x045E, 0x028E};
            if (!control(bus_, kIoctlPlugin, &request, sizeof(request))) continue; // serial in use
            serial_ = serial;
            SizeValue ready{sizeof(SizeValue), serial};
            DWORD error = ERROR_SUCCESS;
            // Drivers older than 1.17 reject wait-ready with ERROR_INVALID_PARAMETER.
            if (control(bus_, kIoctlWaitReady, &ready, sizeof(ready), &error) || error == ERROR_INVALID_PARAMETER) {
                return true;
            }
            break;
        }
        unplug();
        return false;
    }

    void submit(const GamepadState& state) override {
        if (!serial_) return;
        SubmitRequest request{sizeof(SubmitRequest), serial_, state};
        control(bus_, kIoctlSubmitXusb, &request, sizeof(request));
    }

    void unplug() override {
        if (serial_) {
            SizeValue request{sizeof(SizeValue), serial_};
            control(bus_, kIoctlUnplug, &request, sizeof(request));
            serial_ = 0;
        }
        if (bus_ != INVALID_HANDLE_VALUE) {
            CloseHandle(bus_);
            bus_ = INVALID_HANDLE_VALUE;
        }
    }

private:
    HANDLE bus_ = INVALID_HANDLE_VALUE;
    ULONG serial_ = 0;
};

uint16_t readLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

} // namespace

bool gamepadSupported() {
    return findBus(nullptr);
}

bool decodeGamepadFrame(const uint8_t* data, size_t len, GamepadFrame& out) {
    if (!data || len != 16 || data[0] != 0x0A || data[1] != 0 || (data[2] & ~0x01u)) return false;
    out.connected = (data[2] & 0x01u) != 0;
    out.state.buttons = readLE16(data + 4);
    out.state.leftTrigger = data[6];
    out.state.rightTrigger = data[7];
    out.state.leftX = static_cast<int16_t>(readLE16(data + 8));
    out.state.leftY = static_cast<int16_t>(readLE16(data + 10));
    out.state.rightX = static_cast<int16_t>(readLE16(data + 12));
    out.state.rightY = static_cast<int16_t>(readLE16(data + 14));
    return true;
}

Gamepad::Gamepad(GamepadBackend* backend, DWORD inactivityTimeoutMs)
    : backend_(backend), timeoutMs_(inactivityTimeoutMs) {}

Gamepad::~Gamepad() {
    close();
    delete static_cast<VigemBackend*>(owned_);
}

void Gamepad::handle(const uint8_t* data, size_t len) {
    GamepadFrame frame;
    if (!decodeGamepadFrame(data, len, frame)) return;
    std::lock_guard lock(mu_);
    if (closed_) return;
    if (!frame.connected) {
        wanted_ = false;
        latest_ = {};
        retryAfterMs_ = 0;
        if (plug_ == Plug::Ready) {
            backend_->unplug();
            plug_ = Plug::Idle;
        }
        return;
    }
    wanted_ = true;
    latest_ = frame.state;
    lastFrameMs_ = GetTickCount64();
    armTimerLocked();
    if (plug_ == Plug::Ready) {
        backend_->submit(latest_);
    } else if (plug_ == Plug::Idle && lastFrameMs_ >= retryAfterMs_) {
        startPlugLocked();
    }
}

void Gamepad::startPlugLocked() {
    if (!owned_ && backend_) { // injected backend
        plug_ = Plug::Pending;
        finishPlugLocked(backend_->plug());
        return;
    }
    if (!owned_) {
        auto* vigem = new (std::nothrow) VigemBackend();
        if (!vigem) return;
        owned_ = vigem;
        backend_ = vigem;
    }
    if (!work_) work_ = CreateThreadpoolWork(&Gamepad::onPlugWork, this, nullptr);
    if (!work_) return;
    plug_ = Plug::Pending;
    SubmitThreadpoolWork(work_);
}

void Gamepad::finishPlugLocked(bool ok) {
    if (!ok) {
        plug_ = Plug::Idle;
        retryAfterMs_ = GetTickCount64() + kRetryDelayMs;
    } else if (!wanted_ || closed_) {
        backend_->unplug();
        plug_ = Plug::Idle;
    } else {
        plug_ = Plug::Ready;
        backend_->submit(latest_);
    }
}

VOID CALLBACK Gamepad::onPlugWork(PTP_CALLBACK_INSTANCE, PVOID context, PTP_WORK) {
    auto* self = static_cast<Gamepad*>(context);
    // Only this callback touches the backend while the state is Pending.
    const bool ok = self->backend_->plug();
    std::lock_guard lock(self->mu_);
    self->finishPlugLocked(ok);
}

void Gamepad::armTimerLocked() {
    if (timer_) return;
    timer_ = CreateThreadpoolTimer(&Gamepad::onTimer, this, nullptr);
    if (!timer_) return;
    const DWORD period = timeoutMs_ / 4 ? timeoutMs_ / 4 : 1;
    ULARGE_INTEGER due{};
    due.QuadPart = static_cast<ULONGLONG>(-static_cast<LONGLONG>(period) * 10000);
    FILETIME ft{due.LowPart, due.HighPart};
    SetThreadpoolTimer(timer_, &ft, period, 0);
}

// The viewer repeats its state while a pad is connected; silence means the
// link stalled, so let go of every button and stick.
VOID CALLBACK Gamepad::onTimer(PTP_CALLBACK_INSTANCE, PVOID context, PTP_TIMER) {
    auto* self = static_cast<Gamepad*>(context);
    std::lock_guard lock(self->mu_);
    if (self->closed_ || !self->wanted_ || GetTickCount64() - self->lastFrameMs_ < self->timeoutMs_) return;
    self->latest_ = {};
    if (self->plug_ == Plug::Ready) self->backend_->submit(self->latest_);
    self->lastFrameMs_ = GetTickCount64();
}

void Gamepad::neutralize() {
    std::lock_guard lock(mu_);
    latest_ = {};
    if (plug_ == Plug::Ready) backend_->submit(latest_);
}

void Gamepad::close() {
    PTP_WORK work = nullptr;
    PTP_TIMER timer = nullptr;
    {
        std::lock_guard lock(mu_);
        closed_ = true;
        wanted_ = false;
        work = work_;
        work_ = nullptr;
        timer = timer_;
        timer_ = nullptr;
    }
    // Wait outside the lock: both callbacks take it.
    if (timer) {
        SetThreadpoolTimer(timer, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(timer, TRUE);
        CloseThreadpoolTimer(timer);
    }
    if (work) {
        WaitForThreadpoolWorkCallbacks(work, FALSE);
        CloseThreadpoolWork(work);
    }
    std::lock_guard lock(mu_);
    if (plug_ == Plug::Ready) {
        backend_->submit(GamepadState{});
        backend_->unplug();
        plug_ = Plug::Idle;
    }
}

} // namespace tv
