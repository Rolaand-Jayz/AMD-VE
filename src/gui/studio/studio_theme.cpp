#include "studio_theme.hpp"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace studio::theme {

QColor color(Role role) {
    switch (role) {
        case Role::WindowBg:     return QColor(0x121316);
        case Role::PanelBg:      return QColor(0x1b1c20);
        case Role::PanelAltBg:   return QColor(0x23252a);
        case Role::ViewerBg:     return QColor(0x0c0d0f);
        case Role::Border:       return QColor(0x2e3036);
        case Role::Text:         return QColor(0xe7e9ee);
        case Role::TextMuted:    return QColor(0x8d929c);
        case Role::Accent:       return QColor(0xf26b1d);
        case Role::AccentHover:  return QColor(0xff8237);
        case Role::Success:      return QColor(0x3ccf8e);
        case Role::Warning:      return QColor(0xf2b632);
        case Role::Danger:       return QColor(0xef4f4f);
        case Role::PreviewRange: return QColor(0x3d8bfd);
    }
    return QColor(Qt::magenta);
}

void apply(QApplication& app) {
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    QPalette pal;
    pal.setColor(QPalette::Window, color(Role::WindowBg));
    pal.setColor(QPalette::WindowText, color(Role::Text));
    pal.setColor(QPalette::Base, color(Role::PanelAltBg));
    pal.setColor(QPalette::AlternateBase, color(Role::PanelBg));
    pal.setColor(QPalette::Text, color(Role::Text));
    pal.setColor(QPalette::Button, color(Role::PanelAltBg));
    pal.setColor(QPalette::ButtonText, color(Role::Text));
    pal.setColor(QPalette::Highlight, color(Role::Accent));
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::ToolTipBase, color(Role::PanelAltBg));
    pal.setColor(QPalette::ToolTipText, color(Role::Text));
    pal.setColor(QPalette::PlaceholderText, color(Role::TextMuted));
    pal.setColor(QPalette::Disabled, QPalette::Text, color(Role::TextMuted));
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, color(Role::TextMuted));
    pal.setColor(QPalette::Disabled, QPalette::WindowText, color(Role::TextMuted));
    app.setPalette(pal);

    app.setStyleSheet(QStringLiteral(R"(
QMainWindow, QDialog { background: #121316; }
QWidget { color: #e7e9ee; font-size: 10pt; }
QToolTip { background: #23252a; color: #e7e9ee; border: 1px solid #2e3036; padding: 4px 6px; }

#TopBar { background: #17181c; border-bottom: 1px solid #2a2c31; }
#TopBar QLabel#AppTitle { font-size: 12pt; font-weight: 700; }
#TopBar QLabel#AppSubtitle { color: #8d929c; }
#SidePanel, #ControlPanel { background: #1b1c20; }
#SidePanel { border-right: 1px solid #2a2c31; }
#ControlPanel { border-left: 1px solid #2a2c31; }
#PanelHeader { font-size: 9pt; font-weight: 700; color: #8d929c; letter-spacing: 1px; }
#ViewerToolbar, #Transport { background: #17181c; }
#ActionBar { background: #17181c; border-top: 1px solid #2a2c31; }
QLabel#Muted { color: #8d929c; }
QLabel#Hint { color: #8d929c; font-size: 9pt; }
QLabel#Warn { color: #f2b632; font-size: 9pt; }
QLabel#Timecode { font-family: monospace; font-size: 10pt; color: #e7e9ee; }
QLabel#OutputInfo { color: #c9ccd3; font-size: 9pt; }

QPushButton, QToolButton {
    background: #26282e; border: 1px solid #33363c; border-radius: 6px;
    padding: 5px 12px; color: #e7e9ee;
}
QPushButton:hover, QToolButton:hover { background: #2e3138; border-color: #3d4047; }
QPushButton:pressed, QToolButton:pressed { background: #202227; }
QPushButton:disabled, QToolButton:disabled { color: #5d616a; background: #1f2024; border-color: #2a2c31; }
QPushButton:checked, QToolButton:checked { background: #3a2a20; border-color: #f26b1d; color: #ffd6bd; }
QPushButton#Primary {
    background: #f26b1d; border: 1px solid #f26b1d; color: white; font-weight: 700; padding: 8px 18px;
}
QPushButton#Primary:hover { background: #ff8237; border-color: #ff8237; }
QPushButton#Primary:disabled { background: #5a3420; border-color: #5a3420; color: #b9a196; }
QPushButton#Secondary { font-weight: 600; padding: 8px 14px; }
QToolButton#Flat { background: transparent; border: none; padding: 4px; }
QToolButton#Flat:hover { background: #2a2c31; }
QToolButton#Segment { border-radius: 0px; padding: 4px 10px; }
QToolButton#SegmentLeft { border-top-right-radius: 0; border-bottom-right-radius: 0; padding: 4px 10px; }
QToolButton#SegmentRight { border-top-left-radius: 0; border-bottom-left-radius: 0; padding: 4px 10px; }
QToolButton::menu-indicator { image: none; width: 0px; }

QComboBox, QLineEdit, QSpinBox, QDoubleSpinBox {
    background: #23252a; border: 1px solid #33363c; border-radius: 6px; padding: 4px 8px;
    selection-background-color: #f26b1d;
}
QComboBox:hover, QLineEdit:hover, QSpinBox:hover, QDoubleSpinBox:hover { border-color: #444851; }
QComboBox:focus, QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #f26b1d; }
QComboBox:disabled, QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled {
    color: #5d616a; background: #1f2024; border-color: #2a2c31;
}
QComboBox::drop-down { border: none; width: 20px; }
QComboBox QAbstractItemView {
    background: #23252a; border: 1px solid #33363c; selection-background-color: #3a2a20;
    selection-color: #ffd6bd; outline: 0;
}
QComboBox QAbstractItemView::item:disabled { color: #5d616a; }
QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button {
    width: 14px; border: none; background: transparent;
}

QSlider::groove:horizontal { height: 4px; background: #33363c; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #f26b1d; border-radius: 2px; }
QSlider::sub-page:horizontal:disabled { background: #4a4d55; }
QSlider::handle:horizontal {
    background: #f4f5f7; width: 14px; height: 14px; margin: -5px 0; border-radius: 7px;
}
QSlider::handle:horizontal:hover { background: white; }
QSlider::handle:horizontal:disabled { background: #5d616a; }
QLabel:disabled { color: #5d616a; }

QScrollArea { border: none; background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #33363c; border-radius: 4px; min-height: 30px; margin: 2px; }
QScrollBar::handle:vertical:hover { background: #454952; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle:horizontal { background: #33363c; border-radius: 4px; min-width: 30px; margin: 2px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QListWidget, QTreeWidget, QTableWidget, QPlainTextEdit {
    background: #17181c; border: none; outline: 0;
}
QListWidget::item:selected { background: transparent; }
QHeaderView::section { background: #1b1c20; color: #8d929c; border: none; border-bottom: 1px solid #2a2c31; padding: 5px; }
QTableWidget { gridline-color: #24262b; }
QTableWidget::item:selected { background: #3a2a20; color: #ffd6bd; }

QTabWidget::pane { border: none; border-top: 1px solid #2a2c31; background: #17181c; }
QTabBar::tab {
    background: transparent; color: #8d929c; padding: 7px 14px; border: none;
    border-bottom: 2px solid transparent; font-weight: 600;
}
QTabBar::tab:selected { color: #e7e9ee; border-bottom: 2px solid #f26b1d; }
QTabBar::tab:hover { color: #e7e9ee; }

QProgressBar {
    background: #26282e; border: none; border-radius: 4px; height: 8px; text-align: center;
    color: transparent;
}
QProgressBar::chunk { background: #f26b1d; border-radius: 4px; }

QSplitter::handle { background: #2a2c31; }
QSplitter::handle:horizontal { width: 1px; }
QSplitter::handle:vertical { height: 1px; }
QMenu { background: #23252a; border: 1px solid #33363c; padding: 4px; }
QMenu::item { padding: 6px 22px; border-radius: 4px; }
QMenu::item:selected { background: #3a2a20; color: #ffd6bd; }
QMenu::separator { height: 1px; background: #33363c; margin: 4px 6px; }
QMenuBar { background: #17181c; }
QMenuBar::item:selected { background: #2a2c31; }
QStatusBar { background: #17181c; color: #8d929c; border-top: 1px solid #2a2c31; }
QStatusBar QLabel { color: #8d929c; }

#Section { background: #1b1c20; border-bottom: 1px solid #2a2c31; }
#SectionHeader QLabel#SectionTitle { font-weight: 700; font-size: 10.5pt; }
#SectionHeader QLabel#SectionSummary { color: #8d929c; font-size: 9pt; }
#SectionHeader:hover { background: #202126; }
)"));
}

}  // namespace studio::theme
