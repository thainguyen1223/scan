#include "mainwindow.h"
#include <QApplication>
#include <QStyleFactory>
#include <QFont>
#include <QIcon>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);

    // Set application info
    app.setApplicationName("ABT Scanner");
    app.setApplicationVersion("2.0.0");
    app.setOrganizationName("ABT");
    app.setOrganizationDomain("abt.local");

    // Set application icon
    app.setWindowIcon(QIcon(":/icons/abtscanner.png"));

    // Use Fusion style for consistent cross-platform look
    app.setStyle(QStyleFactory::create("Fusion"));

    // Modern font
    QFont appFont("Segoe UI", 9);
    appFont.setHintingPreference(QFont::PreferFullHinting);
    app.setFont(appFont);

    // Dark Scientific palette
    QPalette darkPalette;
    darkPalette.setColor(QPalette::Window,          QColor(13,  17,  23));
    darkPalette.setColor(QPalette::WindowText,      QColor(230, 237, 243));
    darkPalette.setColor(QPalette::Base,            QColor(22,  27,  34));
    darkPalette.setColor(QPalette::AlternateBase,   QColor(33,  38,  45));
    darkPalette.setColor(QPalette::ToolTipBase,     QColor(28,  33,  41));
    darkPalette.setColor(QPalette::ToolTipText,     QColor(201, 209, 217));
    darkPalette.setColor(QPalette::Text,            QColor(230, 237, 243));
    darkPalette.setColor(QPalette::Button,          QColor(33,  38,  45));
    darkPalette.setColor(QPalette::ButtonText,      QColor(201, 209, 217));
    darkPalette.setColor(QPalette::BrightText,      QColor(248, 81,  73));
    darkPalette.setColor(QPalette::Link,            QColor(41,  182, 246));
    darkPalette.setColor(QPalette::Highlight,       QColor(31,  111, 235));
    darkPalette.setColor(QPalette::HighlightedText, Qt::white);
    darkPalette.setColor(QPalette::Disabled, QPalette::Text,       QColor(72, 79, 88));
    darkPalette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(72, 79, 88));
    darkPalette.setColor(QPalette::Mid,             QColor(48,  54,  61));
    darkPalette.setColor(QPalette::Dark,            QColor(13,  17,  23));
    darkPalette.setColor(QPalette::Shadow,          QColor(5,   8,   12));
    app.setPalette(darkPalette);

    // Dark Scientific stylesheet
    app.setStyleSheet(R"(

/* ── Global ── */
* { outline: none; }

/* ── Main Window ── */
QMainWindow {
    background-color: #0d1117;
}
QMainWindow::separator {
    width: 1px; height: 1px;
    background: #30363d;
}
QMainWindow::separator:hover {
    background: #29b6f6;
}

/* ── Menu Bar ── */
QMenuBar {
    background-color: #161b22;
    border-bottom: 1px solid #21262d;
    padding: 1px 4px;
}
QMenuBar::item {
    padding: 5px 10px;
    border-radius: 4px;
    color: #8b949e;
}
QMenuBar::item:selected {
    background-color: #21262d;
    color: #c9d1d9;
}
QMenuBar::item:pressed {
    background-color: #30363d;
    color: #e6edf3;
}

/* ── Menus ── */
QMenu {
    background-color: #161b22;
    border: 1px solid #30363d;
    border-radius: 6px;
    padding: 6px 0px;
}
QMenu::item {
    padding: 6px 24px 6px 20px;
    color: #c9d1d9;
}
QMenu::item:selected {
    background-color: #21262d;
    color: #e6edf3;
    border-radius: 4px;
    margin: 0px 4px;
}
QMenu::separator {
    height: 1px;
    background: #30363d;
    margin: 4px 12px;
}

/* ── Toolbar ── */
QToolBar {
    background-color: #161b22;
    border-bottom: 1px solid #21262d;
    padding: 2px 8px;
    spacing: 2px;
}
QToolBar::separator {
    width: 1px;
    background: #30363d;
    margin: 4px 4px;
}
QToolBar QToolButton {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 5px;
    padding: 4px 10px;
    color: #8b949e;
    font-weight: 500;
}
QToolBar QToolButton:hover {
    background: #21262d;
    border-color: #30363d;
    color: #c9d1d9;
}
QToolBar QToolButton:pressed {
    background: #30363d;
    color: #e6edf3;
}

/* ── Dock Widgets ── */
QDockWidget {
    color: #c9d1d9;
    font-weight: 700;
    font-size: 8pt;
}
QDockWidget::title {
    background-color: #161b22;
    border-bottom: 2px solid #29b6f6;
    padding: 8px 14px;
    text-align: left;
}
QDockWidget::close-button, QDockWidget::float-button {
    background: transparent;
    border: none;
    padding: 2px;
    border-radius: 3px;
}
QDockWidget::close-button:hover, QDockWidget::float-button:hover {
    background: #30363d;
}

/* ── Tab Bar (dock tabs) ── */
QTabBar::tab {
    background: #161b22;
    border: 1px solid #21262d;
    border-bottom: none;
    padding: 6px 14px;
    margin-right: 2px;
    border-top-left-radius: 5px;
    border-top-right-radius: 5px;
    color: #8b949e;
    font-size: 8pt;
    font-weight: 600;
}
QTabBar::tab:selected {
    background: #21262d;
    color: #29b6f6;
    border-bottom: 2px solid #29b6f6;
}
QTabBar::tab:hover:!selected {
    background: #1c2129;
    color: #c9d1d9;
}

/* ── Group Boxes ── */
QGroupBox {
    background-color: #161b22;
    border: 1px solid #21262d;
    border-radius: 8px;
    margin-top: 22px;
    padding-top: 8px;
    padding-bottom: 6px;
    padding-left: 4px;
    padding-right: 4px;
}
QGroupBox::title {
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 10px;
    top: 0px;
    padding: 2px 8px;
    background-color: #161b22;
    color: #29b6f6;
    font-weight: 700;
    font-size: 8pt;
    border: 1px solid #21262d;
    border-radius: 4px;
}

/* ── Buttons ── */
QPushButton {
    background-color: #21262d;
    border: 1px solid #30363d;
    border-radius: 6px;
    padding: 5px 14px;
    color: #c9d1d9;
    font-size: 9pt;
    min-height: 22px;
}
QPushButton:hover {
    background-color: #2d333b;
    border-color: #444c56;
    color: #e6edf3;
}
QPushButton:pressed {
    background-color: #30363d;
    color: #ffffff;
}
QPushButton:disabled {
    background-color: #161b22;
    border-color: #21262d;
    color: #484f58;
}

QPushButton[cssClass="primary"] {
    background-color: #0f3460;
    border-color: #1f6feb;
    color: #58a6ff;
    font-weight: 600;
}
QPushButton[cssClass="primary"]:hover {
    background-color: #1a4875;
    border-color: #388bfd;
    color: #79c0ff;
}
QPushButton[cssClass="primary"]:pressed {
    background-color: #0d2d55;
}

QPushButton[cssClass="success"] {
    background-color: #0d4429;
    border-color: #238636;
    color: #3fb950;
    font-weight: 700;
}
QPushButton[cssClass="success"]:hover {
    background-color: #196030;
    border-color: #3fb950;
    color: #56d364;
}
QPushButton[cssClass="success"]:pressed {
    background-color: #09301e;
}
QPushButton[cssClass="success"]:disabled {
    background-color: #0a1f14;
    border-color: #162219;
    color: #2e5038;
}

QPushButton[cssClass="danger"] {
    background-color: #490202;
    border-color: #8b1a1a;
    color: #f85149;
    font-weight: 700;
}
QPushButton[cssClass="danger"]:hover {
    background-color: #6a0a0a;
    border-color: #da3633;
    color: #ff6b6b;
}
QPushButton[cssClass="danger"]:pressed {
    background-color: #350000;
}
QPushButton[cssClass="danger"]:disabled {
    background-color: #1f0808;
    border-color: #2a1010;
    color: #4a2020;
}

/* ── Input Fields ── */
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox {
    background-color: #0d1117;
    border: 1px solid #30363d;
    border-radius: 6px;
    padding: 4px 8px;
    color: #c9d1d9;
    selection-background-color: #1f6feb;
    min-height: 22px;
    font-size: 9pt;
}
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus {
    border-color: #388bfd;
}
QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QComboBox:disabled {
    background-color: #161b22;
    color: #484f58;
    border-color: #21262d;
}

QComboBox::drop-down {
    border: none;
    width: 22px;
    border-left: 1px solid #30363d;
}
QComboBox QAbstractItemView {
    background-color: #161b22;
    border: 1px solid #30363d;
    selection-background-color: #21262d;
    selection-color: #e6edf3;
    outline: none;
}

QSpinBox::up-button, QDoubleSpinBox::up-button,
QSpinBox::down-button, QDoubleSpinBox::down-button {
    background-color: #21262d;
    border: none;
    width: 18px;
}
QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover,
QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover {
    background-color: #30363d;
}

/* ── Checkboxes ── */
QCheckBox {
    spacing: 8px;
    color: #c9d1d9;
    font-size: 9pt;
}
QCheckBox::indicator {
    width: 16px;
    height: 16px;
    border-radius: 4px;
    border: 1px solid #484f58;
    background-color: #0d1117;
}
QCheckBox::indicator:checked {
    background-color: #238636;
    border-color: #3fb950;
}
QCheckBox::indicator:hover {
    border-color: #8b949e;
}
QCheckBox::indicator:checked:hover {
    background-color: #2ea043;
    border-color: #56d364;
}

/* ── Sliders ── */
QSlider::groove:horizontal {
    height: 4px;
    background: #21262d;
    border-radius: 2px;
}
QSlider::handle:horizontal {
    background: #29b6f6;
    width: 14px;
    height: 14px;
    margin: -5px 0;
    border-radius: 7px;
    border: 2px solid #0d1117;
}
QSlider::handle:horizontal:hover {
    background: #4fc3f7;
    border-color: #161b22;
}
QSlider::sub-page:horizontal {
    background: #1158a8;
    border-radius: 2px;
}

/* ── Progress Bar ── */
QProgressBar {
    background-color: #21262d;
    border: 1px solid #30363d;
    border-radius: 4px;
    text-align: center;
    color: #8b949e;
    font-size: 8pt;
    min-height: 14px;
    max-height: 14px;
}
QProgressBar::chunk {
    background-color: #1f6feb;
    border-radius: 3px;
}

/* ── Scroll Bars ── */
QScrollBar:vertical {
    background: transparent;
    width: 8px;
    margin: 0;
}
QScrollBar::handle:vertical {
    background: #30363d;
    border-radius: 4px;
    min-height: 30px;
}
QScrollBar::handle:vertical:hover {
    background: #444c56;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal {
    background: transparent;
    height: 8px;
    margin: 0;
}
QScrollBar::handle:horizontal {
    background: #30363d;
    border-radius: 4px;
    min-width: 30px;
}
QScrollBar::handle:horizontal:hover {
    background: #444c56;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }

/* ── Status Bar ── */
QStatusBar {
    background-color: #161b22;
    border-top: 1px solid #21262d;
    color: #8b949e;
    font-size: 8pt;
    min-height: 24px;
}
QStatusBar::item {
    border: none;
    border-right: 1px solid #21262d;
}
QStatusBar QLabel {
    color: #8b949e;
    padding: 0px 8px;
    font-size: 8pt;
}

/* ── Tooltips ── */
QToolTip {
    background-color: #1c2129;
    border: 1px solid #30363d;
    border-radius: 6px;
    padding: 6px 10px;
    color: #c9d1d9;
    font-size: 9pt;
}

/* ── Dialogs ── */
QDialog {
    background-color: #0d1117;
}
QTabWidget::pane {
    border: 1px solid #30363d;
    border-radius: 6px;
    background-color: #161b22;
    top: -1px;
}

/* ── Scroll Areas (dock panels) ── */
QScrollArea {
    background-color: transparent;
    border: none;
}
QScrollArea > QWidget > QWidget {
    background-color: transparent;
}

/* ── Labels ── */
QLabel {
    color: #8b949e;
}
QLabel[cssClass="value-large"] {
    font-size: 22px;
    font-weight: 700;
    color: #3fb950;
    font-family: "Consolas", "Courier New", monospace;
}
QLabel[cssClass="status-good"] {
    color: #3fb950;
    font-weight: bold;
}

    )");

    // Create and show main window
    MainWindow mainWindow;
    mainWindow.show();

    return app.exec();
}
