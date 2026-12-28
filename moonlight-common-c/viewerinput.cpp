#include "viewerinput.h"

#include <Limelight.h>
#include <array>
#include <atomic>
#include <mutex>

extern "C" {
extern decltype(LiSendMouseMoveEvent) NativeLiSendMouseMoveEvent;
extern decltype(LiSendMousePositionEvent) NativeLiSendMousePositionEvent;
extern decltype(LiSendMouseMoveAsMousePositionEvent) NativeLiSendMouseMoveAsMousePositionEvent;
extern decltype(LiSendMouseButtonEvent) NativeLiSendMouseButtonEvent;
extern decltype(LiSendKeyboardEvent2) NativeLiSendKeyboardEvent2;
extern decltype(LiSendKeyboardEvent) NativeLiSendKeyboardEvent;
extern decltype(LiSendUtf8TextEvent) NativeLiSendUtf8TextEvent;
extern decltype(LiSendControllerEvent) NativeLiSendControllerEvent;
extern decltype(LiSendMultiControllerEvent) NativeLiSendMultiControllerEvent;
extern decltype(LiSendHighResScrollEvent) NativeLiSendHighResScrollEvent;
extern decltype(LiSendScrollEvent) NativeLiSendScrollEvent;
extern decltype(LiSendHighResHScrollEvent) NativeLiSendHighResHScrollEvent;
extern decltype(LiSendHScrollEvent) NativeLiSendHScrollEvent;
extern decltype(LiSendTouchEvent) NativeLiSendTouchEvent;
extern decltype(LiSendTouchpadEvent) NativeLiSendTouchpadEvent;
extern decltype(LiSendTouchpadFrameEvent) NativeLiSendTouchpadFrameEvent;
extern decltype(LiSendPenEvent) NativeLiSendPenEvent;
extern decltype(LiSendControllerArrivalEvent) NativeLiSendControllerArrivalEvent;
extern decltype(LiSendControllerTouchEvent2) NativeLiSendControllerTouchEvent2;
extern decltype(LiSendControllerTouchEvent) NativeLiSendControllerTouchEvent;
extern decltype(LiSendControllerMotionEvent) NativeLiSendControllerMotionEvent;
extern decltype(LiSendControllerMotionFrame) NativeLiSendControllerMotionFrame;
extern decltype(LiSendControllerBatteryEvent) NativeLiSendControllerBatteryEvent;
}

namespace {
std::mutex sendMutex;
std::atomic<bool> locked{ false };
struct HeldInput
{
    std::array<bool, BUTTON_X2 + 1> mouse{};
    bool touch = false;
    bool pen = false;
    bool touchpad = false;
    uint16_t pads = 0;
};
HeldInput held;

// Keyboard state is owned by SdlInputHandler::raiseAllKeys(), including the
// original modifier flags. Cancel only devices used by the outgoing session.
void releaseHeldInput()
{
    for (int i = BUTTON_LEFT; i <= BUTTON_X2; ++i) {
        if (held.mouse[i]) {
            NativeLiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, i);
        }
    }
    if (held.touch) {
        NativeLiSendTouchEvent(LI_TOUCH_EVENT_CANCEL_ALL, 0, 0, 0, 0, 0, 0, LI_ROT_UNKNOWN);
    }
    if (held.pen) {
        NativeLiSendPenEvent(LI_TOUCH_EVENT_CANCEL_ALL, LI_TOOL_TYPE_UNKNOWN, 0, 0, 0, 0, 0, 0,
                             LI_ROT_UNKNOWN, LI_TILT_UNKNOWN);
    }
    if (held.touchpad) {
        NativeLiSendTouchpadEvent(LI_TOUCH_EVENT_CANCEL_ALL, 0, 0, 0, 0, 0, 0, LI_ROT_UNKNOWN, 0, 0,
                                  0);
    }
    for (int i = 0; i < 16; ++i) {
        if (held.pads & (1U << i)) {
            LiResetControllerMotionEvents(i, false);
            NativeLiSendMultiControllerEvent(i, 0, 0, 0, 0, 0, 0, 0, 0);
        }
    }
    held = {};
}

template <typename F, typename... Args> int forwardInput(F send, Args... args)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    // Report a consumed event. A transport error here could cause an input
    // handler to synthesize a mouse or keyboard fallback.
    return locked.load() ? 0 : send(args...);
}
}

void ViewerInput::begin(bool watch)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    held = {};
    locked.store(watch);
}

bool ViewerInput::watching()
{
    return locked.load();
}

void ViewerInput::setWatching(bool watch)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (!locked.exchange(watch) && watch) {
        releaseHeldInput();
    }
}

void ViewerInput::end()
{
    begin(true);
}

int LiSendMouseMoveEvent(short deltaX, short deltaY)
{
    return forwardInput(NativeLiSendMouseMoveEvent, deltaX, deltaY);
}

int LiSendMousePositionEvent(short x, short y, short referenceWidth, short referenceHeight)
{
    return forwardInput(NativeLiSendMousePositionEvent, x, y, referenceWidth, referenceHeight);
}

int LiSendMouseMoveAsMousePositionEvent(short deltaX, short deltaY, short referenceWidth,
                                        short referenceHeight)
{
    return forwardInput(NativeLiSendMouseMoveAsMousePositionEvent, deltaX, deltaY, referenceWidth,
                        referenceHeight);
}

int LiSendMouseButtonEvent(char action, int button)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result = NativeLiSendMouseButtonEvent(action, button);
    if (result == 0) {
        if (button >= BUTTON_LEFT && button <= BUTTON_X2)
            held.mouse[button] = action == BUTTON_ACTION_PRESS;
    }
    return result;
}

int LiSendKeyboardEvent2(short keyCode, char keyAction, char modifiers, char flags)
{
    return forwardInput(NativeLiSendKeyboardEvent2, keyCode, keyAction, modifiers, flags);
}

int LiSendKeyboardEvent(short keyCode, char keyAction, char modifiers)
{
    return forwardInput(NativeLiSendKeyboardEvent, keyCode, keyAction, modifiers);
}

int LiSendUtf8TextEvent(const char* text, unsigned int length)
{
    return forwardInput(NativeLiSendUtf8TextEvent, text, length);
}

int LiSendControllerEvent(int buttonFlags, unsigned char leftTrigger, unsigned char rightTrigger,
                          short leftStickX, short leftStickY, short rightStickX, short rightStickY)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result = NativeLiSendControllerEvent(
        buttonFlags, leftTrigger, rightTrigger, leftStickX, leftStickY, rightStickX, rightStickY);
    if (result == 0) {
        held.pads |= 1;
    }
    return result;
}

int LiSendMultiControllerEvent(short controllerNumber, short activeGamepadMask, int buttonFlags,
                               unsigned char leftTrigger, unsigned char rightTrigger,
                               short leftStickX, short leftStickY, short rightStickX,
                               short rightStickY)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result = NativeLiSendMultiControllerEvent(
        controllerNumber, activeGamepadMask, buttonFlags, leftTrigger, rightTrigger, leftStickX,
        leftStickY, rightStickX, rightStickY);
    if (result == 0) {
        held.pads = static_cast<uint16_t>(activeGamepadMask);
    }
    return result;
}

int LiSendHighResScrollEvent(short scrollAmount)
{
    return forwardInput(NativeLiSendHighResScrollEvent, scrollAmount);
}

int LiSendScrollEvent(signed char scrollClicks)
{
    return forwardInput(NativeLiSendScrollEvent, scrollClicks);
}

int LiSendHighResHScrollEvent(short scrollAmount)
{
    return forwardInput(NativeLiSendHighResHScrollEvent, scrollAmount);
}

int LiSendHScrollEvent(signed char scrollClicks)
{
    return forwardInput(NativeLiSendHScrollEvent, scrollClicks);
}

int LiSendTouchEvent(uint8_t eventType, uint32_t pointerId, float x, float y,
                     float pressureOrDistance, float contactAreaMajor, float contactAreaMinor,
                     uint16_t rotation)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result = NativeLiSendTouchEvent(eventType, pointerId, x, y, pressureOrDistance,
                                              contactAreaMajor, contactAreaMinor, rotation);
    if (result == 0) {
        held.touch = eventType != LI_TOUCH_EVENT_CANCEL_ALL;
    }
    return result;
}

int LiSendTouchpadEvent(uint8_t eventType, uint32_t pointerId, float x, float y, float pressure,
                        float contactAreaMajor, float contactAreaMinor, uint16_t rotation,
                        uint16_t deviceWidthMm, uint16_t deviceHeightMm, uint8_t buttonState)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result = NativeLiSendTouchpadEvent(eventType, pointerId, x, y, pressure,
                                                 contactAreaMajor, contactAreaMinor, rotation,
                                                 deviceWidthMm, deviceHeightMm, buttonState);
    if (result == 0) {
        held.touchpad = eventType != LI_TOUCH_EVENT_CANCEL_ALL;
    }
    return result;
}

int LiSendTouchpadFrameEvent(uint8_t contactCount, const uint8_t* eventTypes,
                             const uint32_t* pointerIds, const float* x, const float* y,
                             const float* pressure, uint16_t rotation, uint16_t deviceWidthMm,
                             uint16_t deviceHeightMm, uint8_t buttonState)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result =
        NativeLiSendTouchpadFrameEvent(contactCount, eventTypes, pointerIds, x, y, pressure,
                                       rotation, deviceWidthMm, deviceHeightMm, buttonState);
    if (result == 0) {
        held.touchpad = true;
    }
    return result;
}

int LiSendPenEvent(uint8_t eventType, uint8_t toolType, uint8_t penButtons, float x, float y,
                   float pressureOrDistance, float contactAreaMajor, float contactAreaMinor,
                   uint16_t rotation, uint8_t tilt)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result =
        NativeLiSendPenEvent(eventType, toolType, penButtons, x, y, pressureOrDistance,
                             contactAreaMajor, contactAreaMinor, rotation, tilt);
    if (result == 0) {
        held.pen = eventType != LI_TOUCH_EVENT_CANCEL_ALL;
    }
    return result;
}

int LiSendControllerArrivalEvent(uint8_t controllerNumber, uint16_t activeGamepadMask, uint8_t type,
                                 uint32_t supportedButtonFlags, uint16_t capabilities)
{
    std::lock_guard<std::mutex> guard(sendMutex);
    if (locked.load())
        return 0;
    const int result = NativeLiSendControllerArrivalEvent(controllerNumber, activeGamepadMask, type,
                                                          supportedButtonFlags, capabilities);
    if (result == 0) {
        held.pads = activeGamepadMask;
    }
    return result;
}

int LiSendControllerTouchEvent2(uint8_t controllerNumber, uint8_t eventType, uint8_t touchpadIndex,
                                uint32_t pointerId, float x, float y, float pressure)
{
    return forwardInput(NativeLiSendControllerTouchEvent2, controllerNumber, eventType,
                        touchpadIndex, pointerId, x, y, pressure);
}

int LiSendControllerTouchEvent(uint8_t controllerNumber, uint8_t eventType, uint32_t pointerId,
                               float x, float y, float pressure)
{
    return forwardInput(NativeLiSendControllerTouchEvent, controllerNumber, eventType, pointerId, x,
                        y, pressure);
}

int LiSendControllerMotionEvent(uint8_t controllerNumber, uint8_t motionType, float x, float y,
                                float z)
{
    return forwardInput(NativeLiSendControllerMotionEvent, controllerNumber, motionType, x, y, z);
}

int LiSendControllerMotionFrame(uint8_t controller, float gx, float gy, float gz, float ax,
                                float ay, float az)
{
    return forwardInput(NativeLiSendControllerMotionFrame, controller, gx, gy, gz, ax, ay, az);
}

int LiSendControllerBatteryEvent(uint8_t controllerNumber, uint8_t batteryState,
                                 uint8_t batteryPercentage)
{
    return forwardInput(NativeLiSendControllerBatteryEvent, controllerNumber, batteryState,
                        batteryPercentage);
}
