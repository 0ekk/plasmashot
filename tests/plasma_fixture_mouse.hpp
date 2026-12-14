#pragma once

#include <core/inputdevice.h>

namespace KWin {
class FixtureMouse final : public InputDevice {
public:
    QString name() const override { return QStringLiteral("Known capture test pointer"); }
    bool isEnabled() const override { return true; }
    void setEnabled(bool) override {}
    bool isPointer() const override { return true; }
    bool isTouchpad() const override { return false; }
    bool isTouch() const override { return false; }
    bool isKeyboard() const override { return true; }
    bool isTabletTool() const override { return false; }
    bool isTabletPad() const override { return false; }
    bool isTabletModeSwitch() const override { return false; }
    bool isLidSwitch() const override { return false; }
};
}
