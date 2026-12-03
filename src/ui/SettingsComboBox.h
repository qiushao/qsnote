#pragma once

#include <QComboBox>
#include <QFontComboBox>
#include <QWheelEvent>

template<typename Base>
class WheelIgnoringComboBox : public Base {
public:
    using Base::Base;

protected:
    void wheelEvent(QWheelEvent *event) override {
        event->ignore();
    }
};

using SettingsComboBox = WheelIgnoringComboBox<QComboBox>;
using SettingsFontComboBox = WheelIgnoringComboBox<QFontComboBox>;
