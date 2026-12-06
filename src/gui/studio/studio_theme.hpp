#pragma once

#include <QColor>
#include <QString>

class QApplication;

namespace studio::theme {

enum class Role {
    WindowBg,
    PanelBg,
    PanelAltBg,
    ViewerBg,
    Border,
    Text,
    TextMuted,
    Accent,
    AccentHover,
    Success,
    Warning,
    Danger,
    PreviewRange,
};

QColor color(Role role);

/// Dark palette + stylesheet for the whole application.
void apply(QApplication& app);

}  // namespace studio::theme
