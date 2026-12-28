#ifndef SIM_TOUCH_CURSOR_HPP
#define SIM_TOUCH_CURSOR_HPP

#include <simulator/sim_direction_input.hpp>
#include <algorithm>
#include <cmath>

namespace SIM::Input {

struct TouchCursor {
    float x = 128, y = 96;
    bool active = false, down = false, waitForRelease = true;

    void Cancel() {
        active = down = false;
        waitForRelease = true;
    }

    // The automatic mapping accounts for controllers with a trigger on raw axis 2.
    static float Axis(SDL_Joystick *joy, SDL_GameController *controller, int binding,
                      SDL_GameControllerAxis axis, int deadzone) {
        int value;
        if (binding < 0 && controller) {
            value = SDL_GameControllerGetAxis(controller, axis);
        } else {
            const int index = binding < 0 ? (axis == SDL_CONTROLLER_AXIS_RIGHTX ? 2 : 3) : binding & 255;
            if (index >= SDL_JoystickNumAxes(joy)) return 0;
            value = SDL_JoystickGetAxis(joy, index);
            if (binding >= 0 && (binding & SIM_CONFIG_JOY_AXIS_MINUS_MASK)) value = -value;
        }
        if (std::abs(value) <= deadzone) return 0;
        return std::copysign((std::abs(value) - deadzone) / (32768.0f - deadzone), (float)value);
    }

    void Update(SDL_Joystick *joy, SDL_GameController *controller, const SIM_config_pad_settings_type &pad,
                float elapsed, bool blocked) {
        if (!pad.touchCursor || blocked || !joy || !SDL_JoystickGetAttached(joy)) {
            Cancel();
            return;
        }
        const int deadzone = pad.joyAxisDeadzone;
        const bool held = pad.touchJoyKey < 0 && controller
            ? SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_RIGHTSTICK)
            : JoystickBindingHeld(joy, pad.touchJoyKey < 0 ? 8 : pad.touchJoyKey, deadzone);
        const float dx = Axis(joy, controller, pad.touchRightAxis, SDL_CONTROLLER_AXIS_RIGHTX, deadzone);
        const float dy = Axis(joy, controller, pad.touchDownAxis, SDL_CONTROLLER_AXIS_RIGHTY, deadzone);
        if (waitForRelease) {
            waitForRelease = held || dx || dy;
            return;
        }
        down = held;
        if (down || dx || dy) active = true;
        const float step = std::clamp(elapsed, 0.0f, .05f) * pad.touchSpeed /
                           std::max(1.0f, std::sqrt(dx * dx + dy * dy));
        x = std::clamp(x + dx * step, 0.0f, 255.0f);
        y = std::clamp(y + dy * step, 0.0f, 191.0f);
    }
};

} // namespace SIM::Input

#endif
